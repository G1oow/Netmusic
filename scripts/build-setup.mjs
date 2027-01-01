#!/usr/bin/env node
// Builds the native installer stub (tools/setup/setup.cpp) with the repo-local toolchain.
// The stub is a standalone GUI executable (no PDB, deterministic) that carries its own
// VERSIONINFO resource (VFT_APP, "Netmusic VST3 安装程序").
// Usage: node scripts/build-setup.mjs [--repo-root <dir>] [--force] [--source <cpp>] [--out <exe>] [--self-test]
//   --repo-root <dir>  repository root holding VERSION and .toolchain (default: this script's parent)
//   --force            recompile even when the object file's dependency metadata is still valid
//   --source <cpp>     installer source (default: <repoRoot>/tools/setup/setup.cpp)
//   --out <exe>        output executable (default: <repoRoot>/build/setup-stub.exe)
//   --self-test        offline checks + a real fixture compile/link round-trip in a temp directory
import { spawn } from 'node:child_process';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import {
  isFileLockedError,
  parseShowIncludes,
  pickVersionDir,
  rmQuiet,
  staleReason,
  stripShowIncludes,
} from './build-lib.mjs';
import { generatedVersionHeader, loadVersion, parseVersion, VENDOR } from './version.mjs';
import { buildVersionObject, fixedFileInfo } from './version-resource.mjs';

const defaultRepoRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');

// Thrown for failures we can explain to the user; printed without a stack trace.
class SetupBuildError extends Error {}

// No /Z7 and no /DEBUG: the stub must not depend on a PDB and the output stays deterministic.
const compileFlags = [
  '/nologo', '/c', '/std:c++20', '/EHsc', '/MT', '/O2', '/utf-8',
  '/DWIN32', '/D_WINDOWS', '/DUNICODE', '/D_UNICODE', '/D_CRT_SECURE_NO_WARNINGS', '/DNOMINMAX',
  '/DRELEASE=1', '/DNDEBUG',
  '/clang:-Wno-pragma-pack', '/clang:-Wno-unused-command-line-argument',
];
const systemLibs = [
  'kernel32.lib', 'user32.lib', 'gdi32.lib', 'ole32.lib', 'oleaut32.lib', 'advapi32.lib',
  'shell32.lib', 'shlwapi.lib', 'comdlg32.lib', 'comctl32.lib', 'bcrypt.lib', 'cabinet.lib',
  'version.lib', 'uuid.lib',
];
const setupVersionOptions = {
  fileType: 1, // VFT_APP
  fileDescription: 'Netmusic VST3 安装程序',
  internalName: 'NetmusicSetup',
  originalFilename: 'setup.exe',
};

function relOrFull(root, p) {
  const rel = path.relative(root, p);
  return rel && !rel.startsWith('..') && !path.isAbsolute(rel) ? rel.replaceAll('\\', '/') : p;
}

function runTool(exe, args, cwd) {
  return new Promise((resolve, reject) => {
    const child = spawn(exe, args, { cwd, stdio: ['ignore', 'pipe', 'pipe'] });
    let out = '';
    child.stdout.on('data', (d) => (out += d));
    child.stderr.on('data', (d) => (out += d));
    child.on('error', (err) => reject(err));
    child.on('close', (code) => {
      if (code !== 0) {
        const err = new Error(`${path.basename(exe)} exited ${code}`);
        err.exitCode = code;
        err.output = out;
        reject(err);
      } else {
        resolve(out);
      }
    });
  });
}

//--- toolchain ---------------------------------------------------------------
// toolchainDir defaults to <repoRoot>/.toolchain; the self-test points it at the real repo's
// toolchain while keeping every generated/compiled artifact inside a temp directory.
function resolveToolchain(toolchainDir) {
  const tc = path.resolve(toolchainDir);
  const llvmBin = path.join(tc, 'llvm', 'bin');
  const clangCl = path.join(llvmBin, 'clang-cl.exe');
  const lldLink = path.join(llvmBin, 'lld-link.exe');
  const xwin = path.join(tc, 'xwin');
  const vcRoot = path.join(xwin, 'VC', 'Tools', 'MSVC');
  const winSdkIncludeRoot = path.join(xwin, 'Windows Kits', '10', 'Include');
  const winSdkLibRoot = path.join(xwin, 'Windows Kits', '10', 'Lib');
  for (const [label, p] of [
    ['clang-cl', clangCl],
    ['lld-link', lldLink],
    ['xwin', vcRoot],
    ['xwin Windows SDK', winSdkIncludeRoot],
  ]) {
    if (!fs.existsSync(p)) {
      throw new SetupBuildError(`缺少工具链组件 ${label}：${p}\n        请先运行: node scripts/bootstrap-toolchain.mjs`);
    }
  }
  const vcVer = pickVersionDir(
    vcRoot,
    (dir) => fs.existsSync(path.join(dir, 'include')) && fs.existsSync(path.join(dir, 'lib', 'x64')),
  );
  if (!vcVer) {
    throw new SetupBuildError(`找不到可用的 MSVC 工具集：${vcRoot}\n        请先运行: node scripts/bootstrap-toolchain.mjs`);
  }
  const sdkVer = pickVersionDir(
    winSdkIncludeRoot,
    (dir, name) =>
      ['ucrt', 'um', 'shared'].every((d) => fs.existsSync(path.join(dir, d))) &&
      ['ucrt', 'um'].every((d) => fs.existsSync(path.join(winSdkLibRoot, name, d, 'x64'))),
  );
  if (!sdkVer) {
    throw new SetupBuildError(`找不到可用的 Windows SDK：${winSdkIncludeRoot}\n        请先运行: node scripts/bootstrap-toolchain.mjs`);
  }
  return {
    root: tc,
    clangCl,
    lldLink,
    msvcInc: path.join(vcRoot, vcVer, 'include'),
    ucrtInc: path.join(winSdkIncludeRoot, sdkVer, 'ucrt'),
    umInc: path.join(winSdkIncludeRoot, sdkVer, 'um'),
    sharedInc: path.join(winSdkIncludeRoot, sdkVer, 'shared'),
    winrtInc: path.join(winSdkIncludeRoot, sdkVer, 'winrt'),
    msvcLib: path.join(vcRoot, vcVer, 'lib', 'x64'),
    ucrtLib: path.join(winSdkLibRoot, sdkVer, 'ucrt', 'x64'),
    umLib: path.join(winSdkLibRoot, sdkVer, 'um', 'x64'),
  };
}

// Writes through a .tmp + rename so an interrupted build never leaves a truncated generated file.
function writeIfChanged(file, content) {
  const next = Buffer.isBuffer(content) ? content : Buffer.from(content, 'utf8');
  const existing = fs.existsSync(file) ? fs.readFileSync(file) : null;
  if (existing && existing.equals(next)) return false;
  fs.mkdirSync(path.dirname(file), { recursive: true });
  fs.writeFileSync(`${file}.tmp`, next);
  fs.renameSync(`${file}.tmp`, file);
  return true;
}

function isInside(parent, child) {
  const rel = path.relative(parent, child);
  return rel !== '' && !rel.startsWith('..') && !path.isAbsolute(rel);
}

//--- stub build --------------------------------------------------------------
// Builds <outPath> from <sourceFile>. Parameters default to the repo layout; the optional
// toolchainDir/objDir overrides exist so tests can build a fixture outside the repo without
// touching <repoRoot>/build.
export async function buildSetupStub({
  repoRoot = defaultRepoRoot,
  sourceFile,
  outPath,
  force = false,
  toolchainDir,
  objDir,
} = {}) {
  const root = path.resolve(repoRoot);
  const src = path.resolve(sourceFile || path.join(root, 'tools', 'setup', 'setup.cpp'));
  const out = path.resolve(outPath || path.join(root, 'build', 'setup-stub.exe'));
  if (!fs.existsSync(src)) {
    throw new SetupBuildError(
      `缺少安装器源码：${src}\n` +
        '        原生安装器 stub 由 tools/setup/setup.cpp 提供；请先补齐该文件再运行 node scripts/build-setup.mjs。',
    );
  }
  const tc = resolveToolchain(toolchainDir || path.join(root, '.toolchain'));

  const parsed = loadVersion(root);
  const generatedDir = path.join(root, 'build', 'generated');
  writeIfChanged(path.join(generatedDir, 'netmusic_version.h'), generatedVersionHeader(parsed, VENDOR));
  const versionObjPath = path.join(generatedDir, 'netmusic-setup-version.obj');
  writeIfChanged(versionObjPath, buildVersionObject(parsed, VENDOR, setupVersionOptions));

  const buildRoot = path.join(root, 'build');
  const toolsRoot = path.join(root, 'tools');
  const objDirectory = objDir
    ? path.resolve(objDir)
    : isInside(buildRoot, out) && isInside(toolsRoot, src)
      ? path.join(buildRoot, 'obj', 'setup')
      : path.join(path.dirname(out), 'obj-setup');

  const objPath = path.join(objDirectory, `${path.basename(src).replace(/[^A-Za-z0-9._-]/g, '_')}.obj`);
  const tmpObjPath = `${objPath}.tmp`;
  const depsPath = `${objPath}.deps.json`;
  fs.mkdirSync(objDirectory, { recursive: true });

  const sysIncludeFlags = [
    '/imsvc', tc.msvcInc,
    '/imsvc', tc.ucrtInc,
    '/imsvc', tc.umInc,
    '/imsvc', tc.sharedInc,
    ...(fs.existsSync(tc.winrtInc) ? ['/imsvc', tc.winrtInc] : []),
  ];
  const projectIncludeFlags = [
    `/I${generatedDir}`,
    `/I${path.join(root, 'src', 'plugin')}`,
    `/I${path.join(tc.root, 'onnxruntime', 'include')}`,
  ];
  const argsHash = crypto
    .createHash('sha256')
    .update(JSON.stringify({ compileFlags, sysIncludeFlags, projectIncludeFlags, src }))
    .digest('hex');

  const mtimeOf = (file) => {
    try {
      return fs.statSync(file).mtimeMs;
    } catch {
      return null;
    }
  };
  const dependencyState = () => {
    const hasObject = fs.existsSync(objPath);
    if (!hasObject) return 'missing';
    let meta = null;
    try {
      meta = JSON.parse(fs.readFileSync(depsPath, 'utf8'));
    } catch {
      meta = null;
    }
    const headers = meta && Array.isArray(meta.headers) ? meta.headers : [];
    return staleReason({
      hasObject,
      meta,
      expectedArgsHash: argsHash,
      objectMtimeMs: fs.statSync(objPath).mtimeMs,
      dependencies: [
        { kind: 'source', path: src, mtimeMs: mtimeOf(src) },
        ...headers.map((h) => ({ kind: 'header', path: h, mtimeMs: mtimeOf(h) })),
      ],
    });
  };

  let compiled = false;
  if (force || dependencyState() !== null) {
    const compileArgs = [
      ...compileFlags, ...sysIncludeFlags, ...projectIncludeFlags,
      '/showIncludes', `/Fo${tmpObjPath}`, src,
    ];
    let outText = '';
    try {
      outText = await runTool(tc.clangCl, compileArgs, root);
    } catch (err) {
      rmQuiet(tmpObjPath);
      const detail = stripShowIncludes(err.output || '');
      throw new SetupBuildError(
        `编译安装器 stub 失败（${path.basename(src)}: ${err.message}）${detail ? `\n${detail}` : ''}`,
      );
    }
    fs.renameSync(tmpObjPath, objPath);
    const depsTmp = `${depsPath}.tmp`;
    fs.writeFileSync(depsTmp, JSON.stringify({ argsHash, headers: parseShowIncludes(outText) }));
    fs.renameSync(depsTmp, depsPath);
    compiled = true;
  }

  fs.mkdirSync(path.dirname(out), { recursive: true });
  const linkArgs = [
    '/nologo', '/MACHINE:X64', '/SUBSYSTEM:WINDOWS', '/BREPRO', '/OPT:REF', '/OPT:ICF',
    `/OUT:${out}`,
    `/LIBPATH:${tc.msvcLib}`, `/LIBPATH:${tc.ucrtLib}`, `/LIBPATH:${tc.umLib}`,
    objPath, versionObjPath, ...systemLibs,
  ];
  try {
    await runTool(tc.lldLink, linkArgs, root);
  } catch (err) {
    rmQuiet(tmpObjPath);
    if (isFileLockedError(err)) {
      throw new SetupBuildError(
        `无法更新 ${out}：文件正被其它进程占用（安装器 stub 可能正在运行）。\n` +
          '        处理方式：关闭正在运行的 setup-stub.exe / setup.exe 后重试。',
      );
    }
    const detail = stripShowIncludes(err.output || '');
    throw new SetupBuildError(`链接安装器 stub 失败（${err.message}）${detail ? `\n${detail}` : ''}`);
  }
  console.log(`[build-setup] ok ${relOrFull(root, out)}`);
  return { stubPath: out, compiled };
}

//--- self-test ---------------------------------------------------------------
async function runSelfTest() {
  let checks = 0;
  const ok = (cond, name) => {
    checks += 1;
    if (!cond) throw new Error(`self-test assertion failed: ${name}`);
  };
  const parsed = parseVersion('1.2.3');

  // 1. VERSIONINFO defaults stay byte-identical to the plugin resource.
  const defaultObj = buildVersionObject(parsed, 'G1oow');
  ok(fixedFileInfo(parsed).readUInt32LE(36) === 2, 'fixedFileInfo defaults to VFT_DLL (2)');
  ok(fixedFileInfo(parsed, 1).readUInt32LE(36) === 1, 'fixedFileInfo writes the fileType override at offset 36');
  ok(defaultObj.includes(Buffer.from('Netmusic.vst3\0', 'utf16le')), 'default resource keeps OriginalFilename Netmusic.vst3');
  ok(defaultObj.includes(Buffer.from('Netmusic VST3 plugin\0', 'utf16le')), 'default resource keeps FileDescription');
  ok(defaultObj.includes(Buffer.from('Netmusic\0', 'utf16le')), 'default resource keeps InternalName/ProductName Netmusic');
  ok(defaultObj.includes(fixedFileInfo(parsed, 2)) && !defaultObj.includes(fixedFileInfo(parsed, 1)),
    'default resource embeds VFT_DLL fixed file info');

  // 2. Setup options produce a VFT_APP resource with the installer identity.
  const setupObj = buildVersionObject(parsed, 'G1oow', setupVersionOptions);
  ok(setupObj.equals(buildVersionObject(parsed, 'G1oow', setupVersionOptions)), 'setup VERSIONINFO object is deterministic');
  ok(setupObj.includes(Buffer.from('setup.exe\0', 'utf16le')), 'setup resource embeds OriginalFilename setup.exe');
  ok(setupObj.includes(Buffer.from('Netmusic VST3 安装程序\0', 'utf16le')), 'setup resource embeds the Chinese FileDescription');
  ok(setupObj.includes(Buffer.from('NetmusicSetup\0', 'utf16le')), 'setup resource embeds InternalName NetmusicSetup');
  ok(setupObj.includes(fixedFileInfo(parsed, 1)) && !setupObj.includes(fixedFileInfo(parsed, 2)),
    'setup resource embeds VFT_APP (1) fixed file info');
  ok(setupObj.readUInt16LE(0) === 0x8664 && setupObj.subarray(20, 28).toString('ascii') === '.rsrc$01',
    'setup VERSIONINFO object is an AMD64 COFF with .rsrc$01/.rsrc$02');

  // 3. Real compile/link round-trip of a fixture stub inside a temp "repo".
  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'netmusic-build-setup-'));
  const repoSetupObjDir = path.join(defaultRepoRoot, 'build', 'obj', 'setup');
  const snapshotDir = (dir) => (fs.existsSync(dir)
    ? fs.readdirSync(dir).sort().map((n) => {
      const st = fs.statSync(path.join(dir, n));
      return `${n}:${st.size}:${st.mtimeMs}`;
    })
    : null);
  const repoStubPath = path.join(defaultRepoRoot, 'build', 'setup-stub.exe');
  const stubStat = () => (fs.existsSync(repoStubPath)
    ? `${fs.statSync(repoStubPath).size}:${fs.statSync(repoStubPath).mtimeMs}`
    : null);
  const beforeObj = snapshotDir(repoSetupObjDir);
  const beforeStub = stubStat();
  try {
    const tmpRepo = path.join(tmp, 'repo');
    const fixtureSrc = path.join(tmpRepo, 'tools', 'setup', 'setup.cpp');
    fs.mkdirSync(path.dirname(fixtureSrc), { recursive: true });
    fs.writeFileSync(path.join(tmpRepo, 'VERSION'), '0.9.8\n');
    fs.writeFileSync(
      fixtureSrc,
      [
        '#include "netmusic_version.h"',
        '#include <windows.h>',
        '',
        'int WINAPI wWinMain (HINSTANCE, HINSTANCE, PWSTR, int)',
        '{',
        '    const wchar_t* version = NETMUSIC_VERSION_STRING;',
        '    return version && version[0] ? 0 : 0;',
        '}',
        '',
      ].join('\n'),
    );
    const toolchainDir = path.join(defaultRepoRoot, '.toolchain');
    const outExe = path.join(tmp, 'out', 'setup-stub.exe');
    const first = await buildSetupStub({ repoRoot: tmpRepo, sourceFile: fixtureSrc, outPath: outExe, toolchainDir });
    ok(first.compiled === true, 'first build compiles the stub object');
    ok(first.stubPath === outExe && fs.existsSync(outExe), 'first build produces the requested stub path');
    const headerText = fs.readFileSync(path.join(tmpRepo, 'build', 'generated', 'netmusic_version.h'), 'utf8');
    ok(headerText.includes('#define NETMUSIC_VERSION_STRING L"0.9.8"'), 'generated version header comes from the repo VERSION');
    ok(fs.existsSync(path.join(tmpRepo, 'build', 'generated', 'netmusic-setup-version.obj')),
      'setup VERSIONINFO object is written next to the version header');

    const exeBytes = fs.readFileSync(outExe);
    ok(exeBytes.length > 0 && exeBytes[0] === 0x4d && exeBytes[1] === 0x5a, 'stub is a non-empty PE (MZ header)');

    const second = await buildSetupStub({ repoRoot: tmpRepo, sourceFile: fixtureSrc, outPath: outExe, toolchainDir });
    ok(second.compiled === false, 'second build without --force reuses the object (incremental hit)');

    const future = new Date(Date.now() + 5000);
    fs.utimesSync(fixtureSrc, future, future);
    const third = await buildSetupStub({ repoRoot: tmpRepo, sourceFile: fixtureSrc, outPath: outExe, toolchainDir });
    ok(third.compiled === true, 'touching the source forces a recompile');

    const forced = await buildSetupStub({ repoRoot: tmpRepo, sourceFile: fixtureSrc, outPath: outExe, toolchainDir, force: true });
    ok(forced.compiled === true, 'force recompiles even when metadata is valid');

    const finalBytes = fs.readFileSync(outExe);
    const peOff = finalBytes.readUInt32LE(0x3c);
    ok(finalBytes.subarray(peOff, peOff + 4).toString('ascii') === 'PE\0\0', 'stub has a PE signature');
    const numSections = finalBytes.readUInt16LE(peOff + 6);
    const optionalHeaderSize = finalBytes.readUInt16LE(peOff + 20);
    const subsystem = finalBytes.readUInt16LE(peOff + 24 + 68);
    ok(subsystem === 2, 'OptionalHeader Subsystem is IMAGE_SUBSYSTEM_WINDOWS_GUI (2)');
    ok(finalBytes.readUInt16LE(peOff + 24) === 0x20b, 'stub is a PE32+ (64-bit) image');
    const sectionNames = [];
    for (let i = 0; i < numSections; i += 1) {
      const off = peOff + 24 + optionalHeaderSize + i * 40;
      sectionNames.push(finalBytes.subarray(off, off + 8).toString('ascii').replace(/\0.*$/, ''));
    }
    ok(sectionNames.includes('.rsrc'), 'stub image contains a .rsrc section (VERSIONINFO linked in)');
    ok(finalBytes.includes(Buffer.from('setup.exe\0', 'utf16le')) &&
       finalBytes.includes(Buffer.from('Netmusic VST3 安装程序\0', 'utf16le')),
      'stub image embeds the setup VERSIONINFO strings');
    ok(!sectionNames.some((n) => n === '.tmp') && !fs.existsSync(`${outExe}.tmp`), 'no temporary output is left behind');
    const objDirEntries = fs.readdirSync(path.join(tmp, 'out', 'obj-setup'));
    ok(!objDirEntries.some((n) => n.endsWith('.tmp')), 'no temporary object file is left behind');
    ok(JSON.stringify(snapshotDir(repoSetupObjDir)) === JSON.stringify(beforeObj) && stubStat() === beforeStub,
      'self-test leaves real repository build/obj/setup and setup-stub.exe untouched');
  } finally {
    fs.rmSync(tmp, { recursive: true, force: true });
  }
  console.log(`BUILD-SETUP SELF-TEST OK (${checks} assertions)`);
}

//--- entry -------------------------------------------------------------------
function parseCli(argv) {
  const opts = { force: false, selfTest: false };
  for (let i = 0; i < argv.length; i += 1) {
    const a = argv[i];
    if (a === '--force') opts.force = true;
    else if (a === '--self-test') opts.selfTest = true;
    else if (a === '--repo-root' || a === '--source' || a === '--out') {
      if (i + 1 >= argv.length) throw new SetupBuildError(`缺少 ${a} 的参数值`);
      const value = argv[(i += 1)];
      if (a === '--repo-root') opts.repoRoot = value;
      else if (a === '--source') opts.source = value;
      else opts.out = value;
    } else {
      throw new SetupBuildError(`未知参数：${a}\n        用法: node scripts/build-setup.mjs [--repo-root <dir>] [--force] [--source <cpp>] [--out <exe>] [--self-test]`);
    }
  }
  return opts;
}

const invokedPath = process.argv[1] ? path.resolve(process.argv[1]) : '';
const thisPath = path.resolve(fileURLToPath(import.meta.url));
const isMain = process.platform === 'win32'
  ? invokedPath.toLowerCase() === thisPath.toLowerCase()
  : invokedPath === thisPath;

if (isMain) {
  try {
    const opts = parseCli(process.argv.slice(2));
    if (opts.selfTest) {
      await runSelfTest();
    } else {
      await buildSetupStub({
        repoRoot: opts.repoRoot || defaultRepoRoot,
        sourceFile: opts.source,
        outPath: opts.out,
        force: opts.force,
      });
    }
  } catch (err) {
    if (err instanceof SetupBuildError) {
      console.error(`\n[build-setup] FAILED: ${err.message}`);
    } else {
      console.error(`\n[build-setup] FAILED: ${err && err.stack ? err.stack : err}`);
    }
    process.exit(1);
  }
}
