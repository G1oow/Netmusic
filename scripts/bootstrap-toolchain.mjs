#!/usr/bin/env node
// Reproduces the repo-local toolchain in /.toolchain (gitignored), idempotent and self-healing.
// Nothing is installed outside this repository: no admin rights, no system installers.
// All versions, commit pins and archive sha256 values below were verified against the exact URLs.
// Sources:
//   - LLVM 23.1.7 win64 (.tar.xz, sha256 matches GitHub attestation): GitHub release via gh-proxy.org
//   - xwin 0.10.0 (MSVC CRT + Windows SDK, winsysroot layout): GitHub release; packages via Microsoft CDN
//   - VST3 SDK 3.8.1 (public.sdk + base + pluginterfaces): steinbergmedia commit archives via gh-proxy.org
//   - ONNX Runtime 1.22.0: NuGet flatcontainer
//   - Models: Beat This! small (code and weights MIT) for tempo and drone-v2 (code and weights MIT) for key
//   - Font: MiSans Bold (official MiSans.zip, unmodified TTF) embedded into the plugin as a PE resource
//   - Inno Setup 6.7.4 + its official ChineseSimplified.isl (same is-6_7_4 tag): GitHub release / raw via gh-proxy.org
// Usage:
//   node scripts/bootstrap-toolchain.mjs [--self-test]
// Env overrides (useful for isolated tests / cross-volume cache runs):
//   NETMUSIC_TOOLCHAIN_DIR, NETMUSIC_TOOLCHAIN_CACHE_DIR
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const repo = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
export const DEFAULT_TC_DIR = path.join(repo, '.toolchain');
export const DEFAULT_CACHE_DIR = path.join(process.env.PI_SCRATCH_DIR || os.tmpdir(), 'netmusic-toolchain-cache');

export const GH_PROXY = 'https://gh-proxy.org/';
export const LLVM_VERSION = '23.1.7';
export const LLVM_URL = `${GH_PROXY}https://github.com/llvm/llvm-project/releases/download/llvmorg-23.1.7/clang%2Bllvm-23.1.7-x86_64-pc-windows-msvc.tar.xz`;
export const LLVM_SHA256 = '3e54d03209f260e806a303304766ce1c8451b931f846fbfb94938416c632eac0';

export const XWIN_VERSION = '0.10.0';
export const XWIN_URL = `https://github.com/Jake-Shadle/xwin/releases/download/${XWIN_VERSION}/xwin-${XWIN_VERSION}-x86_64-pc-windows-msvc.tar.gz`;
export const XWIN_SHA256 = '96e83665ef5c1406aabd0be603a8d08e67e604f36fda630b6807ee948a614e26';
export const XWIN_MARKER = '.netmusic-xwin-complete.json';
export const VST3_MARKER = '.netmusic-vst3-pins.json';

// Target subdirectories relative to <toolchain>/vst3sdk (no repeated vst3sdk prefix).
export const VST3_REPOS = {
  vst3_public_sdk: 'public.sdk',
  vst3_base: 'base',
  vst3_pluginterfaces: 'pluginterfaces',
};
export const VST3_PINS = {
  vst3_public_sdk: { commit: '586dc5e6c8012c3e4b01c79389375cbe96bdb1da', sha256: '71319491b771068b8e2c5374c22830a339677e9d54c4cd33af4a0aa210e4c838' },
  vst3_base: { commit: 'fcf9da0bd27a16f7f03773a3a39822f28f5c8477', sha256: '3753d45a79b5e324c2843d74a18c8f1117fe0b1118fa9312658aecf6360ec603' },
  vst3_pluginterfaces: { commit: '4f547e8e102b47de4a8b8aaf343c73b700786372', sha256: 'ee70777eebb8450fc04fae2a6dd452f723d12bfb8222af443b8c1f8a9259089a' },
};

export const ORT_VERSION = '1.22.0';
export const ORT_URL = `https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime/${ORT_VERSION}/microsoft.ml.onnxruntime.${ORT_VERSION}.nupkg`;
export const ORT_SHA256 = 'd571e63a2329baacb713f441e65ad75284de354db6e1ac435fe4bebbb417986a';

// Inno Setup (ISCC) is only used as the compiler for the installer generated from
// scripts/installer/netmusic.iss. It is never installed system-wide: the installer package is
// extracted into a throwaway staging directory with /CURRENTUSER /NOICONS (no admin rights, no
// Start Menu icons) and the HKCU uninstall entry it creates is removed again right after extraction.
export const INNO_VERSION = '6.7.4';
export const INNO_URL = `${GH_PROXY}https://github.com/jrsoftware/issrc/releases/download/is-6_7_4/innosetup-6.7.4.exe`;
export const INNO_SHA256 = 'a549929319f9120716677c685535ca4671e4b937b5fdc87e2585f32d8eb30e8c';
export const INNO_SIZE = 10604576;
export const INNO_MARKER = '.netmusic-inno-pins.json';
// Official Simplified Chinese language file, pinned to the same is-6_7_4 tag as the installer.
export const INNO_ISL_FILE = 'ChineseSimplified.isl';
export const INNO_ISL_URL = `${GH_PROXY}https://raw.githubusercontent.com/jrsoftware/issrc/is-6_7_4/Files/Languages/Unofficial/ChineseSimplified.isl`;
export const INNO_ISL_SHA256 = '7d544b9bb1d142cfa11f2e5d3cc8abe2e55f8e066c5124e3772675aa236e1278';
export const INNO_ISL_SIZE = 20905;
export const INNO_UNINSTALL_KEY = 'HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Inno Setup 6_is1';

const BEAT_THIS_HF_REV = '0d66b58ee1b3b42ec5e82334949626295f3ed82b';
export const DRONE_HF_REV = '214d1c7fdefb2510f3828047fc1da51391e00089';
export const DRONE_REPO_PIN = '2c2481ca37fae2bbded615d2cf881e3774ce95e5';
// Both bundled models are MIT for code and weights (Beat This! for tempo, drone-v2 for key). The
// retired MusicalKeyCNN keynet.onnx and the non-commercial S-KEY model are cleaned up below.
export const MODELS = [
  {
    name: 'beat_this_small0.onnx',
    url: `https://huggingface.co/nilsbc/beat-this-onnx/resolve/${BEAT_THIS_HF_REV}/beat_this_small0.onnx`,
    sha256: '53fda6e96afae7f44d898fa5f020272eda967a92839306bf7a3d0898fb8a0d9a',
    licenseNote: '代码与权重均为 MIT',
  },
  {
    name: 'drone-v2.onnx',
    url: `https://huggingface.co/lvndry/drone/resolve/${DRONE_HF_REV}/drone-v2.onnx`,
    sha256: 'd0f0f1dff52150b8c3fe1b7d70958a6fe17cdb862ba921421fecefeb4d302d0f',
    licenseNote: '代码与权重均为 MIT（drone-v2 调性模型）',
  },
];
// Model files from retired manifests that must not linger in .toolchain/models.
export const LEGACY_MODEL_FILES = ['skey.onnx', 'keynet.onnx'];
export const MODEL_LICENSE_FILES = [
  {
    name: 'beat-this-LICENSE.txt',
    url: `https://huggingface.co/nilsbc/beat-this-onnx/resolve/${BEAT_THIS_HF_REV}/LICENSE`,
    sha256: '909ab6549794a18e9bb243aacfadda4a5f308436fc2846f350755c53c4f06ae1',
  },
  {
    name: 'drone-v2-LICENSE.txt',
    url: `https://raw.githubusercontent.com/lvndry/drone/${DRONE_REPO_PIN}/LICENSE`,
    sha256: '4dcf65c92e83941a7324122fbc1f50e32cdff175781c2fc3d87a307742962aa4',
  },
  {
    name: 'MiSans-LICENSE.pdf',
    url: 'https://hyperos.mi.com/font-download/MiSans%E5%AD%97%E4%BD%93%E7%9F%A5%E8%AF%86%E4%BA%A7%E6%9D%83%E8%AE%B8%E5%8F%AF%E5%8D%8F%E8%AE%AE.pdf',
    sha256: '4a93a27cd2bd81b3b5ecfd0a853144a876fa26938a93a68443c67d74172fcb86',
  },
];
// License snapshots of the retired MusicalKeyCNN keynet model, removed from .toolchain/licenses.
export const LEGACY_LICENSE_FILES = [
  'musical-key-cnn-LICENSE.txt',
  'musical-key-cnn-rs-LICENSE.txt',
  'musical-key-cnn-rs-LICENSE-ROSA.txt',
  'musical-key-cnn-rs-SOURCE.md',
];
// MiSans Bold (official MiSans.zip, unmodified TTF) is linked into Netmusic.vst3 as an RT_RCDATA
// resource; only the single member is extracted from the archive.
export const MISANS_ZIP_URL = 'https://hyperos.mi.com/font-download/MiSans.zip';
export const MISANS_ZIP_SHA256 = 'b6aa1fc827035922612df8edf36e5609bca1c5441e25cd57572204569b7b81d9';
export const MISANS_FONT_MEMBER = 'MiSans/ttf/MiSans-Bold.ttf';
export const MISANS_FONT_NAME = 'MiSans-Bold.ttf';
export const MISANS_FONT_SHA256 = 'd0c1d327952ed935e86fb78a97a6c182b44f2c2b08777326786b1f8b26d1fe1e';

const LLVM_KEY_FILES = ['bin/clang-cl.exe', 'bin/lld-link.exe'];
const ORT_KEY_FILES = ['bin/onnxruntime.dll', 'include/onnxruntime_c_api.h', 'LICENSE'];
const VST3_KEY_FILES = {
  vst3_public_sdk: ['source/vst/vstsinglecomponenteffect.cpp', 'source/vst/vstsinglecomponenteffect.h', 'source/main/pluginfactory.cpp', 'source/main/dllmain.cpp'],
  vst3_base: ['source/fobject.cpp', 'source/fobject.h', 'thread/source/fcondition.cpp', 'thread/include/fcondition.h'],
  vst3_pluginterfaces: ['base/funknown.h', 'base/funknown.cpp', 'vst/ivstcomponent.h'],
};
// ISCC.exe and the files it needs at compile time; Languages/ChineseSimplified.isl is added below
// after the silent extraction (the installer only ships the official languages).
const INNO_KEY_FILES = ['ISCC.exe', 'Setup.e32', 'SetupLdr.e32', 'SetupLdr.e64', 'ISCmplr.dll', 'ISPP.dll', 'Default.isl'];
const INNO_LANGUAGE_REL = `Languages/${INNO_ISL_FILE}`;
const INNO_REQUIRED_FILES = [...INNO_KEY_FILES, INNO_LANGUAGE_REL];
// Uninstaller files the silent /CURRENTUSER extraction drops next to ISCC.exe; they must not survive.
const INNO_UNINSTALL_FILES = ['unins000.exe', 'unins000.dat', 'unins000.msg'];
const STAGING_PREFIX = '_bootstrap_tmp_';
export const COMPONENT_NAMES = new Set(['llvm', 'xwin', 'vst3', 'onnxruntime', 'models', 'fonts', 'inno']);

function normalizeProxy(value) {
  const v = String(value || '').trim();
  if (!v) return '';
  return v.includes('://') ? v : `http://${v}`;
}

// Windows curl.exe ignores WinINET proxy settings, so pass the resolved proxy explicitly.
export function systemProxy({ env = process.env, platform = process.platform, queryReg } = {}) {
  const envProxy = env.HTTPS_PROXY || env.https_proxy || env.HTTP_PROXY || env.http_proxy || env.ALL_PROXY || env.all_proxy;
  if (envProxy && String(envProxy).trim()) return normalizeProxy(envProxy);
  if (platform !== 'win32') return '';
  try {
    const out = queryReg
      ? queryReg()
      : spawnSync('reg.exe', ['query', 'HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings'], { encoding: 'utf8', timeout: 5000 }).stdout || '';
    const enable = /ProxyEnable\s+REG_DWORD\s+0x([0-9a-fA-F]+)/.exec(out);
    const server = /ProxyServer\s+REG_SZ\s+([^\r\n]+)/.exec(out);
    if (!enable || parseInt(enable[1], 16) === 0 || !server) return '';
    const raw = server[1].trim();
    const perProto = /(?:^|;)\s*https=([^;]+)/i.exec(raw) || /(?:^|;)\s*http=([^;]+)/i.exec(raw);
    return normalizeProxy(perProto ? perProto[1] : raw);
  } catch {
    return '';
  }
}

export function isNonEmptyFile(file) {
  try {
    const st = fs.statSync(file);
    return st.isFile() && st.size > 0;
  } catch {
    return false;
  }
}

export function sha256File(file) {
  const hash = crypto.createHash('sha256');
  const fd = fs.openSync(file, 'r');
  try {
    const buf = Buffer.allocUnsafe(4 * 1024 * 1024);
    let read;
    while ((read = fs.readSync(fd, buf, 0, buf.length, null)) > 0) hash.update(buf.subarray(0, read));
  } finally {
    fs.closeSync(fd);
  }
  return hash.digest('hex');
}

function hasAllFiles(root, relPaths) {
  return relPaths.every((rel) => isNonEmptyFile(path.join(root, ...rel.split('/'))));
}

function listSubdirs(dir) {
  try {
    return fs.readdirSync(dir, { withFileTypes: true }).filter((e) => e.isDirectory()).map((e) => e.name);
  } catch {
    return [];
  }
}

export function curlDownloadArgs(url, partPath, proxy = '') {
  const args = [
    '--fail', '--location', '--silent', '--show-error',
    '--retry', '3', '--retry-delay', '2', '--connect-timeout', '20', '--max-time', '3600',
    '--output', partPath,
  ];
  if (proxy) args.push('--proxy', proxy);
  args.push(url);
  return args;
}

function formatCommand(exe, args) {
  const shown = [];
  for (let i = 0; i < args.length; i++) {
    shown.push(args[i]);
    if (args[i] === '--proxy' && i + 1 < args.length) {
      shown.push('<proxy>');
      i++;
    }
  }
  return `${exe} ${shown.join(' ')}`;
}

export function run(exe, args, { cwd = repo, timeoutMs = 60 * 60 * 1000 } = {}) {
  // Always pass an argument array to spawnSync (no shell string concatenation).
  const r = spawnSync(exe, args, { cwd, stdio: 'inherit', timeout: timeoutMs });
  if (r.error) throw new Error(`${formatCommand(exe, args)} -> ${r.error.message}`);
  if (r.status !== 0) throw new Error(`${formatCommand(exe, args)} -> exit ${r.status}${r.signal ? ` signal ${r.signal}` : ''}`);
}

function defaultCurlRunner(args) {
  run('curl.exe', args);
}

// Verified download into cache: bad/empty cache is removed BEFORE re-downloading, and curl writes .part
// first with strict failure flags. Only a non-empty sha256-verified .part is renamed to the cache file.
export function ensureCachedFile({
  url, filePath, sha256, proxy = '', curlRunner = defaultCurlRunner,
  log = (msg) => console.log(msg), maxAttempts = 2,
}) {
  const expected = String(sha256 || '').toLowerCase();
  if (!/^[0-9a-f]{64}$/.test(expected)) throw new Error(`invalid expected sha256 for ${url}`);
  fs.mkdirSync(path.dirname(filePath), { recursive: true });

  if (fs.existsSync(filePath)) {
    const good = isNonEmptyFile(filePath) && sha256File(filePath) === expected;
    if (good) {
      log(`  [cached] ${path.basename(filePath)}`);
      return { filePath, fromCache: true, downloaded: false, attempts: 0 };
    }
    log(`  [cache-invalid] removing bad cached file ${path.basename(filePath)}`);
    fs.rmSync(filePath, { recursive: true, force: true });
    if (fs.existsSync(filePath)) throw new Error(`failed to remove invalid cached file ${filePath}`);
  }

  let lastReason = '';
  for (let attempt = 1; attempt <= maxAttempts; attempt++) {
    const part = `${filePath}.part`;
    fs.rmSync(part, { recursive: true, force: true });
    log(`  [download] ${url}${maxAttempts > 1 && attempt > 1 ? ` (attempt ${attempt}/${maxAttempts})` : ''}`);
    try {
      curlRunner(curlDownloadArgs(url, part, proxy));
    } catch (err) {
      lastReason = err.message;
      fs.rmSync(part, { force: true });
      continue;
    }
    if (!isNonEmptyFile(part)) {
      lastReason = 'downloaded .part is missing or empty';
      fs.rmSync(part, { force: true });
      continue;
    }
    const actual = sha256File(part);
    if (actual !== expected) {
      lastReason = `sha256 mismatch for downloaded part: expected ${expected}, got ${actual}`;
      log(`  [hash-mismatch] ${lastReason}`);
      fs.rmSync(part, { force: true });
      continue;
    }
    fs.rmSync(filePath, { force: true });
    fs.renameSync(part, filePath);
    log(`  [verified] ${path.basename(filePath)}`);
    return { filePath, fromCache: false, downloaded: true, attempts: attempt };
  }
  fs.rmSync(`${filePath}.part`, { force: true });
  throw new Error(`failed to fetch valid file for ${url} after ${maxAttempts} attempt(s): ${lastReason}`);
}

function volumeRootOf(p) {
  return path.parse(path.resolve(p)).root.toLowerCase();
}

export function assertSameVolume(a, b) {
  if (volumeRootOf(a) !== volumeRootOf(b)) {
    throw new Error(`refusing cross-volume rename between ${volumeRootOf(a)} and ${volumeRootOf(b)}`);
  }
}

function rmTree(target) {
  fs.rmSync(target, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 });
}

export function cleanStaleTempDirs(tc) {
  fs.mkdirSync(tc, { recursive: true });
  for (const entry of fs.readdirSync(tc, { withFileTypes: true })) {
    const full = path.join(tc, entry.name);
    if (entry.name.startsWith(STAGING_PREFIX)) rmTree(full);
    else if (/\.bak-\d+-\d+$/.test(entry.name)) rmTree(full);
  }
}

// Atomically swap a staged directory (already on the same volume as destDir) into place.
export function placeDirectoryAtomic(stagedDir, destDir) {
  assertSameVolume(stagedDir, destDir);
  const parent = path.dirname(destDir);
  fs.mkdirSync(parent, { recursive: true });
  const backup = path.join(parent, `${path.basename(destDir)}.bak-${process.pid}-${Date.now()}`);
  const hadDest = fs.existsSync(destDir);
  if (hadDest) fs.renameSync(destDir, backup);
  try {
    fs.renameSync(stagedDir, destDir);
  } catch (err) {
    if (hadDest && fs.existsSync(backup) && !fs.existsSync(destDir)) fs.renameSync(backup, destDir);
    throw err;
  }
  if (hadDest && fs.existsSync(backup)) rmTree(backup);
}

function copyFileAtomic(src, dest) {
  fs.mkdirSync(path.dirname(dest), { recursive: true });
  const tmp = `${dest}.tmp-${process.pid}-${Date.now()}`;
  assertSameVolume(tmp, dest);
  try {
    fs.copyFileSync(src, tmp);
    try {
      fs.renameSync(tmp, dest);
    } catch {
      fs.rmSync(dest, { force: true });
      fs.renameSync(tmp, dest);
    }
  } finally {
    if (fs.existsSync(tmp)) fs.rmSync(tmp, { force: true });
  }
}

function extract(archive, dest) {
  fs.mkdirSync(dest, { recursive: true });
  run('tar.exe', ['-xf', archive, '-C', dest]);
}

function findSingleTopDir(extractDir) {
  const dirs = fs.readdirSync(extractDir, { withFileTypes: true }).filter((e) => e.isDirectory()).map((e) => path.join(extractDir, e.name));
  if (dirs.length !== 1) throw new Error(`expected exactly one top-level directory in ${extractDir}, found ${dirs.length}`);
  return dirs[0];
}

export function isLlvmComplete(root) {
  return hasAllFiles(root, LLVM_KEY_FILES);
}

export function isOrtComplete(root) {
  return hasAllFiles(root, ORT_KEY_FILES);
}

function vst3ExpectedPins() {
  return Object.fromEntries(Object.entries(VST3_PINS).map(([name, p]) => [name, { commit: p.commit, sha256: p.sha256 }]));
}

function writeVst3Marker(sdkRoot) {
  fs.writeFileSync(path.join(sdkRoot, VST3_MARKER), JSON.stringify({
    markerVersion: 1, repos: vst3ExpectedPins(),
  }, null, 2) + '\n', 'utf8');
}

export function isVst3Complete(sdkRoot) {
  const filesOk = Object.entries(VST3_REPOS).every(([repoName, subdir]) =>
    hasAllFiles(path.join(sdkRoot, subdir), VST3_KEY_FILES[repoName]));
  if (!filesOk) return false;
  const markerPath = path.join(sdkRoot, VST3_MARKER);
  if (!isNonEmptyFile(markerPath)) return false;
  try {
    if (fs.statSync(markerPath).size > 16384) return false;
    const m = JSON.parse(fs.readFileSync(markerPath, 'utf8'));
    const expected = vst3ExpectedPins();
    return !!m && m.markerVersion === 1 && Object.entries(expected).every(([name, p]) =>
      m.repos && m.repos[name] && m.repos[name].commit === p.commit && m.repos[name].sha256 === p.sha256);
  } catch {
    return false;
  }
}

export function vst3TargetPaths(tcRoot) {
  const sdkRoot = path.join(tcRoot, 'vst3sdk');
  return Object.fromEntries(Object.entries(VST3_REPOS).map(([name, sub]) => [name, path.join(sdkRoot, sub)]));
}

export function xwinKeyFilesExist(root) {
  const msvcRoot = path.join(root, 'VC', 'Tools', 'MSVC');
  const msvcOk = listSubdirs(msvcRoot).some((v) => hasAllFiles(path.join(msvcRoot, v), [
    'include/iostream', 'lib/x64/msvcrt.lib', 'lib/x64/vcruntime.lib',
  ]));
  if (!msvcOk) return false;
  const kitsRoot = path.join(root, 'Windows Kits', '10');
  const includeRoot = path.join(kitsRoot, 'Include');
  const libRoot = path.join(kitsRoot, 'Lib');
  return listSubdirs(includeRoot).some((v) => listSubdirs(libRoot).includes(v) && hasAllFiles(path.join(includeRoot, v), [
    'um/windows.h', 'ucrt/corecrt.h',
  ]) && hasAllFiles(path.join(libRoot, v), [
    'um/x64/kernel32.lib', 'ucrt/x64/ucrt.lib',
  ]));
}

function writeXwinMarker(root) {
  fs.writeFileSync(path.join(root, XWIN_MARKER), JSON.stringify({
    markerVersion: 1, xwinVersion: XWIN_VERSION, layout: 'winsysroot', archiveSha256: XWIN_SHA256,
  }, null, 2) + '\n', 'utf8');
}

export function isXwinComplete(root) {
  if (!xwinKeyFilesExist(root)) return false;
  const markerPath = path.join(root, XWIN_MARKER);
  if (!isNonEmptyFile(markerPath)) return false;
  try {
    if (fs.statSync(markerPath).size > 16384) return false;
    const m = JSON.parse(fs.readFileSync(markerPath, 'utf8'));
    return m && m.markerVersion === 1 && m.xwinVersion === XWIN_VERSION && m.layout === 'winsysroot' && m.archiveSha256 === XWIN_SHA256;
  } catch {
    return false;
  }
}

export function isInnoComplete(root) {
  if (!hasAllFiles(root, INNO_REQUIRED_FILES)) return false;
  const markerPath = path.join(root, INNO_MARKER);
  if (!isNonEmptyFile(markerPath)) return false;
  try {
    if (fs.statSync(markerPath).size > 16384) return false;
    const m = JSON.parse(fs.readFileSync(markerPath, 'utf8'));
    return !!m && m.markerVersion === 1 && m.version === INNO_VERSION &&
      m.sha256 === INNO_SHA256 && m.chineseIslSha256 === INNO_ISL_SHA256;
  } catch {
    return false;
  }
}

// Uninstaller files the silent extraction drops next to ISCC.exe. They are removed before placement
// so .toolchain never carries a runnable uninstaller for a throwaway staging directory.
export function innoUninstallResidue(root) {
  return INNO_UNINSTALL_FILES.filter((name) => fs.existsSync(path.join(root, name)));
}

function writeInnoMarker(root) {
  fs.writeFileSync(path.join(root, INNO_MARKER), JSON.stringify({
    markerVersion: 1, version: INNO_VERSION, sha256: INNO_SHA256, chineseIslSha256: INNO_ISL_SHA256,
  }, null, 2) + '\n', 'utf8');
}

function defaultRegRunner(args) {
  return spawnSync('reg.exe', args, { encoding: 'utf8', timeout: 30 * 1000, windowsHide: true });
}

// `reg.exe query <key> /v InstallLocation` prints "    InstallLocation    REG_SZ    <dir>\".
export function parseRegInstallLocation(stdout) {
  const m = /InstallLocation\s+REG_(?:EXPAND_)?SZ\s+([^\r\n]+)/i.exec(String(stdout || ''));
  return m ? m[1].trim() : '';
}

export function normalizeInnoDir(dir) {
  const raw = String(dir || '').trim().replace(/^"+|"+$/g, '');
  if (!raw) return '';
  return path.resolve(raw).replace(/[\\/]+$/, '').toLowerCase();
}

// The silent extraction only creates HKCU\...\Uninstall\Inno Setup 6_is1 pointing at the /DIR it was
// given. A pre-existing entry of a real Inno Setup install must never be touched.
export function innoInstallLocationMatches(installLocation, stagedDir) {
  const a = normalizeInnoDir(installLocation);
  const b = normalizeInnoDir(stagedDir);
  return !!a && !!b && a === b;
}

function regRunDetail(res) {
  if (res && res.error) return res.error.message || String(res.error);
  return `exit ${res ? res.status : 'null'}`;
}

export function innoUninstallKeyExists({ reg = defaultRegRunner, key = INNO_UNINSTALL_KEY } = {}) {
  const q = reg(['query', key]);
  if (q.error || q.status === null || q.status === undefined) {
    throw new Error(`reg.exe query ${key} failed to run (${regRunDetail(q)})`);
  }
  if (q.status === 0) return true;
  // exit 1 is reg.exe's "key not found"; anything else is a real failure, not a missing key.
  if (q.status === 1) return false;
  throw new Error(`reg.exe query ${key} failed (exit ${q.status})`);
}

export function backupInnoUninstallKey(backupFile, { reg = defaultRegRunner, key = INNO_UNINSTALL_KEY } = {}) {
  const r = reg(['export', key, backupFile, '/y']);
  if (r.error || r.status !== 0 || !isNonEmptyFile(backupFile)) {
    throw new Error(`reg.exe export ${key} failed (${regRunDetail(r)})`);
  }
  return backupFile;
}

export function restoreInnoUninstallKey(backupFile, { reg = defaultRegRunner } = {}) {
  const r = reg(['import', backupFile]);
  if (r.error || r.status !== 0) {
    throw new Error(`reg.exe import ${backupFile} failed (${regRunDetail(r)})`);
  }
}

// Delete the uninstall key only when its InstallLocation resolves to our staging directory.
export function cleanupInnoUninstallKey(stagedDir, { reg = defaultRegRunner, key = INNO_UNINSTALL_KEY, log = () => {} } = {}) {
  const q = reg(['query', key, '/v', 'InstallLocation']);
  if (q.error || q.status === null || q.status === undefined) {
    throw new Error(`reg.exe query ${key} failed to run (${regRunDetail(q)})`);
  }
  if (q.status === 1) return { present: false, deleted: false, installLocation: '' };
  if (q.status !== 0) throw new Error(`reg.exe query ${key} failed (exit ${q.status})`);
  const installLocation = parseRegInstallLocation(q.stdout);
  if (!innoInstallLocationMatches(installLocation, stagedDir)) {
    log(`  [inno] keeping uninstall key whose InstallLocation is not ours (${installLocation || '<missing>'})`);
    return { present: true, deleted: false, installLocation };
  }
  const del = reg(['delete', key, '/f']);
  if (del.error || del.status !== 0) {
    throw new Error(`reg.exe delete ${key} failed (${regRunDetail(del)})`);
  }
  return { present: true, deleted: true, installLocation };
}

// Registry teardown after the portable Inno Setup extraction. Runs whether the installer body
// succeeded or threw: always try to delete the key our extraction created, then restore a
// pre-existing key backup. A failed restore keeps the backup OUTSIDE the throwaway staging tree
// (persistDir) so deleting staging can never destroy the only copy of a real user's uninstall key,
// and any cleanup/restore failure is thrown instead of being logged as a warning.
export function finalizeInnoUninstallRegistry({
  stagedInno, persistDir, regBackupFile, hadRegBackup = false, bodyError = null,
  regRunner = defaultRegRunner, log = () => {},
}) {
  const errors = [];
  let cleanup = { present: false, deleted: false, installLocation: '' };
  try {
    cleanup = cleanupInnoUninstallKey(stagedInno, { reg: regRunner, log });
    if (cleanup.deleted) log('  [inno] removed temporary Inno Setup uninstall registry key');
  } catch (err) {
    errors.push(`清理临时卸载注册键失败：${err.message}`);
  }
  let restored = false;
  let persistentBackup = '';
  if (hadRegBackup) {
    let restoreErr = null;
    try {
      restoreInnoUninstallKey(regBackupFile, { reg: regRunner });
      restored = true;
      log('  [inno] restored pre-existing Inno Setup uninstall registry key');
    } catch (err) {
      restoreErr = err;
    }
    if (restored) {
      fs.rmSync(regBackupFile, { force: true });
    } else {
      let savedBackup = '';
      try {
        fs.mkdirSync(persistDir, { recursive: true });
        const stamp = new Date().toISOString().replace(/[:.]/g, '-');
        let target = path.join(persistDir, `inno-uninstall-backup-${stamp}.reg`);
        for (let n = 2; fs.existsSync(target); n++) {
          target = path.join(persistDir, `inno-uninstall-backup-${stamp}-${n}.reg`);
        }
        fs.copyFileSync(regBackupFile, target);
        if (!isNonEmptyFile(target) || sha256File(target) !== sha256File(regBackupFile)) {
          throw new Error('persisted backup copy verification failed');
        }
        savedBackup = target;
      } catch (copyErr) {
        try {
          const fallback = path.join(os.tmpdir(), `inno-uninstall-backup-${process.pid}-${Date.now()}.reg`);
          fs.copyFileSync(regBackupFile, fallback);
          savedBackup = fallback;
          errors.push(`持久目录写入失败（${copyErr.message}），备份已改存到系统临时目录`);
        } catch (fallbackErr) {
          errors.push(
            `恢复原卸载注册键失败（${restoreErr.message}）；保存备份副本失败（${copyErr.message}）` +
              `且回退到系统临时目录也失败（${fallbackErr.message}）；原暂存备份 ${regBackupFile} 将随暂存目录清理被删除，无法自动保留`,
          );
          log('  [inno] ERROR 恢复原 Inno Setup 卸载注册键且备份无法保留');
        }
      }
      if (savedBackup) {
        persistentBackup = savedBackup;
        errors.push(
          `恢复原卸载注册键失败（${restoreErr.message}）；原卸载键备份已保存到 ${savedBackup}，` +
            `请手工恢复：reg.exe import "${savedBackup}"`,
        );
        log(`  [inno] ERROR 恢复原 Inno Setup 卸载注册键失败：${restoreErr.message}`);
        log(`  [inno] ERROR 原卸载键备份保存在 ${savedBackup}；请手工运行 reg.exe import "${savedBackup}"`);
      }
    }
  }
  if (errors.length > 0) {
    const parts = [...errors];
    if (bodyError) parts.push(`安装器原始错误：${bodyError.message || bodyError}`);
    throw new Error(`Inno Setup 注册表收尾失败（staging=${stagedInno}）：\n  - ${parts.join('\n  - ')}`);
  }
  if (bodyError) throw bodyError;
  return { cleanup, restored, persistentBackup };
}

export function vst3ArchiveUrl(repoName) {
  const pin = VST3_PINS[repoName];
  if (!pin) throw new Error(`unknown VST3 repo ${repoName}`);
  return `${GH_PROXY}https://github.com/steinbergmedia/${repoName}/archive/${pin.commit}.tar.gz`;
}

// Descriptors for every URL this bootstrap can download (used by --self-test to verify proxy parity).
export function allDownloadUrls() {
  return [
    { kind: 'llvm', url: LLVM_URL },
    { kind: 'xwin', url: XWIN_URL },
    ...Object.keys(VST3_REPOS).map((name) => ({ kind: `vst3:${name}`, url: vst3ArchiveUrl(name) })),
    { kind: 'onnxruntime', url: ORT_URL },
    ...MODELS.map((m) => ({ kind: `model:${m.name}`, url: m.url })),
    ...MODEL_LICENSE_FILES.map((l) => ({ kind: `license:${l.name}`, url: l.url })),
    { kind: 'font:misans', url: MISANS_ZIP_URL },
    { kind: 'inno', url: INNO_URL },
    { kind: 'inno:isl', url: INNO_ISL_URL },
  ];
}

export function bootstrap(options = {}) {
  const tc = path.resolve(options.tc || process.env.NETMUSIC_TOOLCHAIN_DIR || DEFAULT_TC_DIR);
  const cache = path.resolve(options.cache || process.env.NETMUSIC_TOOLCHAIN_CACHE_DIR || DEFAULT_CACHE_DIR);
  const proxy = options.proxy !== undefined ? options.proxy : systemProxy();
  const curlRunner = options.curlRunner || defaultCurlRunner;
  const log = options.log || ((msg) => console.log(msg));
  const components = options.components ? new Set(options.components) : new Set(COMPONENT_NAMES);
  for (const c of components) if (!COMPONENT_NAMES.has(c)) throw new Error(`unknown bootstrap component: ${c}`);

  // Ensure the destination root is a real directory before computing staging paths on its volume.
  fs.mkdirSync(tc, { recursive: true });
  fs.mkdirSync(cache, { recursive: true });
  cleanStaleTempDirs(tc);
  const stagingRoot = fs.mkdtempSync(path.join(tc, STAGING_PREFIX));
  assertSameVolume(stagingRoot, tc);
  log(`[toolchain] staging=${stagingRoot} cache=${cache} proxy=${proxy ? 'configured' : 'none'}`);

  try {
    if (components.has('llvm')) {
      const llvmDir = path.join(tc, 'llvm');
      if (isLlvmComplete(llvmDir)) {
        log('[toolchain] LLVM already complete');
      } else {
        log('[toolchain] LLVM (clang-cl + lld)');
        const archive = path.join(cache, `llvm-${LLVM_VERSION}.tar.xz`);
        ensureCachedFile({ url: LLVM_URL, filePath: archive, sha256: LLVM_SHA256, proxy, curlRunner, log });
        const extractDir = path.join(stagingRoot, 'llvm-extract');
        extract(archive, extractDir);
        const inner = findSingleTopDir(extractDir);
        if (!isLlvmComplete(inner)) throw new Error('extracted LLVM archive is missing key binaries');
        placeDirectoryAtomic(inner, llvmDir);
        if (!isLlvmComplete(llvmDir)) throw new Error('LLVM placement failed completeness check');
      }
    }

    if (components.has('xwin')) {
      const xwinOut = path.join(tc, 'xwin');
      if (isXwinComplete(xwinOut)) {
        log('[toolchain] xwin already complete');
      } else {
        log('[toolchain] xwin splat');
        const archive = path.join(cache, `xwin-${XWIN_VERSION}.tar.gz`);
        ensureCachedFile({ url: XWIN_URL, filePath: archive, sha256: XWIN_SHA256, proxy, curlRunner, log });
        const binExtract = path.join(stagingRoot, 'xwin-bin');
        extract(archive, binExtract);
        const inner = findSingleTopDir(binExtract);
        const xwinExe = path.join(inner, 'xwin.exe');
        if (!isNonEmptyFile(xwinExe)) throw new Error(`xwin.exe not found in archive at ${xwinExe}`);
        const stagedOut = path.join(stagingRoot, 'xwin-out');
        run(xwinExe, [
          // xwin moves unpacked files from its cache into --output, so its cache-dir must share the staging volume.
          '--accept-license', '--cache-dir', path.join(stagingRoot, 'xwin-cache'), '--arch', 'x86_64', 'splat',
          '--output', stagedOut, '--use-winsysroot-style', '--preserve-ms-arch-notation', '--disable-symlinks',
        ]);
        if (!xwinKeyFilesExist(stagedOut)) throw new Error('xwin splat output is missing required MSVC/SDK files');
        writeXwinMarker(stagedOut);
        if (!isXwinComplete(stagedOut)) throw new Error('staged xwin failed completion check');
        placeDirectoryAtomic(stagedOut, xwinOut);
        if (!isXwinComplete(xwinOut)) throw new Error('xwin placement failed completeness check');
      }
    }

    if (components.has('vst3')) {
      const sdkRoot = path.join(tc, 'vst3sdk');
      if (isVst3Complete(sdkRoot)) {
        log('[toolchain] VST3 SDK already complete');
      } else {
        log('[toolchain] VST3 SDK');
        const stagedSdk = path.join(stagingRoot, 'vst3sdk');
        fs.mkdirSync(stagedSdk, { recursive: true });
        for (const [repoName, subdir] of Object.entries(VST3_REPOS)) {
          const pin = VST3_PINS[repoName];
          const archive = path.join(cache, `${repoName}-${pin.commit.slice(0, 12)}.tar.gz`);
          ensureCachedFile({ url: vst3ArchiveUrl(repoName), filePath: archive, sha256: pin.sha256, proxy, curlRunner, log });
          const extractDir = path.join(stagingRoot, `vst3-extract-${repoName}`);
          extract(archive, extractDir);
          const inner = findSingleTopDir(extractDir);
          const dest = path.join(stagedSdk, subdir);
          fs.mkdirSync(path.dirname(dest), { recursive: true });
          assertSameVolume(inner, dest);
          fs.renameSync(inner, dest);
        }
        writeVst3Marker(stagedSdk);
        if (!isVst3Complete(stagedSdk)) throw new Error('staged VST3 SDK failed completeness check');
        placeDirectoryAtomic(stagedSdk, sdkRoot);
        if (!isVst3Complete(sdkRoot)) throw new Error('VST3 SDK placement failed completeness check');
      }
    }

    if (components.has('onnxruntime')) {
      const ortDir = path.join(tc, 'onnxruntime');
      if (isOrtComplete(ortDir)) {
        log('[toolchain] ONNX Runtime already complete');
      } else {
        log('[toolchain] ONNX Runtime');
        const nupkg = path.join(cache, `microsoft.ml.onnxruntime.${ORT_VERSION}.nupkg`);
        ensureCachedFile({ url: ORT_URL, filePath: nupkg, sha256: ORT_SHA256, proxy, curlRunner, log });
        const tmpExtract = path.join(stagingRoot, 'ort-extract');
        extract(nupkg, tmpExtract);
        const stagedOrt = path.join(stagingRoot, 'onnxruntime');
        fs.mkdirSync(path.join(stagedOrt, 'bin'), { recursive: true });
        fs.cpSync(path.join(tmpExtract, 'build', 'native', 'include'), path.join(stagedOrt, 'include'), { recursive: true });
        fs.copyFileSync(path.join(tmpExtract, 'runtimes', 'win-x64', 'native', 'onnxruntime.dll'), path.join(stagedOrt, 'bin', 'onnxruntime.dll'));
        for (const f of ['LICENSE', 'ThirdPartyNotices.txt']) {
          const src = path.join(tmpExtract, f);
          if (fs.existsSync(src)) fs.copyFileSync(src, path.join(stagedOrt, f));
        }
        if (!isOrtComplete(stagedOrt)) throw new Error('staged ONNX Runtime is missing key files');
        placeDirectoryAtomic(stagedOrt, ortDir);
        if (!isOrtComplete(ortDir)) throw new Error('ONNX Runtime placement failed completeness check');
      }
    }

    if (components.has('models')) {
      const modelsDir = path.join(tc, 'models');
      fs.mkdirSync(modelsDir, { recursive: true });
      for (const legacy of LEGACY_MODEL_FILES) {
        const stale = path.join(modelsDir, legacy);
        if (fs.existsSync(stale)) {
          fs.rmSync(stale, { force: true });
          log(`  [obsolete] removed ${legacy}`);
        }
      }
      for (const model of MODELS) {
        const dest = path.join(modelsDir, model.name);
        if (isNonEmptyFile(dest) && sha256File(dest) === model.sha256) {
          log(`  [cached] ${model.name}`);
          continue;
        }
        const cached = path.join(cache, 'models', model.name);
        ensureCachedFile({ url: model.url, filePath: cached, sha256: model.sha256, proxy, curlRunner, log });
        copyFileAtomic(cached, dest);
        if (!isNonEmptyFile(dest) || sha256File(dest) !== model.sha256) throw new Error(`installed model failed sha256: ${model.name}`);
        log(`  [model] ${model.name} (${model.licenseNote})`);
      }
      for (const license of MODEL_LICENSE_FILES) {
        const licDest = path.join(tc, 'licenses', license.name);
        if (isNonEmptyFile(licDest) && sha256File(licDest) === license.sha256) {
          log(`  [cached] licenses/${license.name}`);
          continue;
        }
        const licCache = path.join(cache, 'licenses', license.name);
        ensureCachedFile({ url: license.url, filePath: licCache, sha256: license.sha256, proxy, curlRunner, log });
        copyFileAtomic(licCache, licDest);
        if (sha256File(licDest) !== license.sha256) throw new Error(`${license.name} failed sha256 after install`);
      }
      for (const legacy of LEGACY_LICENSE_FILES) {
        const stale = path.join(tc, 'licenses', legacy);
        if (fs.existsSync(stale)) {
          fs.rmSync(stale, { force: true });
          log(`  [obsolete] removed licenses/${legacy}`);
        }
      }
    }

    if (components.has('fonts')) {
      const fontsDir = path.join(tc, 'fonts');
      const fontDest = path.join(fontsDir, MISANS_FONT_NAME);
      if (isNonEmptyFile(fontDest) && sha256File(fontDest) === MISANS_FONT_SHA256) {
        log(`  [cached] fonts/${MISANS_FONT_NAME}`);
      } else {
        const zipCache = path.join(cache, 'fonts', 'MiSans.zip');
        ensureCachedFile({ url: MISANS_ZIP_URL, filePath: zipCache, sha256: MISANS_ZIP_SHA256, proxy, curlRunner, log });
        const extractRoot = path.join(stagingRoot, 'misans-extract');
        fs.rmSync(extractRoot, { recursive: true, force: true });
        fs.mkdirSync(extractRoot, { recursive: true });
        run('tar.exe', ['-xf', zipCache, '-C', extractRoot, MISANS_FONT_MEMBER]);
        const memberPath = path.join(extractRoot, ...MISANS_FONT_MEMBER.split('/'));
        if (!isNonEmptyFile(memberPath) || sha256File(memberPath) !== MISANS_FONT_SHA256)
          throw new Error(`extracted ${MISANS_FONT_MEMBER} failed sha256`);
        fs.mkdirSync(fontsDir, { recursive: true });
        copyFileAtomic(memberPath, fontDest);
        if (sha256File(fontDest) !== MISANS_FONT_SHA256) throw new Error(`installed ${MISANS_FONT_NAME} failed sha256`);
        log(`  [font] ${MISANS_FONT_NAME} (MiSans Bold, 小米字体)`);
      }
    }

    if (components.has('inno')) {
      const innoDir = path.join(tc, 'inno');
      if (isInnoComplete(innoDir)) {
        log('[toolchain] Inno Setup already complete');
      } else {
        log('[toolchain] Inno Setup (ISCC for setup.exe)');
        const setupExe = path.join(cache, `innosetup-${INNO_VERSION}.exe`);
        ensureCachedFile({ url: INNO_URL, filePath: setupExe, sha256: INNO_SHA256, proxy, curlRunner, log });
        if (fs.statSync(setupExe).size !== INNO_SIZE) {
          throw new Error(`unexpected Inno Setup installer size: ${fs.statSync(setupExe).size} != ${INNO_SIZE}`);
        }
        const islCache = path.join(cache, 'inno', INNO_ISL_FILE);
        ensureCachedFile({ url: INNO_ISL_URL, filePath: islCache, sha256: INNO_ISL_SHA256, proxy, curlRunner, log });
        if (fs.statSync(islCache).size !== INNO_ISL_SIZE) {
          throw new Error(`unexpected ${INNO_ISL_FILE} size: ${fs.statSync(islCache).size} != ${INNO_ISL_SIZE}`);
        }
        const stagedInno = path.join(stagingRoot, 'inno-stage');
        fs.mkdirSync(stagedInno, { recursive: true });
        // An already existing uninstall entry belongs to a real Inno Setup installation: keep a .reg
        // backup and restore it after we removed the entry our own extraction just created.
        const regBackup = path.join(stagingRoot, 'inno-uninstall-previous.reg');
        let hadRegBackup = false;
        if (innoUninstallKeyExists()) {
          backupInnoUninstallKey(regBackup);
          hadRegBackup = true;
          log('  [inno] backed up existing Inno Setup uninstall registry key');
        }
        let bodyError = null;
        try {
          // Not a system install: /CURRENTUSER + /NOICONS + /DIR=<staging> keeps every byte inside the
          // repository volume. spawnSync waits for the GUI installer; a shell `&` call would not.
          run(setupExe, [
            '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/SP-', '/CURRENTUSER', '/NOICONS', `/DIR=${stagedInno}`,
          ]);
        } catch (err) {
          bodyError = err;
        }
        // Registry teardown runs after the installer body either way. persistDir (the toolchain root)
        // is outside stagingRoot so a failed restore survives the staging cleanup in the outer finally.
        finalizeInnoUninstallRegistry({
          stagedInno, persistDir: tc, regBackupFile: regBackup, hadRegBackup, bodyError, log,
        });
        if (!hasAllFiles(stagedInno, INNO_KEY_FILES)) {
          throw new Error(`Inno Setup staging directory is missing required files: ${stagedInno}`);
        }
        for (const residue of innoUninstallResidue(stagedInno)) {
          fs.rmSync(path.join(stagedInno, residue), { force: true });
        }
        if (fs.existsSync(path.join(stagedInno, 'unins000.exe'))) throw new Error('Inno Setup staging still contains unins000.exe');
        const islDest = path.join(stagedInno, ...INNO_LANGUAGE_REL.split('/'));
        copyFileAtomic(islCache, islDest);
        if (!isNonEmptyFile(islDest) || sha256File(islDest) !== INNO_ISL_SHA256) {
          throw new Error(`${INNO_ISL_FILE} failed sha256 after install`);
        }
        writeInnoMarker(stagedInno);
        if (!isInnoComplete(stagedInno)) throw new Error('staged Inno Setup failed completion check');
        placeDirectoryAtomic(stagedInno, innoDir);
        if (!isInnoComplete(innoDir)) throw new Error('Inno Setup placement failed completeness check');
        if (fs.existsSync(path.join(innoDir, 'unins000.exe'))) throw new Error('installed Inno Setup still contains unins000.exe');
      }
    }

    log('[toolchain] done — run: node scripts/build.mjs');
  } finally {
    try { rmTree(stagingRoot); } catch {}
  }
}

export function runSelfTest() {
  let checks = 0;
  const ok = (cond, msg) => { assert.ok(cond, msg); checks++; };
  const eq = (a, b, msg) => { assert.deepEqual(a, b, msg); checks++; };
  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'netmusic-t15-selftest-'));
  try {
    // 1) VST3 path mapping and three-directory completeness.
    const tcFake = path.join(tmp, 'tc-map');
    const targets = vst3TargetPaths(tcFake);
    eq(targets, {
      vst3_public_sdk: path.join(tcFake, 'vst3sdk', 'public.sdk'),
      vst3_base: path.join(tcFake, 'vst3sdk', 'base'),
      vst3_pluginterfaces: path.join(tcFake, 'vst3sdk', 'pluginterfaces'),
    }, 'VST3 target paths must land directly under .toolchain/vst3sdk');
    eq(Object.values(VST3_REPOS), ['public.sdk', 'base', 'pluginterfaces']);
    for (const p of Object.values(targets)) ok(!p.includes(path.join('vst3sdk', 'vst3sdk')), `no nested vst3sdk: ${p}`);

    const sdkFake = path.join(tcFake, 'vst3sdk');
    for (const [repoName, rels] of Object.entries(VST3_KEY_FILES)) {
      const sub = VST3_REPOS[repoName];
      for (const rel of rels) {
        const f = path.join(sdkFake, sub, ...rel.split('/'));
        fs.mkdirSync(path.dirname(f), { recursive: true });
        fs.writeFileSync(f, 'x');
      }
    }
    for (const [repoName, pin] of Object.entries(VST3_PINS)) {
      ok(/^[0-9a-f]{40}$/.test(pin.commit) && /^[0-9a-f]{64}$/.test(pin.sha256), `${repoName} pinned to commit + sha256`);
    }
    ok(!isVst3Complete(sdkFake), 'key files without pin marker rejected (old master snapshot not trusted)');
    writeVst3Marker(sdkFake);
    ok(isVst3Complete(sdkFake), 'complete 3-dir VST3 layout with matching pin marker accepted');
    const wrongPins = vst3ExpectedPins();
    wrongPins.vst3_base.commit = '0'.repeat(40);
    fs.writeFileSync(path.join(sdkFake, VST3_MARKER), JSON.stringify({ markerVersion: 1, repos: wrongPins }));
    ok(!isVst3Complete(sdkFake), 'mismatched VST3 commit marker rejected');
    writeVst3Marker(sdkFake);
    fs.rmSync(path.join(sdkFake, 'base', 'source', 'fobject.cpp'));
    ok(!isVst3Complete(sdkFake), 'missing base key file rejected even when public.sdk exists and marker valid');
    fs.rmSync(sdkFake, { recursive: true, force: true });
    console.log('ok - vst3 path mapping and 3-directory completeness');

    // 2) xwin completion marker + key MSVC/SDK files.
    const xwFake = path.join(tmp, 'xwin-fake');
    const put = (rel, content = 'x') => {
      const f = path.join(xwFake, ...rel.split('/'));
      fs.mkdirSync(path.dirname(f), { recursive: true });
      fs.writeFileSync(f, content);
    };
    const msvcRel = 'VC/Tools/MSVC/14.44.17.14';
    const sdkRel = '10.0.26100';
    put(`${msvcRel}/include/iostream`);
    put(`${msvcRel}/lib/x64/msvcrt.lib`);
    put(`${msvcRel}/lib/x64/vcruntime.lib`);
    put(`Windows Kits/10/Include/${sdkRel}/um/windows.h`);
    put(`Windows Kits/10/Include/${sdkRel}/ucrt/corecrt.h`);
    put(`Windows Kits/10/Lib/${sdkRel}/um/x64/kernel32.lib`);
    put(`Windows Kits/10/Lib/${sdkRel}/ucrt/x64/ucrt.lib`);
    ok(!isXwinComplete(xwFake), 'xwin without completion marker is incomplete even when files exist');
    ok(xwinKeyFilesExist(xwFake));
    // Also verify writeXwinMarker-equivalent contract via a staged marker + isXwinComplete.
    writeXwinMarker(xwFake);
    ok(isXwinComplete(xwFake), 'valid marker + all key files accepted');
    fs.rmSync(path.join(xwFake, msvcRel, 'lib', 'x64', 'msvcrt.lib'));
    ok(!isXwinComplete(xwFake), 'missing msvcrt.lib rejected despite marker');
    put(`${msvcRel}/lib/x64/msvcrt.lib`);
    fs.writeFileSync(path.join(xwFake, XWIN_MARKER), '{broken json');
    ok(!isXwinComplete(xwFake), 'corrupt marker rejected');
    fs.writeFileSync(path.join(xwFake, XWIN_MARKER), JSON.stringify({ markerVersion: 1, xwinVersion: XWIN_VERSION, layout: 'winsysroot', archiveSha256: '0'.repeat(64) }));
    ok(!isXwinComplete(xwFake), 'marker for different archive rejected');
    console.log('ok - xwin key files and completion marker');

    // 3) Proxy propagation across every download type, strict flags and .part naming via fake runner.
    const proxy = 'http://proxy.invalid:7890';
    const recordedArgs = [];
    const payloads = new Map();
    const fakeCurl = (args) => {
      recordedArgs.push([...args]);
      const outIdx = args.indexOf('--output');
      ok(outIdx >= 0 && outIdx + 1 < args.length, 'curl uses --output array argument');
      const partPath = args[outIdx + 1];
      ok(partPath.endsWith('.part'), `curl writes .part first: ${partPath}`);
      ok(!fs.existsSync(partPath), 'stale .part removed before curl runs');
      const url = args[args.length - 1];
      fs.mkdirSync(path.dirname(partPath), { recursive: true });
      fs.writeFileSync(partPath, payloads.get(url));
    };
    const dlRoot = path.join(tmp, 'proxy-dl');
    const urls = allDownloadUrls();
    ok(urls.length === 14, `expected 14 download descriptors (LLVM, xwin, 3 VST3, ORT, 2 models, 3 model licenses, MiSans font zip, Inno Setup + its isl), got ${urls.length}`);
    ok(urls.some((u) => u.url === INNO_URL) && urls.some((u) => u.url === INNO_ISL_URL), 'allDownloadUrls covers the Inno Setup pins');
    for (const item of urls) {
      const payload = Buffer.from(`fixture-payload-for-${item.kind}\0with\0bytes`, 'utf8');
      payloads.set(item.url, payload);
      const target = path.join(dlRoot, item.kind.replace(/[^a-z0-9]/gi, '_') + '.bin');
      const res = ensureCachedFile({
        url: item.url, filePath: target, sha256: crypto.createHash('sha256').update(payload).digest('hex'),
        proxy, curlRunner: fakeCurl, log: () => {},
      });
      ok(res.downloaded && res.fromCache === false && res.attempts === 1);
      ok(sha256File(target) === crypto.createHash('sha256').update(payload).digest('hex'));
      ok(!fs.existsSync(`${target}.part`), 'no .part left after rename');
    }
    eq(recordedArgs.length, 14);
    for (let i = 0; i < recordedArgs.length; i++) {
      const a = recordedArgs[i];
      ok(a.includes('--fail') && a.includes('--location') && a.includes('--silent') && a.includes('--show-error'), 'strict curl flags present');
      const pIdx = a.indexOf('--proxy');
      ok(pIdx >= 0 && a[pIdx + 1] === proxy, `proxy passed consistently for ${urls[i].kind}`);
      eq(a[a.length - 1], urls[i].url, 'URL is passed as a single final argument');
    }
    // Proxy resolution tests (env override + WinINET per-protocol server string).
    eq(systemProxy({ env: { HTTPS_PROXY: '127.0.0.1:9999' }, platform: 'win32' }), 'http://127.0.0.1:9999');
    eq(systemProxy({
      env: {}, platform: 'win32',
      queryReg: () => 'ProxyEnable REG_DWORD 0x1\r\nProxyServer REG_SZ http=10.0.0.1:8080;https=127.0.0.1:8888\r\n',
    }), 'http://127.0.0.1:8888');
    eq(systemProxy({ env: {}, platform: 'win32', queryReg: () => 'ProxyEnable REG_DWORD 0x0\r\nProxyServer REG_SZ 127.0.0.1:8888' }), '');
    console.log('ok - proxy argument parity and curl strict flags');

    // 4) Hash mismatch deletes bad cache before re-download (archive and model filename shapes).
    for (const fname of ['fake-model.onnx', 'fake-archive.tar.xz']) {
      const good = Buffer.from(`good-content-${fname}-1234567890`);
      const bad = Buffer.from(`CORRUPT-NONEMPTY-${fname}`);
      const sha = crypto.createHash('sha256').update(good).digest('hex');
      const target = path.join(tmp, 'heal-cache', fname);
      fs.mkdirSync(path.dirname(target), { recursive: true });
      fs.writeFileSync(target, bad);
      fs.writeFileSync(`${target}.part`, 'stale-part');
      const observations = [];
      const r = ensureCachedFile({
        url: `https://offline.invalid/${fname}`, filePath: target, sha256: sha, proxy: '',
        curlRunner: (args) => {
          observations.push({ targetExistedAtCurl: fs.existsSync(target), partExistedAtCurl: fs.existsSync(`${target}.part`) });
          fs.writeFileSync(args[args.indexOf('--output') + 1], good);
        },
        log: () => {},
      });
      ok(observations.length === 1 && observations[0].targetExistedAtCurl === false && observations[0].partExistedAtCurl === false,
        'bad cached file and stale .part deleted before curl re-download starts');
      ok(r.downloaded && r.attempts === 1 && fs.readFileSync(target).equals(good));

      // Corrupt cache hit is NOT trusted on a second run either.
      fs.writeFileSync(target, bad);
      const r2 = ensureCachedFile({
        url: `https://offline.invalid/${fname}`, filePath: target, sha256: sha, proxy: '',
        curlRunner: (args) => fs.writeFileSync(args[args.indexOf('--output') + 1], good), log: () => {},
      });
      ok(r2.downloaded && fs.readFileSync(target).equals(good));
    }
    // Corrupt .part from first download is discarded and re-downloaded.
    {
      const target = path.join(tmp, 'heal-cache', 'flaky.tar.gz');
      const good = Buffer.from('good-part-body');
      let calls = 0;
      const r = ensureCachedFile({
        url: 'https://offline.invalid/flaky', filePath: target,
        sha256: crypto.createHash('sha256').update(good).digest('hex'),
        curlRunner: (args) => {
          calls++;
          fs.writeFileSync(args[args.indexOf('--output') + 1], calls === 1 ? 'bad-part-body' : good);
        },
        log: () => {},
      });
      ok(calls === 2 && r.attempts === 2 && fs.readFileSync(target).equals(good) && !fs.existsSync(`${target}.part`));
    }
    // Persistent corrupt downloads never leave a bad cache file or .part behind.
    {
      const target = path.join(tmp, 'heal-cache', 'always-bad.tar.gz');
      fs.writeFileSync(target, 'corrupt-old');
      let calls = 0;
      let threw = false;
      try {
        ensureCachedFile({
          url: 'https://offline.invalid/always-bad', filePath: target, sha256: 'a'.repeat(64), maxAttempts: 2,
          curlRunner: (args) => { calls++; fs.writeFileSync(args[args.indexOf('--output') + 1], 'still-bad'); }, log: () => {},
        });
      } catch { threw = true; }
      ok(threw && calls === 2 && !fs.existsSync(target) && !fs.existsSync(`${target}.part`));
    }
    // Non-empty valid cache is reused without invoking curl.
    {
      const target = path.join(tmp, 'heal-cache', 'good-cached.bin');
      const body = Buffer.from('already-good');
      fs.writeFileSync(target, body);
      let calls = 0;
      const r = ensureCachedFile({
        url: 'https://offline.invalid/unused', filePath: target, sha256: crypto.createHash('sha256').update(body).digest('hex'),
        curlRunner: () => { calls++; }, log: () => {},
      });
      ok(r.fromCache && !r.downloaded && calls === 0);
    }
    console.log('ok - hash-mismatch delete-then-redownload self-healing');

    // 5) Same-volume staging, atomic directory replacement and stale temp cleanup.
    const tcStage = path.join(tmp, 'tc-stage');
    fs.mkdirSync(path.join(tcStage, '_bootstrap_tmp_stale', 'nested'), { recursive: true });
    fs.writeFileSync(path.join(tcStage, '_bootstrap_tmp_stale', 'nested', 'f'), 'x');
    fs.mkdirSync(path.join(tcStage, 'keep-me'), { recursive: true });
    cleanStaleTempDirs(tcStage);
    ok(!fs.existsSync(path.join(tcStage, '_bootstrap_tmp_stale')) && fs.existsSync(path.join(tcStage, 'keep-me')));
    const stageOne = path.join(tcStage, '_bootstrap_tmp_test1', 'llvm');
    fs.mkdirSync(stageOne, { recursive: true });
    fs.writeFileSync(path.join(stageOne, 'v.txt'), 'new');
    const live = path.join(tcStage, 'llvm');
    fs.mkdirSync(live, { recursive: true });
    fs.writeFileSync(path.join(live, 'v.txt'), 'old');
    placeDirectoryAtomic(stageOne, live);
    eq(fs.readFileSync(path.join(live, 'v.txt'), 'utf8'), 'new');
    ok(!fs.readdirSync(tcStage).some((n) => n.includes('.bak-')), 'no leftover backup dir after atomic placement');
    let crossVolumeThrew = false;
    try { assertSameVolume(path.resolve(tcStage), volumeRootOf(tcStage) === 'c:\\' ? 'F:\\t15-other-vol' : 'C:\\t15-other-vol'); }
    catch { crossVolumeThrew = true; }
    ok(crossVolumeThrew, 'cross-volume move refuses explicitly instead of EXDEV');
    console.log('ok - same-volume atomic placement and stale temp cleanup');

    // 6) model / license manifest pins (issue #21): both bundled models are MIT, pinned to fixed
    //    commit URLs with sha256, and the retired non-commercial S-KEY model is no longer fetched.
    ok(MODELS.length === 2 && MODELS.every((m) => /^[0-9a-f]{64}$/.test(m.sha256) && !m.url.includes('/resolve/main/')));
    ok(MODELS.some((m) => m.name === 'beat_this_small0.onnx') && MODELS.some((m) => m.name === 'drone-v2.onnx'),
      'bundled models are Beat This! small0 + drone-v2.onnx');
    ok(!MODELS.some((m) => /skey|keynet/i.test(m.name)), 'retired S-KEY and keynet models are not downloaded');
    ok(MODEL_LICENSE_FILES.length === 3 && MODEL_LICENSE_FILES.every((l) => /^[0-9a-f]{64}$/.test(l.sha256)),
      'three model/font license snapshots pinned by sha256');
    ok(MODEL_LICENSE_FILES.some((l) => l.name === 'drone-v2-LICENSE.txt') &&
       MODEL_LICENSE_FILES.some((l) => l.name === 'MiSans-LICENSE.pdf'),
      'drone-v2 and MiSans license snapshots are installed');
    ok(LEGACY_MODEL_FILES.includes('skey.onnx') && LEGACY_MODEL_FILES.includes('keynet.onnx'),
      'legacy S-KEY and keynet models are cleaned from .toolchain/models');
    ok(LEGACY_LICENSE_FILES.includes('musical-key-cnn-LICENSE.txt'),
      'retired MusicalKeyCNN license snapshots are cleaned from .toolchain/licenses');
    ok(/^[0-9a-f]{64}$/.test(MISANS_ZIP_SHA256) && /^[0-9a-f]{64}$/.test(MISANS_FONT_SHA256) &&
       MISANS_FONT_MEMBER === 'MiSans/ttf/MiSans-Bold.ttf',
      'MiSans zip + font member pins are well formed');
    console.log('ok - model and license manifest pins');

    // 7) Inno Setup pins, completeness marker and the registry cleanup guard. Offline only: nothing
    //    here downloads the installer or starts it.
    ok(/^[0-9a-f]{64}$/.test(INNO_SHA256) && /^[0-9a-f]{64}$/.test(INNO_ISL_SHA256),
      'Inno Setup installer and ChineseSimplified.isl sha256 pins are well formed');
    ok(INNO_URL === `${GH_PROXY}https://github.com/jrsoftware/issrc/releases/download/is-6_7_4/innosetup-${INNO_VERSION}.exe`,
      'Inno Setup URL is pinned to the is-6_7_4 tag through gh-proxy');
    ok(INNO_ISL_URL === `${GH_PROXY}https://raw.githubusercontent.com/jrsoftware/issrc/is-6_7_4/Files/Languages/Unofficial/ChineseSimplified.isl`,
      'ChineseSimplified.isl URL is pinned to the is-6_7_4 tag through gh-proxy');
    ok(!/\/(main|master)\//.test(INNO_URL) && !/\/(main|master)\//.test(INNO_ISL_URL), 'no floating branch in Inno Setup pins');
    ok(INNO_SIZE === 10604576 && INNO_ISL_SIZE === 20905, 'Inno Setup payload sizes are pinned');
    ok(COMPONENT_NAMES.has('inno'), 'inno is part of the default bootstrap components');
    ok(COMPONENT_NAMES.has('fonts'), 'fonts is part of the default bootstrap components');

    const innoFake = path.join(tmp, 'inno-fake');
    const putInno = (rel, content = 'x') => {
      const f = path.join(innoFake, ...rel.split('/'));
      fs.mkdirSync(path.dirname(f), { recursive: true });
      fs.writeFileSync(f, content);
    };
    for (const rel of INNO_REQUIRED_FILES) putInno(rel);
    ok(!isInnoComplete(innoFake), 'Inno Setup without a pin marker is incomplete even when every file exists');
    fs.writeFileSync(path.join(innoFake, INNO_MARKER), JSON.stringify({
      markerVersion: 1, version: INNO_VERSION, sha256: INNO_SHA256, chineseIslSha256: INNO_ISL_SHA256,
    }));
    ok(isInnoComplete(innoFake), 'complete Inno Setup layout with matching pin marker accepted');
    fs.writeFileSync(path.join(innoFake, INNO_MARKER), JSON.stringify({
      markerVersion: 1, version: '0.0.0', sha256: INNO_SHA256, chineseIslSha256: INNO_ISL_SHA256,
    }));
    ok(!isInnoComplete(innoFake), 'marker naming a different Inno Setup version rejected');
    fs.writeFileSync(path.join(innoFake, INNO_MARKER), JSON.stringify({
      markerVersion: 1, version: INNO_VERSION, sha256: '0'.repeat(64), chineseIslSha256: INNO_ISL_SHA256,
    }));
    ok(!isInnoComplete(innoFake), 'marker with a different installer sha256 rejected');
    fs.writeFileSync(path.join(innoFake, INNO_MARKER), JSON.stringify({
      markerVersion: 1, version: INNO_VERSION, sha256: INNO_SHA256, chineseIslSha256: '0'.repeat(64),
    }));
    ok(!isInnoComplete(innoFake), 'marker with a different ChineseSimplified.isl sha256 rejected');
    fs.writeFileSync(path.join(innoFake, INNO_MARKER), '{broken json');
    ok(!isInnoComplete(innoFake), 'corrupt Inno Setup marker rejected');
    writeInnoMarker(innoFake);
    ok(isInnoComplete(innoFake), 'restored marker accepted again');
    fs.rmSync(path.join(innoFake, 'ISCC.exe'));
    ok(!isInnoComplete(innoFake), 'missing ISCC.exe rejected even with a valid marker');
    putInno('ISCC.exe');
    fs.rmSync(path.join(innoFake, 'Languages', INNO_ISL_FILE));
    ok(!isInnoComplete(innoFake), 'missing Languages/ChineseSimplified.isl rejected even with a valid marker');
    putInno(`Languages/${INNO_ISL_FILE}`);
    ok(isInnoComplete(innoFake), 'all key files plus marker accepted');
    putInno('unins000.exe');
    putInno('unins000.dat');
    eq(innoUninstallResidue(innoFake), ['unins000.exe', 'unins000.dat'], 'uninstaller residue is detected');
    for (const residue of innoUninstallResidue(innoFake)) fs.rmSync(path.join(innoFake, residue), { force: true });
    eq(innoUninstallResidue(innoFake), [], 'uninstaller residue removal leaves nothing behind');
    ok(isInnoComplete(innoFake), 'uninstaller residue is not part of the completeness requirement');

    // The HKCU uninstall entry created by the silent extraction may only be deleted when its
    // InstallLocation still points at our own staging directory.
    const stagedSample = 'F:\\repo\\.toolchain\\_bootstrap_tmp_abc\\inno-stage';
    const regSample = '\r\nHKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Inno Setup 6_is1\r\n' +
      `    InstallLocation    REG_SZ    ${stagedSample}\\\r\n\r\n`;
    eq(parseRegInstallLocation(regSample), `${stagedSample}\\`);
    eq(parseRegInstallLocation(''), '');
    ok(innoInstallLocationMatches(`${stagedSample}\\`, stagedSample.toUpperCase()), 'InstallLocation match ignores case and a trailing backslash');
    ok(!innoInstallLocationMatches('C:\\Program Files (x86)\\Inno Setup 6\\', stagedSample), 'a real Inno Setup install never matches our staging dir');
    ok(!innoInstallLocationMatches('', stagedSample), 'a key without InstallLocation never matches');
    const foreignCalls = [];
    const foreign = cleanupInnoUninstallKey(stagedSample, {
      reg: (args) => {
        foreignCalls.push([...args]);
        return args[0] === 'query'
          ? { status: 0, stdout: regSample.replace(stagedSample, 'C:\\Program Files (x86)\\Inno Setup 6') }
          : { status: 0, stdout: '' };
      },
    });
    ok(foreign.present && !foreign.deleted && !foreignCalls.some((a) => a[0] === 'delete'),
      'a foreign uninstall key is never deleted');
    const ownCalls = [];
    const own = cleanupInnoUninstallKey(stagedSample, {
      reg: (args) => {
        ownCalls.push([...args]);
        return args[0] === 'query' ? { status: 0, stdout: regSample } : { status: 0, stdout: '' };
      },
    });
    ok(own.present && own.deleted &&
      ownCalls.some((a) => a[0] === 'delete' && a[1] === INNO_UNINSTALL_KEY && a.includes('/f')),
      'our own staging uninstall key is deleted');
    const absent = cleanupInnoUninstallKey(stagedSample, { reg: () => ({ status: 1, stdout: '' }) });
    ok(!absent.present && !absent.deleted, 'a missing uninstall key is a no-op');
    const backupFile = path.join(tmp, 'inno-uninstall-backup.reg');
    const regCalls = [];
    const fakeReg = (args) => {
      regCalls.push(args[0]);
      if (args[0] === 'export') fs.writeFileSync(args[2], 'Windows Registry Editor Version 5.00\r\n');
      return { status: 0, stdout: '' };
    };
    backupInnoUninstallKey(backupFile, { reg: fakeReg });
    restoreInnoUninstallKey(backupFile, { reg: fakeReg });
    eq(regCalls, ['export', 'import'], 'pre-existing uninstall key is exported before and imported back after the extraction');

    // Registry teardown must never lose a real Inno Setup uninstall key or report success after a
    // failed cleanup/restore. Everything below uses an in-memory fake reg.exe: no real registry I/O.
    const makeFakeReg = ({ store = new Map(), failDelete = false, failImport = false } = {}) => {
      const calls = [];
      const reg = (args) => {
        calls.push([...args]);
        const [cmd, key] = args;
        if (cmd === 'query') {
          if (!store.has(key)) return { status: 1, stdout: '', stderr: '' };
          const hive = key.replace(/^HKCU\\/i, 'HKEY_CURRENT_USER\\');
          return {
            status: 0,
            stdout: `\r\n${hive}\r\n    InstallLocation    REG_SZ    ${store.get(key)}\r\n\r\n`,
            stderr: '',
          };
        }
        if (cmd === 'export') {
          if (!store.has(key)) return { status: 1, stdout: '', stderr: '' };
          fs.writeFileSync(
            args[2],
            `Windows Registry Editor Version 5.00\r\n\r\n; key=${key}\r\n; InstallLocation=${store.get(key)}\r\n`,
          );
          return { status: 0, stdout: '', stderr: '' };
        }
        if (cmd === 'delete') {
          if (failDelete) return { status: 1, stdout: '', stderr: 'access denied' };
          store.delete(key);
          return { status: 0, stdout: '', stderr: '' };
        }
        if (cmd === 'import') {
          if (failImport) return { status: 1, stdout: '', stderr: 'access denied' };
          const content = fs.readFileSync(args[1], 'utf8');
          const keyMatch = /; key=(.+)\r?\n/.exec(content);
          const locMatch = /; InstallLocation=(.*)\r?\n/.exec(content);
          if (keyMatch && locMatch) store.set(keyMatch[1], locMatch[1]);
          return { status: 0, stdout: '', stderr: '' };
        }
        return { status: 1, stdout: '', stderr: 'unsupported' };
      };
      return { store, calls, reg };
    };

    // a) Happy path: our staged key is deleted, the pre-existing key is restored, the staging backup
    //    file is removed and nothing is persisted.
    {
      const persistDir = path.join(tmp, 'inno-persist-normal');
      const stagingDir = path.join(tmp, 'inno-stage-normal');
      const stagedDir = path.join(stagingDir, 'inno-stage');
      fs.mkdirSync(stagedDir, { recursive: true });
      const originalLocation = 'C:\\Program Files (x86)\\Inno Setup 6\\';
      const fake = makeFakeReg();
      fake.store.set(INNO_UNINSTALL_KEY, originalLocation);
      const regBackupFile = path.join(stagingDir, 'inno-uninstall-previous.reg');
      backupInnoUninstallKey(regBackupFile, { reg: fake.reg });
      // The silent extraction overwrites the uninstall key with our staging InstallLocation.
      fake.store.set(INNO_UNINSTALL_KEY, `${stagedDir}\\`);
      const finale = finalizeInnoUninstallRegistry({
        stagedInno: stagedDir, persistDir, regBackupFile, hadRegBackup: true, bodyError: null,
        regRunner: fake.reg, log: () => {},
      });
      eq(finale.cleanup.deleted, true, 'finalize deletes the uninstall key created by our own extraction');
      eq(finale.restored, true, 'finalize restores the pre-existing Inno Setup uninstall key');
      eq(fake.store.get(INNO_UNINSTALL_KEY), originalLocation, 'restored uninstall key keeps the original InstallLocation');
      ok(!fs.existsSync(regBackupFile), 'staging .reg backup is removed after a successful restore');
      ok(!fs.existsSync(persistDir), 'nothing is persisted outside staging when the restore succeeds');
      rmTree(stagingDir);
    }

    // b) Restore (reg import) fails: the backup must be persisted outside staging, survive the
    //    staging cleanup intact, and the thrown error must name it plus the manual import command.
    {
      const persistDir = path.join(tmp, 'inno-persist-restorefail');
      const stagingDir = path.join(tmp, 'inno-stage-restorefail');
      const stagedDir = path.join(stagingDir, 'inno-stage');
      fs.mkdirSync(stagedDir, { recursive: true });
      const originalLocation = 'C:\\Program Files (x86)\\Inno Setup 6\\';
      const fake = makeFakeReg();
      fake.store.set(INNO_UNINSTALL_KEY, originalLocation);
      const regBackupFile = path.join(stagingDir, 'inno-uninstall-previous.reg');
      backupInnoUninstallKey(regBackupFile, { reg: fake.reg });
      const backupContent = fs.readFileSync(regBackupFile, 'utf8');
      fake.store.set(INNO_UNINSTALL_KEY, `${stagedDir}\\`);
      const failing = makeFakeReg({ store: fake.store, failImport: true });
      let message = '';
      let threw = false;
      try {
        finalizeInnoUninstallRegistry({
          stagedInno: stagedDir, persistDir, regBackupFile, hadRegBackup: true, bodyError: null,
          regRunner: failing.reg, log: () => {},
        });
      } catch (err) {
        threw = true;
        message = err.message;
      }
      ok(threw, 'a failed registry restore throws instead of logging a warning and reporting success');
      const persisted = fs.existsSync(persistDir)
        ? fs.readdirSync(persistDir).filter((n) => /^inno-uninstall-backup-.*\.reg$/.test(n))
        : [];
      eq(persisted.length, 1, 'a failed restore keeps exactly one timestamped .reg backup in persistDir');
      const persistedPath = persisted.length === 1 ? path.join(persistDir, persisted[0]) : '';
      ok(
        persistedPath && message.includes(persistedPath) && message.includes(`reg.exe import "${persistedPath}"`),
        'restore failure error names the persisted backup path and the manual reg.exe import command',
      );
      rmTree(stagingDir);
      ok(
        persistedPath && isNonEmptyFile(persistedPath) && fs.readFileSync(persistedPath, 'utf8') === backupContent,
        'persisted backup survives staging removal with the original .reg content intact',
      );
      rmTree(persistDir);
    }

    // c) Cleanup (reg delete) fails: fatal, the key is left alone and nothing is silently ignored.
    {
      const persistDir = path.join(tmp, 'inno-persist-delfail');
      const stagingDir = path.join(tmp, 'inno-stage-delfail');
      const stagedDir = path.join(stagingDir, 'inno-stage');
      fs.mkdirSync(stagedDir, { recursive: true });
      const fake = makeFakeReg({ failDelete: true });
      fake.store.set(INNO_UNINSTALL_KEY, `${stagedDir}\\`);
      let message = '';
      let threw = false;
      try {
        finalizeInnoUninstallRegistry({
          stagedInno: stagedDir, persistDir, regBackupFile: path.join(stagingDir, 'none.reg'),
          hadRegBackup: false, bodyError: null, regRunner: fake.reg, log: () => {},
        });
      } catch (err) {
        threw = true;
        message = err.message;
      }
      ok(threw && message.includes('清理临时卸载注册键失败'), 'a failed reg delete makes finalize throw');
      ok(fake.store.has(INNO_UNINSTALL_KEY), 'the uninstall key is untouched when reg delete fails');
      ok(!fs.existsSync(persistDir), 'no backup is persisted when only cleanup failed');
      rmTree(stagingDir);
    }

    // d) Installer body error with a successful registry teardown: the original error propagates as-is.
    {
      const stagingDir = path.join(tmp, 'inno-stage-bodyerr');
      const stagedDir = path.join(stagingDir, 'inno-stage');
      fs.mkdirSync(stagedDir, { recursive: true });
      const fake = makeFakeReg();
      fake.store.set(INNO_UNINSTALL_KEY, `${stagedDir}\\`);
      const bodyErr = new Error('installer body exploded');
      let caught = null;
      try {
        finalizeInnoUninstallRegistry({
          stagedInno: stagedDir, persistDir: path.join(tmp, 'inno-persist-bodyerr'),
          regBackupFile: path.join(stagingDir, 'none.reg'), hadRegBackup: false, bodyError: bodyErr,
          regRunner: fake.reg, log: () => {},
        });
      } catch (err) {
        caught = err;
      }
      ok(caught === bodyErr, 'installer body error is rethrown unchanged when registry teardown succeeds');
      ok(!fake.store.has(INNO_UNINSTALL_KEY), 'registry cleanup still runs when the installer body failed');
      rmTree(stagingDir);
    }

    // e) A reg.exe process failure (status null + error) is an error, never treated as "key missing".
    {
      const spawnFail = () => ({ status: null, error: new Error('spawnSync reg.exe ENOENT') });
      let existsThrew = false;
      try {
        innoUninstallKeyExists({ reg: spawnFail });
      } catch {
        existsThrew = true;
      }
      ok(existsThrew, 'innoUninstallKeyExists throws on a reg.exe process failure instead of returning false');
      let cleanupThrew = false;
      try {
        cleanupInnoUninstallKey(stagedSample, { reg: spawnFail });
      } catch {
        cleanupThrew = true;
      }
      ok(cleanupThrew, 'cleanupInnoUninstallKey throws on a reg.exe process failure instead of returning a no-op');
    }
    console.log('ok - inno registry teardown: restore, persisted backup and failure propagation');
    console.log('ok - inno setup pins, marker and registry cleanup guard');

    console.log(`SELF-TEST OK (${checks} assertions, 0 network requests)`);
    return checks;
  } finally {
    rmTree(tmp);
  }
}

const invokedPath = process.argv[1] ? path.resolve(process.argv[1]) : '';
const thisPath = path.resolve(fileURLToPath(import.meta.url));
const isMain = process.platform === 'win32' ? invokedPath.toLowerCase() === thisPath.toLowerCase() : invokedPath === thisPath;

if (isMain) {
  try {
    if (process.argv.slice(2).includes('--self-test')) runSelfTest();
    else bootstrap();
  } catch (err) {
    console.error(`[toolchain] FAILED: ${err && err.stack ? err.stack : err}`);
    process.exitCode = 1;
  }
}
