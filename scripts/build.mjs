#!/usr/bin/env node
// Repo-local build for the Netmusic VST3 plugin.
// Toolchain lives in /.toolchain (gitignored) — see docs/adr/0002-repo-local-toolchain.md.
// Usage: node scripts/build.mjs [--force]
import { spawn } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const repo = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const tc = path.join(repo, '.toolchain');
const rel = (p) => path.relative(repo, p).replaceAll('\\', '/');

//--- toolchain paths -------------------------------------------------------
const llvmBin = path.join(tc, 'llvm', 'bin');
const clangCl = path.join(llvmBin, 'clang-cl.exe');
const lldLink = path.join(llvmBin, 'lld-link.exe');
const xwin = path.join(tc, 'xwin');
const vcRoot = path.join(xwin, 'VC', 'Tools', 'MSVC');
const winSdkIncludeRoot = path.join(xwin, 'Windows Kits', '10', 'Include');
const winSdkLibRoot = path.join(xwin, 'Windows Kits', '10', 'Lib');
const vst3Sdk = path.join(tc, 'vst3sdk');
const webview2 = path.join(tc, 'webview2');

for (const [label, p] of [
  ['clang-cl', clangCl],
  ['lld-link', lldLink],
  ['xwin', vcRoot],
  ['xwin Windows SDK', winSdkIncludeRoot],
  ['vst3sdk', vst3Sdk],
  ['webview2', webview2],
]) {
  if (!fs.existsSync(p)) {
    console.error(`[build] missing ${label} at ${p}\n        run: node scripts/bootstrap-toolchain.mjs`);
    process.exit(2);
  }
}

const vcVer = fs.readdirSync(vcRoot)[0];
const sdkVer = fs.readdirSync(winSdkIncludeRoot)[0];
const msvcInc = path.join(vcRoot, vcVer, 'include');
const ucrtInc = path.join(winSdkIncludeRoot, sdkVer, 'ucrt');
const umInc = path.join(winSdkIncludeRoot, sdkVer, 'um');
const sharedInc = path.join(winSdkIncludeRoot, sdkVer, 'shared');
const winrtInc = path.join(winSdkIncludeRoot, sdkVer, 'winrt');
const msvcLib = path.join(vcRoot, vcVer, 'lib', 'x64');
const ucrtLib = path.join(winSdkLibRoot, sdkVer, 'ucrt', 'x64');
const umLib = path.join(winSdkLibRoot, sdkVer, 'um', 'x64');

//--- flags -----------------------------------------------------------------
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
  `/I${path.join(webview2, 'build', 'native', 'include')}`,
];
const compileFlags = [
  '/nologo', '/c', '/std:c++20', '/EHsc', '/MT', '/O2', '/utf-8',
  '/DWIN32', '/D_WINDOWS', '/DUNICODE', '/D_UNICODE', '/D_CRT_SECURE_NO_WARNINGS', '/DNOMINMAX',
  '/DRELEASE=1', '/DNDEBUG',
  '/clang:-Wno-pragma-pack', '/clang:-Wno-unused-command-line-argument',
];
const systemLibs = [
  'kernel32.lib', 'user32.lib', 'gdi32.lib', 'ole32.lib', 'oleaut32.lib', 'advapi32.lib',
  'shell32.lib', 'shlwapi.lib', 'winhttp.lib', 'crypt32.lib', 'bcrypt.lib', 'version.lib',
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

const netSources = ['json', 'text', 'weapi', 'http', 'runtime', 'netease', 'fetch'].map((n) =>
  path.join(repo, 'src', 'plugin', 'net', `${n}.cpp`),
);

const uiSources = ['fonts', 'drag', 'webview', 'editor'].map((n) =>
  path.join(repo, 'src', 'plugin', 'ui', `${n}.cpp`),
);

const pluginSources = [
  path.join(repo, 'src', 'plugin', 'netmusic.cpp'),
  path.join(repo, 'src', 'plugin', 'netmusicentry.cpp'),
  ...uiSources,
  ...netSources,
];

const buildDir = path.join(repo, 'build', 'obj');
const distDir = path.join(repo, 'dist');
const bundleDir = path.join(distDir, 'Netmusic.vst3');
const binDir = path.join(bundleDir, 'Contents', 'x86_64-win');
const pluginOut = path.join(binDir, 'Netmusic.vst3');

//--- helpers ---------------------------------------------------------------
function run(exe, args, { quiet = false } = {}) {
  return new Promise((resolve, reject) => {
    const child = spawn(exe, args, { cwd: repo, stdio: ['ignore', 'pipe', 'pipe'] });
    let out = '';
    child.stdout.on('data', (d) => (out += d));
    child.stderr.on('data', (d) => (out += d));
    child.on('error', reject);
    child.on('close', (code) => {
      if (code !== 0) {
        reject(new Error(`${path.basename(exe)} exited ${code}\n${out}`));
      } else {
        if (!quiet && out.trim()) console.log(out.trimEnd());
        resolve(out);
      }
    });
  });
}

function objPathFor(src) {
  const name = rel(src).replace(/[\\/.:]/g, '_') + '.obj';
  return path.join(buildDir, name);
}

async function compileSource(src, force) {
  const obj = objPathFor(src);
  if (!force && fs.existsSync(obj) && fs.statSync(obj).mtimeMs >= fs.statSync(src).mtimeMs) {
    return obj;
  }
  const args = [...compileFlags, ...sysIncludeFlags, ...projectIncludeFlags, `/Fo${obj}`, src];
  try {
    await run(clangCl, args, { quiet: true });
  } catch (err) {
    console.error(`\n[build] FAILED compiling ${rel(src)}\n${err.message}`);
    process.exit(1);
  }
  return obj;
}

async function pool(items, worker, concurrency = 6) {
  const results = new Array(items.length);
  let next = 0;
  const runners = Array.from({ length: Math.min(concurrency, items.length) }, async () => {
    while (true) {
      const i = next++;
      if (i >= items.length) return;
      results[i] = await worker(items[i]);
    }
  });
  await Promise.all(runners);
  return results;
}

//--- build -----------------------------------------------------------------
const force = process.argv.includes('--force');
fs.mkdirSync(buildDir, { recursive: true });
fs.mkdirSync(binDir, { recursive: true });

const t0 = Date.now();
const sources = [...pluginSources, ...sdkSources];
let done = 0;
const objs = await pool(sources, async (src) => {
  const obj = await compileSource(src, force);
  done++;
  process.stdout.write(`\r[build] compiled ${done}/${sources.length}`);
  return obj;
});
process.stdout.write('\n');

const linkArgs = [
  '/nologo', '/DLL', '/MACHINE:X64', '/OPT:REF', '/OPT:ICF',
  `/OUT:${pluginOut}`,
  `/LIBPATH:${msvcLib}`, `/LIBPATH:${ucrtLib}`, `/LIBPATH:${umLib}`,
  ...objs, ...systemLibs,
];
await run(lldLink, linkArgs, { quiet: true });

// WebView2Loader.dll must ship next to the plugin binary (used by the editor later).
const wv2Loader = path.join(webview2, 'build', 'native', 'x64', 'WebView2Loader.dll');
if (fs.existsSync(wv2Loader)) fs.copyFileSync(wv2Loader, path.join(binDir, 'WebView2Loader.dll'));

// UI assets ship inside the bundle: src/ui -> Contents/Resources/ui.
const uiSrcDir = path.join(repo, 'src', 'ui');
const uiOutDir = path.join(bundleDir, 'Contents', 'Resources', 'ui');
if (fs.existsSync(uiSrcDir)) {
  fs.rmSync(uiOutDir, { recursive: true, force: true });
  fs.mkdirSync(uiOutDir, { recursive: true });
  const uiFiles = fs.readdirSync(uiSrcDir).filter((name) => fs.statSync(path.join(uiSrcDir, name)).isFile());
  for (const name of uiFiles) fs.copyFileSync(path.join(uiSrcDir, name), path.join(uiOutDir, name));
  console.log(`[build] ok  ${rel(uiOutDir)}  (${uiFiles.length} files)`);
}

//--- probe (smoke-test host) ------------------------------------------------
const probeSrc = path.join(repo, 'tools', 'probe', 'probe.cpp');
const probeOut = path.join(repo, 'build', 'probe.exe');
const probeObjs = await Promise.all(
  [
    probeSrc,
    path.join(vst3Sdk, 'public.sdk', 'source', 'vst', 'vstinitiids.cpp'),
    path.join(vst3Sdk, 'public.sdk', 'source', 'common', 'commoniids.cpp'),
    path.join(vst3Sdk, 'pluginterfaces', 'base', 'coreiids.cpp'),
  ].map((src) => compileSource(src, force)),
);
await run(
  lldLink,
  [
    '/nologo', '/MACHINE:X64', '/SUBSYSTEM:CONSOLE', `/OUT:${probeOut}`,
    `/LIBPATH:${msvcLib}`, `/LIBPATH:${ucrtLib}`, `/LIBPATH:${umLib}`,
    ...probeObjs, ...systemLibs,
  ],
  { quiet: true },
);
console.log(`[build] ok  ${rel(probeOut)}`);

//--- nettest (backend console tests) ---------------------------------------
const nettestSrc = path.join(repo, 'tools', 'nettest', 'nettest.cpp');
const nettestOut = path.join(repo, 'build', 'nettest.exe');
const nettestObjs = await Promise.all([nettestSrc, ...netSources].map((src) => compileSource(src, force)));
await run(
  lldLink,
  [
    '/nologo', '/MACHINE:X64', '/SUBSYSTEM:CONSOLE', `/OUT:${nettestOut}`,
    `/LIBPATH:${msvcLib}`, `/LIBPATH:${ucrtLib}`, `/LIBPATH:${umLib}`,
    ...nettestObjs, ...systemLibs,
  ],
  { quiet: true },
);
console.log(`[build] ok  ${rel(nettestOut)}`);

//--- editortest (Win32 host for the editor view + WebView2 bridge) ---------
const editortestSrc = path.join(repo, 'tools', 'editortest', 'editortest.cpp');
const editortestOut = path.join(repo, 'build', 'editortest.exe');
const editortestObjs = await Promise.all(
  [
    editortestSrc,
    path.join(repo, 'src', 'plugin', 'ui', 'fonts.cpp'),
    path.join(repo, 'src', 'plugin', 'ui', 'drag.cpp'),
    path.join(vst3Sdk, 'public.sdk', 'source', 'vst', 'vstinitiids.cpp'),
    path.join(vst3Sdk, 'public.sdk', 'source', 'common', 'commoniids.cpp'),
    path.join(vst3Sdk, 'pluginterfaces', 'base', 'coreiids.cpp'),
  ].map((src) => compileSource(src, force)),
);
await run(
  lldLink,
  [
    '/nologo', '/MACHINE:X64', '/SUBSYSTEM:CONSOLE', `/OUT:${editortestOut}`,
    `/LIBPATH:${msvcLib}`, `/LIBPATH:${ucrtLib}`, `/LIBPATH:${umLib}`,
    ...editortestObjs, ...systemLibs,
  ],
  { quiet: true },
);
console.log(`[build] ok  ${rel(editortestOut)}`);

const sizeKb = (fs.statSync(pluginOut).size / 1024).toFixed(0);
console.log(`[build] ok  ${rel(pluginOut)}  (${sizeKb} KB)  in ${((Date.now() - t0) / 1000).toFixed(1)}s`);
