#!/usr/bin/env node
// Repo-local build for the Netmusic VST3 plugin.
// Toolchain lives in /.toolchain (gitignored) — see docs/adr/0002-repo-local-toolchain.md.
// Usage: node scripts/build.mjs [--force] [--test] [--commercial] [--self-test]
//   --force       recompile every source and ignore the .obj dependency metadata
//   --test        run the windowless and windowed host tests after building
//   --commercial  (or NETMUSIC_COMMERCIAL_BUILD=1) only ship assets allowed for commercial
//                 redistribution and remove stale restricted copies from the bundle / build dirs
//   --self-test   offline checks of the incremental, copy, version and license logic
import { spawn } from 'node:child_process';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import {
  BUNDLE_DIR_NAME,
  FONT_ASSET,
  LICENSES_DIR_REL,
  LICENSE_FILES,
  MODEL_ASSETS,
  MODEL_FINGERPRINT,
  OBSOLETE_BUNDLE_FILES,
  OBSOLETE_TEST_FILES,
  RUNTIME_ASSETS,
  selectLicensesForAssets,
} from './bundle-assets.mjs';
import {
  compareVersionNamesDesc,
  copyFileAtomic,
  isFileLockedError,
  parseShowIncludes,
  pickVersionDir,
  rmQuiet,
  sameFileContent,
  staleReason,
  stripShowIncludes,
} from './build-lib.mjs';
import { generatedVersionHeader, loadVersion, PROJECT_NAME, parseVersion, VENDOR } from './version.mjs';
import { buildVersionObject } from './version-resource.mjs';

const repo = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const tc = path.join(repo, '.toolchain');
const rel = (p) => path.relative(repo, p).replaceAll('\\', '/');

// Thrown for failures we can explain to the user; printed without a stack trace.
class BuildError extends Error {}

//--- toolchain paths -------------------------------------------------------
const llvmBin = path.join(tc, 'llvm', 'bin');
const clangCl = path.join(llvmBin, 'clang-cl.exe');
const lldLink = path.join(llvmBin, 'lld-link.exe');
const xwin = path.join(tc, 'xwin');
const vcRoot = path.join(xwin, 'VC', 'Tools', 'MSVC');
const winSdkIncludeRoot = path.join(xwin, 'Windows Kits', '10', 'Include');
const winSdkLibRoot = path.join(xwin, 'Windows Kits', '10', 'Lib');
const vst3Sdk = path.join(tc, 'vst3sdk');

//--- flags -----------------------------------------------------------------
const compileFlags = [
  '/nologo', '/c', '/std:c++20', '/EHsc', '/MT', '/O2', '/utf-8', '/Z7',
  '/DWIN32', '/D_WINDOWS', '/DUNICODE', '/D_UNICODE', '/D_CRT_SECURE_NO_WARNINGS', '/DNOMINMAX',
  '/DRELEASE=1', '/DNDEBUG',
  '/clang:-Wno-pragma-pack', '/clang:-Wno-unused-command-line-argument',
];
const systemLibs = [
  'kernel32.lib', 'user32.lib', 'gdi32.lib', 'ole32.lib', 'oleaut32.lib', 'advapi32.lib',
  'shell32.lib', 'shlwapi.lib', 'winhttp.lib', 'crypt32.lib', 'bcrypt.lib', 'version.lib',
  'd2d1.lib', 'dwrite.lib', 'windowscodecs.lib', 'winmm.lib', 'imm32.lib',
  'mfplat.lib', 'mfreadwrite.lib', 'mfuuid.lib', 'propsys.lib',
  'ws2_32.lib',
];

//--- sources ---------------------------------------------------------------
const sdkSources = [
  'public.sdk/source/main/dllmain.cpp',
  'public.sdk/source/main/pluginfactory.cpp',
  'public.sdk/source/vst/vstsinglecomponenteffect.cpp',
  // vsteditcontroller.cpp is #included by vstsinglecomponenteffect.cpp — do not compile it separately.
  'public.sdk/source/vst/vstcomponentbase.cpp',
  'public.sdk/source/vst/vstparameters.cpp',
  'public.sdk/source/vst/vstbus.cpp',
  'public.sdk/source/vst/vstinitiids.cpp',
  'public.sdk/source/common/pluginview.cpp',
  'public.sdk/source/common/commoniids.cpp',
  'base/source/fobject.cpp',
  'base/source/fstring.cpp',
  'base/source/baseiids.cpp',
  'base/source/fdebug.cpp',
  'base/source/fbuffer.cpp',
  'base/source/timer.cpp',
  'base/source/updatehandler.cpp',
  'base/source/fstreamer.cpp',
  'base/source/fdynlib.cpp',
  'base/thread/source/fcondition.cpp',
  'base/thread/source/flock.cpp',
  'pluginterfaces/base/funknown.cpp',
  'pluginterfaces/base/conststringtable.cpp',
  'pluginterfaces/base/ustring.cpp',
  'pluginterfaces/base/coreiids.cpp',
].map((p) => path.join(vst3Sdk, p));

const netSources = ['json', 'text', 'weapi', 'http', 'runtime', 'netease', 'qrcode', 'update', 'fetch', 'audio',
  'analysis', 'onnxrt', 'beatmodel', 'keymodel'].map((n) =>
  path.join(repo, 'src', 'plugin', 'net', `${n}.cpp`),
);
const uiSources = ['drag', 'nativeui', 'editor'].map((n) =>
  path.join(repo, 'src', 'plugin', 'ui', `${n}.cpp`),
);

const pluginSources = [
  path.join(repo, 'src', 'plugin', 'netmusic.cpp'),
  path.join(repo, 'src', 'plugin', 'projectstate.cpp'),
  path.join(repo, 'src', 'plugin', 'netmusicentry.cpp'),
  ...uiSources,
  ...netSources,
];

//--- process helpers -------------------------------------------------------
const activeChildren = new Set();
let abortCompiles = false;

function runTool(exe, args, { quiet = false, abortable = false } = {}) {
  return new Promise((resolve, reject) => {
    if (abortable && abortCompiles) {
      reject(new BuildError('aborted'));
      return;
    }
    const child = spawn(exe, args, { cwd: repo, stdio: ['ignore', 'pipe', 'pipe'] });
    activeChildren.add(child);
    let out = '';
    child.stdout.on('data', (d) => (out += d));
    child.stderr.on('data', (d) => (out += d));
    child.on('error', (err) => {
      activeChildren.delete(child);
      reject(err);
    });
    child.on('close', (code) => {
      activeChildren.delete(child);
      if (code !== 0) {
        const err = new Error(`${path.basename(exe)} exited ${code}`);
        err.exitCode = code;
        err.output = out;
        reject(err);
      } else {
        if (!quiet && out.trim()) console.log(out.trimEnd());
        resolve(out);
      }
    });
  });
}

async function waitForChildrenIdle(timeoutMs = 5000) {
  const started = Date.now();
  while (activeChildren.size > 0 && Date.now() - started < timeoutMs) {
    await new Promise((resolve) => setTimeout(resolve, 20));
  }
}

function cleanupTempObjects(dir) {
  for (const name of fs.readdirSync(dir)) {
    if (name.endsWith('.obj.tmp')) rmQuiet(path.join(dir, name));
  }
}

function lockedMessage(dest) {
  return (
    `无法更新 ${rel(dest)}：文件正被其它进程占用（通常是宿主 FL Studio 仍加载着本插件）。\n` +
    '        处理方式：关闭 FL Studio 后重试，或在 FL 的「插件管理」中移除/停用 Netmusic 插件后重试。'
  );
}

//--- main build ------------------------------------------------------------
async function main() {
  const argv = new Set(process.argv.slice(2));
  const force = argv.has('--force');
  const commercialEnv = /^(1|true|yes|on)$/i.test(String(process.env.NETMUSIC_COMMERCIAL_BUILD || '').trim());
  const commercial = argv.has('--commercial') || commercialEnv;

  for (const [label, p] of [
    ['clang-cl', clangCl],
    ['lld-link', lldLink],
    ['xwin', vcRoot],
    ['xwin Windows SDK', winSdkIncludeRoot],
    ['vst3sdk', vst3Sdk],
  ]) {
    if (!fs.existsSync(p)) {
      console.error(`[build] missing ${label} at ${p}\n        run: node scripts/bootstrap-toolchain.mjs`);
      process.exit(2);
    }
  }

  const vcVer = pickVersionDir(
    vcRoot,
    (dir) => fs.existsSync(path.join(dir, 'include')) && fs.existsSync(path.join(dir, 'lib', 'x64')),
  );
  if (!vcVer) {
    console.error(`[build] no usable MSVC toolset under ${rel(vcRoot)}\n        run: node scripts/bootstrap-toolchain.mjs`);
    process.exit(2);
  }
  const sdkVer = pickVersionDir(
    winSdkIncludeRoot,
    (dir, name) =>
      ['ucrt', 'um', 'shared'].every((d) => fs.existsSync(path.join(dir, d))) &&
      ['ucrt', 'um'].every((d) => fs.existsSync(path.join(winSdkLibRoot, name, d, 'x64'))),
  );
  if (!sdkVer) {
    console.error(`[build] no usable Windows SDK under ${rel(winSdkIncludeRoot)}\n        run: node scripts/bootstrap-toolchain.mjs`);
    process.exit(2);
  }

  const msvcInc = path.join(vcRoot, vcVer, 'include');
  const ucrtInc = path.join(winSdkIncludeRoot, sdkVer, 'ucrt');
  const umInc = path.join(winSdkIncludeRoot, sdkVer, 'um');
  const sharedInc = path.join(winSdkIncludeRoot, sdkVer, 'shared');
  const winrtInc = path.join(winSdkIncludeRoot, sdkVer, 'winrt');
  const msvcLib = path.join(vcRoot, vcVer, 'lib', 'x64');
  const ucrtLib = path.join(winSdkLibRoot, sdkVer, 'ucrt', 'x64');
  const umLib = path.join(winSdkLibRoot, sdkVer, 'um', 'x64');

  const sysIncludeFlags = [
    '/imsvc', msvcInc,
    '/imsvc', ucrtInc,
    '/imsvc', umInc,
    '/imsvc', sharedInc,
    ...(fs.existsSync(winrtInc) ? ['/imsvc', winrtInc] : []),
  ];
  const projectIncludeFlags = [
    `/I${vst3Sdk}`,
    `/I${path.join(repo, 'src', 'plugin')}`,
    `/I${path.join(repo, 'src', 'plugin', 'ui')}`,
    `/I${path.join(repo, 'src', 'plugin', 'net')}`,
    `/I${path.join(tc, 'onnxruntime', 'include')}`,
    `/I${path.join(repo, 'build', 'generated')}`,
  ];

  //--- assets (single-source manifest: scripts/bundle-assets.mjs) -----------
  const allAssets = [...RUNTIME_ASSETS, ...MODEL_ASSETS];
  const isAllowed = (a) => a.redistribution === 'allowed';
  const activeAssets = commercial ? allAssets.filter(isAllowed) : allAssets;
  const prunedAssets = commercial ? allAssets.filter((a) => !isAllowed(a)) : [];
  for (const a of activeAssets) {
    const src = path.join(tc, ...a.source.split('/'));
    if (!fs.existsSync(src)) {
      console.error(`[build] missing ${a.name} at ${src}\n        run: node scripts/bootstrap-toolchain.mjs`);
      process.exit(2);
    }
    if (a.sha256) {
      const digest = crypto.createHash('sha256').update(fs.readFileSync(src)).digest('hex');
      if (digest !== a.sha256) {
        console.error(`[build] ${a.name} sha256 mismatch at ${src}\n        expected ${a.sha256}\n        got      ${digest}\n        run: node scripts/bootstrap-toolchain.mjs`);
        process.exit(2);
      }
    }
  }
  const activeLicenses = selectLicensesForAssets(allAssets, activeAssets, LICENSE_FILES, {
    allowNonCommercialOnly: !commercial,
  });
  const activeLicenseNames = new Set(activeLicenses.map((l) => l.bundleName));
  for (const a of activeAssets) {
    for (const lf of a.licenseFiles || []) {
      if (!activeLicenseNames.has(lf)) {
        console.error(`[build] active asset ${a.name} requires license ${lf}, which is not shippable in this build mode`);
        process.exit(2);
      }
    }
  }
  for (const lf of FONT_ASSET.licenseFiles || []) {
    if (!activeLicenseNames.has(lf)) {
      console.error(`[build] embedded font ${FONT_ASSET.name} requires license ${lf}, which is not shippable in this build mode`);
      process.exit(2);
    }
  }
  const licenseSource = (l) =>
    l.repoPath ? path.join(repo, ...l.repoPath.split('/')) : path.join(tc, ...l.toolchainPath.split('/'));
  for (const l of activeLicenses) {
    const src = licenseSource(l);
    if (!fs.existsSync(src)) {
      console.error(`[build] missing license file ${l.bundleName} at ${src}\n        run: node scripts/bootstrap-toolchain.mjs`);
      process.exit(2);
    }
    if (l.sha256) {
      const digest = crypto.createHash('sha256').update(fs.readFileSync(src)).digest('hex');
      if (digest !== l.sha256) {
        console.error(`[build] license file ${l.bundleName} sha256 mismatch at ${src}\n        expected ${l.sha256}\n        got      ${digest}\n        run: node scripts/bootstrap-toolchain.mjs`);
        process.exit(2);
      }
    }
  }

  //--- output layout ---------------------------------------------------------
  const buildDir = path.join(repo, 'build', 'obj');
  const generatedDir = path.join(repo, 'build', 'generated');
  const distDir = path.join(repo, 'dist');
  const bundleDir = path.join(distDir, BUNDLE_DIR_NAME);
  const binDir = path.join(bundleDir, 'Contents', 'x86_64-win');
  const resourcesDir = path.join(bundleDir, 'Contents', 'Resources');
  const licensesDir = path.join(bundleDir, ...LICENSES_DIR_REL.split('/'));
  const pluginOut = path.join(binDir, 'Netmusic.vst3');
  const testModelsDir = path.join(repo, 'build', 'models');
  fs.mkdirSync(buildDir, { recursive: true });
  fs.mkdirSync(generatedDir, { recursive: true });
  fs.mkdirSync(binDir, { recursive: true });
  fs.mkdirSync(resourcesDir, { recursive: true });
  fs.mkdirSync(testModelsDir, { recursive: true });

  //--- single version source (VERSION) -> generated header + VERSIONINFO object ----------------
  const projectVersion = loadVersion(repo);
  const versionHeaderPath = path.join(generatedDir, 'netmusic_version.h');
  const versionHeaderText = generatedVersionHeader(projectVersion, 'G1oow');
  if (!fs.existsSync(versionHeaderPath) || fs.readFileSync(versionHeaderPath, 'utf8') !== versionHeaderText) {
    fs.writeFileSync(`${versionHeaderPath}.tmp`, versionHeaderText);
    fs.renameSync(`${versionHeaderPath}.tmp`, versionHeaderPath);
  }
  // MiSans Bold is linked into Netmusic.vst3 as an RT_RCDATA resource (type 10, id 101) so the UI
  // never depends on fonts installed on the machine (see ADR 0015).
  const fontPath = path.join(tc, ...FONT_ASSET.source.split('/'));
  if (!fs.existsSync(fontPath)) {
    console.error(`[build] missing ${FONT_ASSET.name} at ${fontPath}\n        run: node scripts/bootstrap-toolchain.mjs`);
    process.exit(2);
  }
  const fontBytes = fs.readFileSync(fontPath);
  const fontDigest = crypto.createHash('sha256').update(fontBytes).digest('hex');
  if (fontBytes.length !== FONT_ASSET.size || fontDigest !== FONT_ASSET.sha256) {
    console.error(`[build] ${FONT_ASSET.name} sha256/size mismatch at ${fontPath}\n        expected ${FONT_ASSET.sha256} (${FONT_ASSET.size} bytes)\n        got      ${fontDigest} (${fontBytes.length} bytes)\n        run: node scripts/bootstrap-toolchain.mjs`);
    process.exit(2);
  }
  const versionObjPath = path.join(generatedDir, 'netmusic-version.obj');
  const versionObjBytes = buildVersionObject(projectVersion, VENDOR, {
    resources: [{ type: FONT_ASSET.resourceType, id: FONT_ASSET.resourceId, data: fontBytes }],
  });
  if (!fs.existsSync(versionObjPath) || !fs.readFileSync(versionObjPath).equals(versionObjBytes)) {
    fs.writeFileSync(`${versionObjPath}.tmp`, versionObjBytes);
    fs.renameSync(`${versionObjPath}.tmp`, versionObjPath);
  }
  console.log(`[build] version ${projectVersion.version} (${PROJECT_NAME}, VERSIONINFO + embedded ${FONT_ASSET.name} resource)`);

  //--- compile: dependency-file incremental, atomic .obj ---------------------
  const argsHashFor = (src) =>
    crypto
      .createHash('sha256')
      .update(JSON.stringify({ compileFlags, sysIncludeFlags, projectIncludeFlags, src: rel(src) }))
      .digest('hex');

  const objPathsFor = (src) => {
    const base = path.join(buildDir, rel(src).replace(/[\\/.:]/g, '_'));
    return { obj: `${base}.obj`, tmp: `${base}.obj.tmp`, deps: `${base}.obj.deps.json` };
  };

  const mtimeOf = (file) => {
    try {
      return fs.statSync(file).mtimeMs;
    } catch {
      return null;
    }
  };

  function staleReasonFor(src) {
    const paths = objPathsFor(src);
    const hasObject = fs.existsSync(paths.obj);
    if (!hasObject) return 'missing';
    let meta = null;
    try {
      meta = JSON.parse(fs.readFileSync(paths.deps, 'utf8'));
    } catch {
      meta = null;
    }
    const headers = meta && Array.isArray(meta.headers) ? meta.headers : [];
    return staleReason({
      hasObject,
      meta,
      expectedArgsHash: argsHashFor(src),
      objectMtimeMs: fs.statSync(paths.obj).mtimeMs,
      dependencies: [
        { kind: 'source', path: src, mtimeMs: mtimeOf(src) },
        ...headers.map((h) => ({ kind: 'header', path: h, mtimeMs: mtimeOf(h) })),
      ],
    });
  }

  async function compileSource(src, forceCompile) {
    const paths = objPathsFor(src);
    if (!forceCompile && staleReasonFor(src) === null) return { obj: paths.obj, compiled: false };
    const compileArgs = [
      ...compileFlags, ...sysIncludeFlags, ...projectIncludeFlags,
      '/showIncludes', `/Fo${paths.tmp}`, src,
    ];
    let out;
    try {
      out = await runTool(clangCl, compileArgs, { quiet: true, abortable: true });
    } catch (err) {
      rmQuiet(paths.tmp);
      throw err;
    }
    const headers = parseShowIncludes(out);
    fs.renameSync(paths.tmp, paths.obj);
    const depsTmp = `${paths.deps}.tmp`;
    fs.writeFileSync(depsTmp, JSON.stringify({ argsHash: argsHashFor(src), headers }));
    fs.renameSync(depsTmp, paths.deps);
    return { obj: paths.obj, compiled: true };
  }

  async function linkOrFail(linkArgs, label) {
    try {
      await runTool(lldLink, linkArgs, { quiet: true });
    } catch (err) {
      if (isFileLockedError(err)) {
        const outArg = linkArgs.find((a) => a.startsWith('/OUT:'));
        throw new BuildError(lockedMessage(outArg ? outArg.slice('/OUT:'.length) : label));
      }
      const detail = stripShowIncludes(err.output || '');
      throw new BuildError(`链接 ${label} 失败（${err.message}）${detail ? `\n${detail}` : ''}`);
    }
  }

  async function compileTargets(list) {
    const compiledList = await Promise.all(list.map((src) => compileSource(src, force)));
    return { objs: compiledList.map((r) => r.obj), recompiled: compiledList.filter((r) => r.compiled).length };
  }

  const t0 = Date.now();
  const sources = [...pluginSources, ...sdkSources];
  const results = new Array(sources.length);
  let next = 0;
  let processed = 0;
  let compiled = 0;
  let failure = null;

  async function compileWorker() {
    while (!abortCompiles) {
      const i = next++;
      if (i >= sources.length) return;
      try {
        results[i] = await compileSource(sources[i], force);
        if (results[i].compiled) compiled++;
        processed++;
        process.stdout.write(`\r[build] compiled ${processed}/${sources.length} (${compiled} recompiled)`);
      } catch (err) {
        if (!failure) failure = { src: sources[i], err };
        abortCompiles = true;
        for (const child of activeChildren) {
          try {
            child.kill();
          } catch {
            /* already exited */
          }
        }
        return;
      }
    }
  }

  await Promise.all(Array.from({ length: Math.min(6, sources.length) }, compileWorker));
  process.stdout.write('\n');

  if (failure) {
    await waitForChildrenIdle();
    cleanupTempObjects(buildDir);
    const detail = stripShowIncludes(failure.err.output || '');
    console.error(`[build] FAILED compiling ${rel(failure.src)}`);
    console.error(`        ${failure.err.message}`);
    if (detail) console.error(detail);
    process.exit(1);
  }
  abortCompiles = false;

  await linkOrFail(
    [
      '/nologo', '/DLL', '/MACHINE:X64', '/OPT:REF', '/OPT:ICF', '/NOIMPLIB',
      `/OUT:${pluginOut}`,
      `/LIBPATH:${msvcLib}`, `/LIBPATH:${ucrtLib}`, `/LIBPATH:${umLib}`,
      ...results.map((r) => r.obj), versionObjPath, ...systemLibs,
    ],
    'Netmusic.vst3',
  );

  //--- probe (smoke-test host) ----------------------------------------------
  const probeOut = path.join(repo, 'build', 'probe.exe');
  const probeBuild = await compileTargets([
    path.join(repo, 'tools', 'probe', 'probe.cpp'),
    path.join(vst3Sdk, 'public.sdk', 'source', 'vst', 'vstinitiids.cpp'),
    path.join(vst3Sdk, 'public.sdk', 'source', 'common', 'commoniids.cpp'),
    path.join(vst3Sdk, 'pluginterfaces', 'base', 'coreiids.cpp'),
  ]);
  await linkOrFail(
    [
      '/nologo', '/MACHINE:X64', '/SUBSYSTEM:CONSOLE', '/DEBUG', `/PDB:${probeOut}.pdb`, `/OUT:${probeOut}`,
      `/LIBPATH:${msvcLib}`, `/LIBPATH:${ucrtLib}`, `/LIBPATH:${umLib}`,
      ...probeBuild.objs, ...systemLibs,
    ],
    'probe.exe',
  );
  console.log(`[build] ok  ${rel(probeOut)}`);

  //--- nettest (backend console tests) --------------------------------------
  const nettestOut = path.join(repo, 'build', 'nettest.exe');
  const nettestBuild = await compileTargets([path.join(repo, 'tools', 'nettest', 'nettest.cpp'), ...netSources]);
  await linkOrFail(
    [
      '/nologo', '/MACHINE:X64', '/SUBSYSTEM:CONSOLE', '/DEBUG', `/PDB:${nettestOut}.pdb`, `/OUT:${nettestOut}`,
      `/LIBPATH:${msvcLib}`, `/LIBPATH:${ucrtLib}`, `/LIBPATH:${umLib}`,
      ...nettestBuild.objs, ...systemLibs,
    ],
    'nettest.exe',
  );
  console.log(`[build] ok  ${rel(nettestOut)}`);

  //--- editortest (Win32 host for the native editor view) -------------------
  const editortestOut = path.join(repo, 'build', 'editortest.exe');
  const editortestBuild = await compileTargets([
    path.join(repo, 'tools', 'editortest', 'editortest.cpp'),
    path.join(repo, 'src', 'plugin', 'ui', 'drag.cpp'),
    path.join(vst3Sdk, 'public.sdk', 'source', 'vst', 'vstinitiids.cpp'),
    path.join(vst3Sdk, 'public.sdk', 'source', 'common', 'commoniids.cpp'),
    path.join(vst3Sdk, 'pluginterfaces', 'base', 'coreiids.cpp'),
  ]);
  await linkOrFail(
    [
      '/nologo', '/MACHINE:X64', '/SUBSYSTEM:CONSOLE', '/DEBUG', `/PDB:${editortestOut}.pdb`, `/OUT:${editortestOut}`,
      `/LIBPATH:${msvcLib}`, `/LIBPATH:${ucrtLib}`, `/LIBPATH:${umLib}`,
      ...editortestBuild.objs, ...systemLibs,
    ],
    'editortest.exe',
  );
  console.log(`[build] ok  ${rel(editortestOut)}`);
  console.log(
    `[build] test hosts recompiled: probe ${probeBuild.recompiled}, nettest ${nettestBuild.recompiled}, editortest ${editortestBuild.recompiled}`,
  );

  //--- runtime assets + licenses (after compile/link; skip unchanged copies) -
  function syncAsset(src, dest) {
    if (fs.existsSync(dest) && sameFileContent(src, dest)) return 'unchanged';
    try {
      copyFileAtomic(src, dest);
    } catch (err) {
      if (isFileLockedError(err)) throw new BuildError(lockedMessage(dest));
      throw err;
    }
    return 'copied';
  }

  let copiedAssets = 0;
  let unchangedAssets = 0;
  for (const asset of activeAssets) {
    const src = path.join(tc, ...asset.source.split('/'));
    for (const dest of [
      path.join(bundleDir, ...asset.bundleTarget.split('/')),
      path.join(repo, ...asset.testTarget.split('/')),
    ]) {
      if (syncAsset(src, dest) === 'copied') copiedAssets++;
      else unchangedAssets++;
    }
  }
  const pruned = [];
  for (const asset of prunedAssets) {
    for (const dest of [
      path.join(bundleDir, ...asset.bundleTarget.split('/')),
      path.join(repo, ...asset.testTarget.split('/')),
    ]) {
      if (fs.existsSync(dest)) {
        rmQuiet(dest);
        pruned.push(rel(dest));
      }
    }
  }

  const prunedObsolete = [];
  for (const relPath of OBSOLETE_BUNDLE_FILES) {
    const p = path.join(bundleDir, ...relPath.split('/'));
    if (fs.existsSync(p)) {
      rmQuiet(p);
      prunedObsolete.push(rel(p));
    }
  }
  for (const relPath of OBSOLETE_TEST_FILES) {
    const p = path.join(repo, ...relPath.split('/'));
    if (fs.existsSync(p)) {
      rmQuiet(p);
      prunedObsolete.push(rel(p));
    }
  }
  if (prunedObsolete.length) console.log(`[build] removed obsolete assets: ${prunedObsolete.join(', ')}`);

  fs.mkdirSync(licensesDir, { recursive: true });
  const licenseNames = new Set();
  for (const l of activeLicenses) {
    const dest = path.join(licensesDir, l.bundleName);
    try {
      fs.copyFileSync(licenseSource(l), dest);
    } catch (err) {
      if (isFileLockedError(err)) throw new BuildError(lockedMessage(dest));
      throw err;
    }
    licenseNames.add(l.bundleName);
  }
  for (const name of fs.readdirSync(licensesDir)) {
    if (!licenseNames.has(name)) rmQuiet(path.join(licensesDir, name));
  }

  const sizeKb = (fs.statSync(pluginOut).size / 1024).toFixed(0);
  console.log(`[build] ok  ${rel(pluginOut)}  (${sizeKb} KB)  in ${((Date.now() - t0) / 1000).toFixed(1)}s`);
  console.log(`[build] assets: ${copiedAssets} copied, ${unchangedAssets} unchanged`);
  console.log(`[build] bundle assets: ${activeAssets.map((a) => `${a.name} [${a.licenseLabel}]`).join(', ')}`);
  if (commercial) console.log('[build] commercial build: restricted assets excluded and stale copies removed');
  if (pruned.length) console.log(`[build] removed stale restricted assets: ${pruned.join(', ')}`);
  console.log(`[build] licenses (${activeLicenses.length}): ${activeLicenses.map((l) => l.bundleName).join(', ')} -> ${rel(licensesDir)}`);

  //--- tests (--test runs the windowless and windowed host tests) -----------
  if (argv.has('--test')) {
    function runInherit(exe, args) {
      return new Promise((resolve, reject) => {
        const child = spawn(exe, args, { cwd: repo, stdio: 'inherit' });
        child.on('error', reject);
        child.on('close', (code) => resolve(code ?? 1));
      });
    }
    const tests = [
      ['probe', probeOut, []],
      ['nettest selftest', nettestOut, ['selftest']],
      ['editortest', editortestOut, []],
    ];
    const failures = [];
    for (const [label, exe, args] of tests) {
      console.log(`\n[test] ${label}`);
      const code = await runInherit(exe, args);
      if (code !== 0) failures.push(`${label} (exit ${code})`);
    }
    if (failures.length) {
      console.error(`\n[test] FAILED: ${failures.join(', ')}`);
      process.exit(1);
    }
    console.log('\n[test] all passed');
  }
}

//--- offline self-test -------------------------------------------------------
function runSelfTestTool(exe, args) {
  return new Promise((resolve, reject) => {
    const child = spawn(exe, args, { cwd: repo, stdio: ['ignore', 'pipe', 'pipe'] });
    let out = '';
    child.stdout.on('data', (d) => (out += d));
    child.stderr.on('data', (d) => (out += d));
    child.on('error', reject);
    child.on('close', (code) => resolve({ code: code ?? 1, out }));
  });
}

async function runSelfTest() {
  let checks = 0;
  const ok = (cond, msg) => {
    if (!cond) throw new Error(`self-test assertion failed: ${msg}`);
    checks++;
    console.log(`ok - ${msg}`);
  };
  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'netmusic-t16-selftest-'));
  try {
    // 1. toolchain version dirs are picked numerically, never by readdir order
    const vroot = path.join(tmp, 'ver');
    for (const [name, valid] of [
      ['14.9.1', true], ['14.10.0', true], ['14.44.17.14', true], ['14.10.0.1', true], ['14.50.0', false],
    ]) {
      fs.mkdirSync(path.join(vroot, name, ...(valid ? ['include'] : ['broken'])), { recursive: true });
    }
    const picked = pickVersionDir(vroot, (dir) => fs.existsSync(path.join(dir, 'include')));
    ok(picked === '14.44.17.14', `numeric version pick selects 14.44.17.14, not lexicographic 14.9.1 (got ${picked})`);
    ok(compareVersionNamesDesc('14.10.0', '14.9.1') < 0, 'compareVersionNamesDesc ranks 14.10.0 above 14.9.1');
    ok(compareVersionNamesDesc('14.10.0.1', '14.10.0') < 0, 'compareVersionNamesDesc ranks 14.10.0.1 above 14.10.0');
    ok(pickVersionDir(path.join(tmp, 'missing-dir'), () => true) === null, 'missing version root resolves to null');

    // 2. /showIncludes parsing
    const parsed = parseShowIncludes(
      'Note: including file: C:\\a\\b.h\r\n  Note: including file:   C:\\c\\d.h  \r\nunit.cpp(1): error C2065\r\n',
    );
    ok(
      parsed.length === 2 && parsed[0] === path.normalize('C:\\a\\b.h') && parsed[1] === path.normalize('C:\\c\\d.h'),
      'parseShowIncludes extracts every header path',
    );
    ok(
      stripShowIncludes('Note: including file: C:\\a\\b.h\nunit.cpp(3): error C2065') === 'unit.cpp(3): error C2065',
      'stripShowIncludes removes include notes from diagnostics',
    );

    // 3. incremental staleness rules
    const base = {
      hasObject: true,
      meta: { argsHash: 'h1', headers: [] },
      expectedArgsHash: 'h1',
      objectMtimeMs: 1000,
      dependencies: [
        { kind: 'source', path: 'a.cpp', mtimeMs: 900 },
        { kind: 'header', path: 'b.h', mtimeMs: 800 },
      ],
    };
    ok(staleReason(base) === null, 'up-to-date object is reused');
    ok(staleReason({ ...base, expectedArgsHash: 'h2' }) === 'compile-args-changed', 'changed compile args invalidate the object');
    ok(
      staleReason({ ...base, dependencies: [base.dependencies[0], { ...base.dependencies[1], mtimeMs: 1000 }] }) === 'header-changed',
      'a newer included header invalidates the object',
    );
    ok(
      staleReason({ ...base, dependencies: [{ kind: 'source', path: 'a.cpp', mtimeMs: 1000 }] }) === 'source-changed',
      'a rewritten source invalidates the object',
    );
    ok(
      staleReason({ ...base, dependencies: [base.dependencies[0], { kind: 'header', path: 'gone.h', mtimeMs: null }] }) ===
        'missing-dependency:gone.h',
      'a deleted included header invalidates the object',
    );
    ok(staleReason({ ...base, hasObject: false }) === 'missing', 'missing object rebuilds');
    ok(staleReason({ ...base, meta: null }) === 'no-dependency-file', 'missing dependency file rebuilds');

    // 4. real compiler round trip: /showIncludes records the helper header, then touching it rebuilds
    ok(fs.existsSync(clangCl), 'clang-cl present for the compile round trip');
    const cdir = path.join(tmp, 'compile');
    fs.mkdirSync(cdir, { recursive: true });
    const hdr = path.join(cdir, 'helper.h');
    fs.writeFileSync(hdr, '#pragma once\ninline int helper_value() { return 7; }\n');
    const unit = path.join(cdir, 'unit.cpp');
    fs.writeFileSync(unit, '#include "helper.h"\nint unit_value() { return helper_value(); }\n');
    const tmpObj = path.join(cdir, 'unit.obj.tmp');
    const compiled = await runSelfTestTool(clangCl, ['/nologo', '/c', '/std:c++20', '/showIncludes', `/Fo${tmpObj}`, unit]);
    ok(compiled.code === 0, 'clang-cl compiles the round-trip fixture');
    const headers = parseShowIncludes(compiled.out);
    ok(
      headers.some((h) => path.resolve(h).toLowerCase() === path.resolve(hdr).toLowerCase()),
      '/showIncludes lists the included helper header',
    );
    ok(fs.existsSync(tmpObj), 'the compiler output lands on the temporary object first');
    fs.renameSync(tmpObj, path.join(cdir, 'unit.obj'));
    ok(!fs.existsSync(tmpObj), 'the temporary object is renamed into place');
    const future = fs.statSync(hdr).mtimeMs + 2000;
    fs.utimesSync(hdr, future / 1000, future / 1000);
    const reasonAfterTouch = staleReason({
      hasObject: true,
      meta: { argsHash: 'x', headers },
      expectedArgsHash: 'x',
      objectMtimeMs: fs.statSync(path.join(cdir, 'unit.obj')).mtimeMs,
      dependencies: [
        { kind: 'source', path: unit, mtimeMs: fs.statSync(unit).mtimeMs },
        ...headers.map((h) => ({ kind: 'header', path: h, mtimeMs: fs.statSync(h).mtimeMs })),
      ],
    });
    ok(reasonAfterTouch === 'header-changed', 'touching an included test/SDK header schedules a rebuild');

    // 5. asset copying: identical content is skipped, changed content (same size) is refreshed
    const asrc = path.join(cdir, 'asset.bin');
    const adest = path.join(cdir, 'out', 'asset.bin');
    fs.writeFileSync(asrc, 'AAAA1111');
    copyFileAtomic(asrc, adest);
    ok(fs.readFileSync(adest, 'utf8') === 'AAAA1111', 'copyFileAtomic writes the destination');
    ok(sameFileContent(asrc, adest), 'sameFileContent detects identical assets (skip copy)');
    fs.writeFileSync(adest, 'BBBB2222');
    ok(!sameFileContent(asrc, adest), 'sameFileContent detects same-size changed content');
    copyFileAtomic(asrc, adest);
    ok(fs.readFileSync(adest, 'utf8') === 'AAAA1111', 'changed destination is refreshed');
    ok(!fs.readdirSync(path.dirname(adest)).some((n) => n.includes('.tmp-')), 'no temporary copies are left behind');
    ok(isFileLockedError({ code: 'EPERM' }) && isFileLockedError({ code: 'EBUSY' }), 'sharing violations are classified as locked');
    ok(isFileLockedError({ message: 'lld-link.exe exited 1', output: 'LNK1104: cannot open file' }), 'LNK1104 is classified as locked');
    ok(!isFileLockedError({ code: 'ENOENT', message: 'not found' }), 'unrelated errors are not classified as locked');

    // 6. asset/license manifest (single source of truth for the bundle and #20 packaging)
    for (const a of [...RUNTIME_ASSETS, ...MODEL_ASSETS]) {
      ok(/^[a-f0-9]{64}$/.test(a.sha256 || '') && Number.isInteger(a.size) && a.size > 0, `asset pins sha256 + size: ${a.name}`);
      ok(typeof a.redistribution === 'string' && typeof a.commercialUse === 'boolean', `redistribution flags present: ${a.name}`);
      ok(Array.isArray(a.licenseFiles) && a.licenseFiles.length > 0, `asset names its license files: ${a.name}`);
      for (const lf of a.licenseFiles) ok(LICENSE_FILES.some((l) => l.bundleName === lf), `license listed for ${a.name}: ${lf}`);
      const src = path.join(tc, ...a.source.split('/'));
      const digest = fs.existsSync(src) ? crypto.createHash('sha256').update(fs.readFileSync(src)).digest('hex') : '';
      ok(fs.existsSync(src) && digest === a.sha256, `toolchain asset matches manifest sha256: ${a.name}`);
    }
    for (const l of LICENSE_FILES) {
      const src = l.repoPath ? path.join(repo, ...l.repoPath.split('/')) : path.join(tc, ...l.toolchainPath.split('/'));
      ok(fs.existsSync(src), `license source present: ${l.bundleName}`);
      ok(/^[a-f0-9]{64}$/.test(l.sha256 || ''), `license pinned sha256: ${l.bundleName}`);
      if (l.sha256 && fs.existsSync(src)) {
        ok(crypto.createHash('sha256').update(fs.readFileSync(src)).digest('hex') === l.sha256,
          `license source matches sha256: ${l.bundleName}`);
      }
    }
    ok(MODEL_ASSETS.length === 2 && MODEL_ASSETS.every((m) => m.redistribution === 'allowed' && m.commercialUse === true),
      'both bundled models allow public + commercial redistribution');
    ok(MODEL_ASSETS.some((m) => m.role === 'bpm' && m.name === 'beat_this_small0.onnx') &&
       MODEL_ASSETS.some((m) => m.role === 'key' && m.name === 'drone-v2.onnx'),
      'model pair is Beat This! small0 + drone-v2.onnx');
    ok(!MODEL_ASSETS.some((m) => m.id === 'skey' || /skey|keynet/i.test(m.name)), 'retired S-KEY and keynet models are not bundled');
    ok(OBSOLETE_BUNDLE_FILES.includes('Contents/Resources/skey.onnx') &&
       OBSOLETE_BUNDLE_FILES.includes('Contents/Resources/licenses/skey-weights-NOTICE.txt') &&
       OBSOLETE_BUNDLE_FILES.includes('Contents/Resources/keynet.onnx') &&
       OBSOLETE_TEST_FILES.includes('build/models/keynet.onnx'),
      'obsolete S-KEY and keynet bundle files are pruned');
    ok(FONT_ASSET.name === 'MiSans-Bold.ttf' && /^[a-f0-9]{64}$/.test(FONT_ASSET.sha256) &&
       FONT_ASSET.resourceType === 10 && FONT_ASSET.resourceId === 101 &&
       FONT_ASSET.licenseFiles.every((lf) => LICENSE_FILES.some((l) => l.bundleName === lf && !l.nonCommercialOnly)),
      'embedded MiSans font pin, resource id and license references are declared');
    const analysisSrc = fs.readFileSync(path.join(repo, 'src', 'plugin', 'net', 'analysis.cpp'), 'utf8');
    ok(analysisSrc.includes(`kModelFingerprint = "${MODEL_FINGERPRINT}"`), 'cache model fingerprint matches the manifest');
    // Synthetic restricted entries prove the commercial filters still exclude restricted assets
    // and that license selection follows the active asset references.
    const fakeModel = { id: 'restricted-x', redistribution: 'non-commercial-research', licenseFiles: ['restricted-notice.txt'] };
    const fakeNotice = { bundleName: 'restricted-notice.txt', nonCommercialOnly: true };
    const fakeSdk = { bundleName: 'always-LICENSE.txt', nonCommercialOnly: false };
    const activeDefault = [...RUNTIME_ASSETS, ...MODEL_ASSETS, fakeModel];
    const activeCommercial = activeDefault.filter((a) => a.redistribution === 'allowed');
    ok(activeCommercial.every((a) => a.redistribution === 'allowed') && activeDefault.some((a) => a.id === 'restricted-x'),
      'commercial builds exclude restricted assets while default builds keep them');
    const commercialLicenses = selectLicensesForAssets(
      activeDefault,
      activeCommercial,
      [...LICENSE_FILES, fakeNotice, fakeSdk],
      { allowNonCommercialOnly: false },
    );
    ok(commercialLicenses.some((l) => l.bundleName === 'always-LICENSE.txt') &&
       LICENSE_FILES.filter((l) => !l.nonCommercialOnly && ![...RUNTIME_ASSETS, ...MODEL_ASSETS].some((a) => (a.licenseFiles || []).includes(l.bundleName)))
         .every((l) => commercialLicenses.some((c) => c.bundleName === l.bundleName)),
      'license selection keeps notices unreferenced by any asset (VST3 SDK) in commercial builds');
    ok(!commercialLicenses.some((l) => l.bundleName === 'restricted-notice.txt'),
      'a license referenced only by an excluded asset and non-commercial-only notices are dropped in commercial builds');
    const defaultLicenses = selectLicensesForAssets(activeDefault, activeDefault, [...LICENSE_FILES, fakeNotice, fakeSdk]);
    ok(defaultLicenses.some((l) => l.bundleName === 'restricted-notice.txt') &&
       defaultLicenses.length === LICENSE_FILES.length + 2,
      'default builds keep the restricted asset license and non-commercial notices');
    ok([...RUNTIME_ASSETS, ...MODEL_ASSETS].every((a) => (a.licenseFiles || []).every((lf) =>
       LICENSE_FILES.some((l) => l.bundleName === lf && !l.nonCommercialOnly))),
      'every bundled asset license is shippable in commercial builds');

    // 7. single version source: VERSION parses, header/object generation is deterministic and carries the version
    const parsedVersion = parseVersion('8.9.10');
    ok(parsedVersion.version === '8.9.10' && parsedVersion.major === 8 && parsedVersion.minor === 9 && parsedVersion.patch === 10,
      'parseVersion accepts major.minor.patch');
    let badVersion = '';
    try { parseVersion('v1.2'); } catch (err) { badVersion = err.message; }
    ok(badVersion.includes('major.minor.patch'), 'parseVersion rejects malformed versions with a Chinese error');
    const repoVersion = loadVersion(repo);
    const header = generatedVersionHeader(repoVersion, 'G1oow');
    ok(header.includes(`#define NETMUSIC_VERSION_STRING L"${repoVersion.version}"`) &&
       header.includes('#define NETMUSIC_VERSION_MAJOR ') &&
       header.includes('#define NETMUSIC_PRODUCT_NAME L"Netmusic"'),
      'generated version header exposes the repo VERSION string');
    const objA = buildVersionObject(repoVersion, 'G1oow');
    const objB = buildVersionObject(repoVersion, 'G1oow');
    ok(objA.equals(objB), 'VERSIONINFO COFF object generation is deterministic');
    ok(objA.readUInt16LE(0) === 0x8664 && objA.readUInt16LE(2) === 2 &&
       objA.subarray(20, 28).toString('ascii') === '.rsrc$01' &&
       objA.subarray(60, 68).toString('ascii') === '.rsrc$02',
      'VERSIONINFO object is an AMD64 COFF with .rsrc$01/.rsrc$02 sections');
    ok(objA.includes(Buffer.from(`${repoVersion.version}\0`, 'utf16le')) &&
       objA.includes(Buffer.from('Netmusic\0', 'utf16le')) &&
       objA.includes(Buffer.from('G1oow\0', 'utf16le')),
      'VERSIONINFO payload embeds the version and identity strings as UTF-16');
    const fakeFontRes = Buffer.from('FAKE-MISANS-RESOURCE-PAYLOAD', 'ascii');
    const objR = buildVersionObject(repoVersion, 'G1oow', { resources: [{ type: 10, id: 101, data: fakeFontRes }] });
    ok(objR.readUInt16LE(0) === 0x8664 && objR.readUInt16LE(2) === 2 && objR.includes(fakeFontRes) && !objR.equals(objA),
      'extra resource entries are merged into the same COFF .rsrc tree');
    ok(objR.readUInt16LE(20 + 32) === 2 && objA.readUInt16LE(20 + 32) === 1,
      'resource object carries one ADDR32NB relocation per data entry');

    console.log(`SELF-TEST OK (${checks} assertions, offline)`);
  } finally {
    fs.rmSync(tmp, { recursive: true, force: true });
  }
}

//--- entry -------------------------------------------------------------------
const invokedPath = process.argv[1] ? path.resolve(process.argv[1]) : '';
const thisPath = path.resolve(fileURLToPath(import.meta.url));
const isMain = process.platform === 'win32' ? invokedPath.toLowerCase() === thisPath.toLowerCase() : invokedPath === thisPath;

if (isMain) {
  const args = new Set(process.argv.slice(2));
  try {
    if (args.has('--self-test')) {
      await runSelfTest();
    } else {
      await main();
    }
  } catch (err) {
    if (err instanceof BuildError) {
      console.error(`\n[build] FAILED: ${err.message}`);
    } else {
      console.error(`\n[build] FAILED: ${err && err.stack ? err.stack : err}`);
    }
    process.exit(1);
  }
}
