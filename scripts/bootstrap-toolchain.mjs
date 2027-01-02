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
//   - NSIS 3.13 portable zip (makensis, headers, plugins, language files): official SourceForge mirrors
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

// NSIS 3.13 (makensis) is only used to compile the installer script under scripts/installer. It ships
// as an official portable zip: nothing is installed system-wide, no registry keys are written, and
// the archive is extracted inside the repository staging directory before being placed atomically.
export const NSIS_VERSION = '3.13';
export const NSIS_URL = `https://sourceforge.net/projects/nsis/files/NSIS%203/${NSIS_VERSION}/nsis-${NSIS_VERSION}.zip/download`;
export const NSIS_URLS = [
  NSIS_URL,
  `https://downloads.sourceforge.net/project/nsis/NSIS%203/${NSIS_VERSION}/nsis-${NSIS_VERSION}.zip`,
  `https://prdownloads.sourceforge.net/nsis/nsis-${NSIS_VERSION}.zip?download`,
];
export const NSIS_SHA256 = 'ba63dffc4410ee89193e1cb5a41989991bd77c61068da17e3156d136b7b0b3d8';
export const NSIS_SIZE = 2363925;
export const NSIS_MARKER = '.netmusic-nsis-pins.json';
export const NSIS_KEY_FILES = [
  'makensis.exe',
  'Include/MUI2.nsh',
  'Include/nsDialogs.nsh',
  'Include/LogicLib.nsh',
  'Include/FileFunc.nsh',
  'Include/WinMessages.nsh',
  'Plugins/x86-unicode/nsDialogs.dll',
  'Plugins/x86-unicode/nsExec.dll',
  'Plugins/x86-unicode/UserInfo.dll',
  'Plugins/x86-unicode/System.dll',
  'Stubs/lzma_solid-x86-unicode',
  'Stubs/uninst',
  'Contrib/Language files/SimpChinese.nlf',
  'Contrib/Language files/SimpChinese.nsh',
  'COPYING',
  'nsisconf.nsh',
];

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
// makensis.exe plus the headers, plugins, stubs, language files and license it needs at compile time.
const STAGING_PREFIX = '_bootstrap_tmp_';
export const COMPONENT_NAMES = new Set(['llvm', 'xwin', 'vst3', 'onnxruntime', 'models', 'fonts', 'nsis']);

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

export function curlDownloadArgs(url, partPath, proxy = '', extraCurlArgs = []) {
  const args = [
    '--fail', '--location', '--silent', '--show-error',
    '--retry', '3', '--retry-delay', '2', '--connect-timeout', '20', '--max-time', '3600',
    ...extraCurlArgs,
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
  log = (msg) => console.log(msg), maxAttempts = 2, extraCurlArgs = [],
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
      curlRunner(curlDownloadArgs(url, part, proxy, extraCurlArgs));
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

export function isNsisComplete(root) {
  if (!hasAllFiles(root, NSIS_KEY_FILES)) return false;
  const markerPath = path.join(root, NSIS_MARKER);
  if (!isNonEmptyFile(markerPath)) return false;
  try {
    if (fs.statSync(markerPath).size > 16384) return false;
    const m = JSON.parse(fs.readFileSync(markerPath, 'utf8'));
    return !!m && m.version === NSIS_VERSION && m.sha256 === NSIS_SHA256 && m.size === NSIS_SIZE;
  } catch {
    return false;
  }
}

function writeNsisMarker(root) {
  fs.writeFileSync(path.join(root, NSIS_MARKER), JSON.stringify({
    markerVersion: 1, version: NSIS_VERSION, sha256: NSIS_SHA256, size: NSIS_SIZE,
  }, null, 2) + '\n', 'utf8');
}

// Short curl timeouts for the official NSIS mirrors; the base --retry 3 still applies.
const NSIS_CURL_ARGS = ['--connect-timeout', '15', '--max-time', '180'];

// Download the NSIS portable zip into the cache, self-healing a bad cached archive or stale .part
// and failing over through NSIS_URLS (every mirror serves the same pinned size + sha256).
export function ensureNsisArchive({
  cacheFile, proxy = '', curlRunner = defaultCurlRunner, log = (msg) => console.log(msg),
  urls = NSIS_URLS, sha256 = NSIS_SHA256, size = NSIS_SIZE, extraCurlArgs = NSIS_CURL_ARGS,
}) {
  const expectedSha = String(sha256 || '').toLowerCase();
  if (!/^[0-9a-f]{64}$/.test(expectedSha)) throw new Error(`invalid expected NSIS sha256: ${sha256}`);
  if (fs.existsSync(cacheFile)) {
    if (isNonEmptyFile(cacheFile) && fs.statSync(cacheFile).size === size && sha256File(cacheFile) === expectedSha) {
      log(`  [cached] ${path.basename(cacheFile)}`);
      return { filePath: cacheFile, fromCache: true, downloaded: false, attempts: 0, mirror: '' };
    }
    log(`  [cache-invalid] removing bad cached file ${path.basename(cacheFile)}`);
    fs.rmSync(cacheFile, { recursive: true, force: true });
    fs.rmSync(`${cacheFile}.part`, { force: true });
    if (fs.existsSync(cacheFile)) throw new Error(`failed to remove invalid cached file ${cacheFile}`);
  } else {
    fs.rmSync(`${cacheFile}.part`, { force: true });
  }
  const failures = [];
  for (const url of urls) {
    try {
      const res = ensureCachedFile({
        url, filePath: cacheFile, sha256: expectedSha, proxy, curlRunner, log,
        maxAttempts: 1, extraCurlArgs,
      });
      const actualSize = fs.statSync(cacheFile).size;
      if (actualSize !== size) {
        fs.rmSync(cacheFile, { force: true });
        throw new Error(`size mismatch: expected ${size}, got ${actualSize}`);
      }
      return { ...res, mirror: url };
    } catch (err) {
      fs.rmSync(`${cacheFile}.part`, { force: true });
      failures.push(`${url}: ${err.message}`);
      log(`  [mirror-failed] ${url}: ${err.message}`);
    }
  }
  throw new Error(`NSIS ${NSIS_VERSION} 下载失败，所有镜像均不可用：\n  - ${failures.join('\n  - ')}`);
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
    { kind: 'nsis', url: NSIS_URL },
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

    if (components.has('nsis')) {
      const nsisDir = path.join(tc, 'nsis');
      if (isNsisComplete(nsisDir)) {
        log('[toolchain] NSIS already complete');
      } else {
        log('[toolchain] NSIS (makensis for setup.exe)');
        const archive = path.join(cache, `nsis-${NSIS_VERSION}.zip`);
        ensureNsisArchive({ cacheFile: archive, proxy, curlRunner, log });
        if (fs.statSync(archive).size !== NSIS_SIZE) {
          throw new Error(`unexpected NSIS archive size: ${fs.statSync(archive).size} != ${NSIS_SIZE}`);
        }
        const extractDir = path.join(stagingRoot, 'nsis-extract');
        extract(archive, extractDir);
        const inner = findSingleTopDir(extractDir);
        if (path.basename(inner) !== `nsis-${NSIS_VERSION}`) {
          throw new Error(`unexpected NSIS archive top-level directory: ${path.basename(inner)}`);
        }
        const stagedNsis = path.join(stagingRoot, 'nsis-stage');
        assertSameVolume(inner, stagedNsis);
        fs.renameSync(inner, stagedNsis);
        if (!hasAllFiles(stagedNsis, NSIS_KEY_FILES)) {
          throw new Error('extracted NSIS archive is missing required files');
        }
        writeNsisMarker(stagedNsis);
        if (!isNsisComplete(stagedNsis)) throw new Error('staged NSIS failed completion check');
        placeDirectoryAtomic(stagedNsis, nsisDir);
        if (!isNsisComplete(nsisDir)) throw new Error('NSIS placement failed completeness check');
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
    ok(urls.length === 13, `expected 13 download descriptors (LLVM, xwin, 3 VST3, ORT, 2 models, 3 model licenses, MiSans font zip, NSIS 3.13), got ${urls.length}`);
    ok(urls.some((u) => u.url === MISANS_ZIP_URL), 'allDownloadUrls covers the MiSans font zip');
    ok(urls.some((u) => u.url === NSIS_URL), 'allDownloadUrls covers the NSIS 3.13 archive');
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
    eq(recordedArgs.length, 13);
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

    // 7) NSIS 3.13 pins, completeness marker, archive cache self-heal and mirror failover.
    //    Offline only: every download below is driven by a fake curl runner.
    ok(/^[0-9a-f]{64}$/.test(NSIS_SHA256), 'NSIS archive sha256 pin is well formed');
    ok(NSIS_VERSION === '3.13' && NSIS_SHA256 === 'ba63dffc4410ee89193e1cb5a41989991bd77c61068da17e3156d136b7b0b3d8' &&
      NSIS_SIZE === 2363925, 'NSIS version, sha256 and byte size pins match the official 3.13 zip');
    ok(NSIS_URL === 'https://sourceforge.net/projects/nsis/files/NSIS%203/3.13/nsis-3.13.zip/download',
      'NSIS primary URL is the official SourceForge download endpoint');
    eq(NSIS_URLS.length, 3, 'three official SourceForge mirrors are listed');
    ok(NSIS_URLS[0] === NSIS_URL && new Set(NSIS_URLS).size === NSIS_URLS.length, 'mirrors are distinct and start with the primary URL');
    for (const u of NSIS_URLS) {
      let parsed = null;
      try { parsed = new URL(u); } catch {}
      ok(parsed && parsed.protocol === 'https:' && /^([a-z0-9-]+\.)*sourceforge\.net$/i.test(parsed.hostname),
        `NSIS mirror is an official https sourceforge host: ${u}`);
      const decodedPath = decodeURIComponent(parsed ? parsed.pathname : '').toLowerCase();
      ok(decodedPath.includes('nsis-3.13.zip') || decodedPath.includes('nsis 3'), `NSIS mirror path pins the 3.13 zip: ${u}`);
    }
    ok(NSIS_MARKER === '.netmusic-nsis-pins.json', 'NSIS completion marker filename is pinned');
    eq(NSIS_KEY_FILES.length, 16, 'NSIS key file list covers compiler, headers, plugins, stubs, language files and license');
    for (const rel of ['makensis.exe', 'Include/MUI2.nsh', 'Include/nsDialogs.nsh', 'Include/LogicLib.nsh',
      'Include/FileFunc.nsh', 'Include/WinMessages.nsh', 'Plugins/x86-unicode/nsDialogs.dll',
      'Plugins/x86-unicode/nsExec.dll', 'Plugins/x86-unicode/UserInfo.dll', 'Plugins/x86-unicode/System.dll',
      'Stubs/lzma_solid-x86-unicode', 'Stubs/uninst', 'Contrib/Language files/SimpChinese.nlf',
      'Contrib/Language files/SimpChinese.nsh', 'COPYING', 'nsisconf.nsh']) {
      ok(NSIS_KEY_FILES.includes(rel), `NSIS key files include ${rel}`);
    }
    ok(!NSIS_KEY_FILES.some((f) => /uac\.dll/i.test(f)), 'official NSIS zip does not ship UAC.dll');
    ok(COMPONENT_NAMES.has('nsis'), 'nsis is part of the default bootstrap components');
    ok(!COMPONENT_NAMES.has('inno'), 'inno is no longer a bootstrap component');
    {
      const urls = allDownloadUrls();
      ok(!urls.some((u) => /inno/i.test(u.kind) || /inno/i.test(u.url)), 'allDownloadUrls no longer references Inno Setup');
      ok(urls.some((u) => u.kind === 'nsis' && u.url === NSIS_URL), 'allDownloadUrls includes the NSIS archive');
    }
    ok(COMPONENT_NAMES.has('fonts'), 'fonts is part of the default bootstrap components');

    const nsisFake = path.join(tmp, 'nsis-fake');
    const putNsis = (rel, content = 'x') => {
      const f = path.join(nsisFake, ...rel.split('/'));
      fs.mkdirSync(path.dirname(f), { recursive: true });
      fs.writeFileSync(f, content);
    };
    for (const rel of NSIS_KEY_FILES) putNsis(rel);
    ok(!isNsisComplete(nsisFake), 'NSIS without a pin marker is incomplete even when every file exists');
    writeNsisMarker(nsisFake);
    ok(isNsisComplete(nsisFake), 'complete NSIS layout with matching pin marker accepted');
    fs.writeFileSync(path.join(nsisFake, NSIS_MARKER), JSON.stringify({
      version: NSIS_VERSION, sha256: NSIS_SHA256, size: NSIS_SIZE, extra: 'ignored',
    }));
    ok(isNsisComplete(nsisFake), 'extra marker fields are ignored when version/sha256/size match');
    fs.writeFileSync(path.join(nsisFake, NSIS_MARKER), JSON.stringify({
      markerVersion: 1, version: '0.0.0', sha256: NSIS_SHA256, size: NSIS_SIZE,
    }));
    ok(!isNsisComplete(nsisFake), 'marker naming a different NSIS version rejected');
    fs.writeFileSync(path.join(nsisFake, NSIS_MARKER), JSON.stringify({
      markerVersion: 1, version: NSIS_VERSION, sha256: '0'.repeat(64), size: NSIS_SIZE,
    }));
    ok(!isNsisComplete(nsisFake), 'marker with a different archive sha256 rejected');
    fs.writeFileSync(path.join(nsisFake, NSIS_MARKER), JSON.stringify({
      markerVersion: 1, version: NSIS_VERSION, sha256: NSIS_SHA256, size: NSIS_SIZE + 1,
    }));
    ok(!isNsisComplete(nsisFake), 'marker with a different archive size rejected');
    fs.writeFileSync(path.join(nsisFake, NSIS_MARKER), '{broken json');
    ok(!isNsisComplete(nsisFake), 'corrupt NSIS marker rejected');
    fs.rmSync(path.join(nsisFake, NSIS_MARKER));
    ok(!isNsisComplete(nsisFake), 'missing NSIS marker rejected');
    writeNsisMarker(nsisFake);
    ok(isNsisComplete(nsisFake), 'restored marker accepted again');
    fs.rmSync(path.join(nsisFake, 'makensis.exe'));
    ok(!isNsisComplete(nsisFake), 'missing makensis.exe rejected even with a valid marker');
    putNsis('makensis.exe');
    fs.writeFileSync(path.join(nsisFake, 'Stubs', 'uninst'), '');
    ok(!isNsisComplete(nsisFake), 'empty Stubs/uninst rejected even with a valid marker');
    putNsis('Stubs/uninst', 'MZ');
    fs.rmSync(path.join(nsisFake, 'Contrib', 'Language files', 'SimpChinese.nlf'));
    ok(!isNsisComplete(nsisFake), 'missing SimpChinese.nlf rejected even with a valid marker');
    putNsis('Contrib/Language files/SimpChinese.nlf');
    fs.rmSync(path.join(nsisFake, 'Stubs', 'uninst'));
    fs.mkdirSync(path.join(nsisFake, 'Stubs', 'uninst'));
    ok(!isNsisComplete(nsisFake), 'Stubs/uninst must be a non-empty file, not a directory');
    fs.rmSync(path.join(nsisFake, 'Stubs', 'uninst'), { recursive: true, force: true });
    putNsis('Stubs/uninst', 'MZ');
    ok(isNsisComplete(nsisFake), 'all key files plus marker accepted');

    // Archive cache self-heal: corrupt cache + stale .part are removed before curl runs.
    {
      const goodZip = Buffer.from('fake-nsis-zip-payload-1234567890');
      const goodSha = crypto.createHash('sha256').update(goodZip).digest('hex');
      const cacheFile = path.join(tmp, 'nsis-cache', `nsis-${NSIS_VERSION}.zip`);
      fs.mkdirSync(path.dirname(cacheFile), { recursive: true });
      fs.writeFileSync(cacheFile, 'corrupt-cached-zip');
      fs.writeFileSync(`${cacheFile}.part`, 'stale-part');
      const observations = [];
      const argsSeen = [];
      const mirrorOne = 'https://mirror-one.invalid/nsis-3.13.zip';
      const res = ensureNsisArchive({
        cacheFile, proxy, urls: [mirrorOne], sha256: goodSha, size: goodZip.length,
        curlRunner: (args) => {
          argsSeen.push([...args]);
          observations.push({
            targetExistedAtCurl: fs.existsSync(cacheFile),
            partExistedAtCurl: fs.existsSync(`${cacheFile}.part`),
          });
          fs.writeFileSync(args[args.indexOf('--output') + 1], goodZip);
        },
        log: () => {},
      });
      ok(observations.length === 1 && observations[0].targetExistedAtCurl === false &&
        observations[0].partExistedAtCurl === false,
      'bad NSIS cache and stale .part deleted before curl re-download starts');
      ok(res.downloaded && res.fromCache === false && res.mirror === mirrorOne);
      ok(fs.readFileSync(cacheFile).equals(goodZip) && !fs.existsSync(`${cacheFile}.part`), 'verified NSIS archive renamed into cache');
      const a = argsSeen[0];
      ok(a.includes('--fail') && a.includes('--location') && a.includes('--silent') && a.includes('--show-error'),
        'NSIS download keeps strict curl flags');
      ok(a[a.indexOf('--proxy') + 1] === proxy, 'NSIS download passes the resolved proxy');
      ok(a[a.lastIndexOf('--max-time') + 1] === '180' && a[a.lastIndexOf('--connect-timeout') + 1] === '15',
        'NSIS download applies its shorter curl timeouts');
      eq(a[a.length - 1], mirrorOne, 'NSIS mirror URL is the final curl argument');

      // A valid cached archive is reused without invoking curl at all.
      let cacheCalls = 0;
      const reuse = ensureNsisArchive({
        cacheFile, proxy: '', urls: [mirrorOne], sha256: goodSha, size: goodZip.length,
        curlRunner: () => { cacheCalls++; }, log: () => {},
      });
      ok(reuse.fromCache && !reuse.downloaded && cacheCalls === 0, 'valid cached NSIS archive is reused offline');

      // Mirror failover: first mirror serves corrupt bytes, second serves the verified archive.
      fs.rmSync(cacheFile, { force: true });
      const failoverUrls = ['https://mirror-one.invalid/nsis-3.13.zip', 'https://mirror-two.invalid/nsis-3.13.zip'];
      const failoverCalls = [];
      const failover = ensureNsisArchive({
        cacheFile, proxy: '', urls: failoverUrls, sha256: goodSha, size: goodZip.length,
        curlRunner: (args) => {
          const url = args[args.length - 1];
          failoverCalls.push(url);
          fs.writeFileSync(args[args.indexOf('--output') + 1], url === failoverUrls[0] ? 'corrupt-mirror-bytes' : goodZip);
        },
        log: () => {},
      });
      eq(failoverCalls, failoverUrls, 'first mirror is tried, fails, then the next mirror is tried');
      ok(failover.downloaded && failover.mirror === failoverUrls[1] && fs.readFileSync(cacheFile).equals(goodZip));
      ok(!fs.existsSync(`${cacheFile}.part`), 'no .part remains after mirror failover');

      // Every mirror failing leaves no bad cache or .part and reports every mirror reason.
      fs.rmSync(cacheFile, { force: true });
      const badUrls = ['https://mirror-one.invalid/nsis-3.13.zip', 'https://mirror-two.invalid/nsis-3.13.zip'];
      let failMessage = '';
      let failThrew = false;
      try {
        ensureNsisArchive({
          cacheFile, proxy: '', urls: badUrls, sha256: goodSha, size: goodZip.length,
          curlRunner: (args) => fs.writeFileSync(args[args.indexOf('--output') + 1], 'still-bad'),
          log: () => {},
        });
      } catch (err) {
        failThrew = true;
        failMessage = err.message;
      }
      ok(failThrew && failMessage.includes('NSIS') && badUrls.every((u) => failMessage.includes(u)),
        'all-mirror failure throws a Chinese error naming each mirror');
      ok(/失败/.test(failMessage) && !fs.existsSync(cacheFile) && !fs.existsSync(`${cacheFile}.part`),
        'all-mirror failure leaves no cache file or .part behind');

      // A payload with the pinned sha256 but an unexpected byte size is rejected too.
      fs.rmSync(cacheFile, { force: true });
      let sizeThrew = false;
      try {
        ensureNsisArchive({
          cacheFile, proxy: '', urls: [mirrorOne], sha256: goodSha, size: goodZip.length + 1,
          curlRunner: (args) => fs.writeFileSync(args[args.indexOf('--output') + 1], goodZip),
          log: () => {},
        });
      } catch {
        sizeThrew = true;
      }
      ok(sizeThrew && !fs.existsSync(cacheFile) && !fs.existsSync(`${cacheFile}.part`),
        'NSIS archive with wrong byte size is rejected and removed from cache');
    }
    console.log('ok - nsis 3.13 pins, completeness marker, cache self-heal and mirror failover');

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
