#!/usr/bin/env node
// Reproduces the repo-local toolchain in /.toolchain (gitignored), idempotent.
// Nothing is installed outside this repository: no admin rights, no system installers.
// Sources (2026-12 verified):
//   - LLVM 23.1.7 win64 (clang-cl/lld-link): NJU GitHub-release mirror (fast in CN; ~18 MB/s)
//   - xwin 0.10.0 (MSVC CRT + Windows SDK, /winsysroot layout): GitHub releases; packages via Microsoft CDN
//   - VST3 SDK (public.sdk + pluginterfaces + base): steinbergmedia repos via gh-proxy.org
// Usage: node scripts/bootstrap-toolchain.mjs
import { spawnSync } from 'node:child_process';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
// Windows system proxy (curl.exe ignores the WinINET settings that PowerShell honours).
function systemProxy() {
  if (process.env.HTTPS_PROXY || process.env.HTTP_PROXY) return process.env.HTTPS_PROXY || process.env.HTTP_PROXY;
  if (process.platform !== 'win32') return '';
  try {
    const q = spawnSync('reg.exe', ['query', 'HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings'], { encoding: 'utf8' });
    const out = q.stdout || '';
    const enable = /ProxyEnable\s+REG_DWORD\s+0x([0-9a-fA-F]+)/.exec(out);
    const server = /ProxyServer\s+REG_SZ\s+(\S+)/.exec(out);
    if (enable && parseInt(enable[1], 16) !== 0 && server)
      return server[1].includes('://') ? server[1] : `http://${server[1]}`;
  } catch {}
  return '';
}
function sha256File(file) {
  return crypto.createHash('sha256').update(fs.readFileSync(file)).digest('hex');
}
function download(url, to, proxy = '') {
  if (fs.existsSync(to) && fs.statSync(to).size > 0) { console.log(`  [cached] ${path.basename(to)}`); return; }
  console.log(`  [download] ${url}`);
  const args = ['-sSL', '--retry', '3', '-o', to];
  if (proxy) args.push('--proxy', proxy);
  args.push(url);
  run('curl.exe', args);
}

const repo = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const tc = path.join(repo, '.toolchain');
const cache = path.join(process.env.PI_SCRATCH_DIR || os.tmpdir(), 'netmusic-toolchain-cache');
fs.mkdirSync(tc, { recursive: true });
fs.mkdirSync(cache, { recursive: true });

const LLVM_URL = 'https://mirrors.nju.edu.cn/github-release/llvm/llvm-project/LLVM%2023.1.7/clang%2Bllvm-23.1.7-x86_64-pc-windows-msvc.tar.xz';
const XWIN_URL = 'https://github.com/Jake-Shadle/xwin/releases/download/0.10.0/xwin-0.10.0-x86_64-pc-windows-msvc.tar.gz';
const GH_PROXY = 'https://gh-proxy.org/';
const VST3_REPOS = { vst3_public_sdk: 'vst3sdk/public.sdk', vst3_base: 'vst3sdk/base', vst3_pluginterfaces: 'vst3sdk/pluginterfaces' };

function run(exe, args) {
  const r = spawnSync(exe, args, { cwd: repo, stdio: 'inherit' });
  if (r.status !== 0) throw new Error(`${exe} ${args.join(' ')} -> exit ${r.status}`);
}
function extract(archive, dest) {
  fs.mkdirSync(dest, { recursive: true });
  run('tar.exe', ['-xf', archive, '-C', dest]);
}

// 1) LLVM --------------------------------------------------------------------
const clangCl = path.join(tc, 'llvm', 'bin', 'clang-cl.exe');
if (!fs.existsSync(clangCl)) {
  console.log('[toolchain] LLVM (clang-cl + lld)');
  const archive = path.join(cache, 'llvm.tar.xz');
  download(LLVM_URL, archive);
  const tmp = path.join(tc, '_llvm_tmp');
  fs.rmSync(tmp, { recursive: true, force: true });
  extract(archive, tmp);
  const inner = fs.readdirSync(tmp, { withFileTypes: true }).find((e) => e.isDirectory());
  fs.rmSync(path.join(tc, 'llvm'), { recursive: true, force: true });
  fs.renameSync(path.join(tmp, inner.name), path.join(tc, 'llvm'));
  fs.rmSync(tmp, { recursive: true, force: true });
} else console.log('[toolchain] LLVM already present');

// 2) xwin splat (MSVC CRT + Windows SDK) --------------------------------------
const xwinOut = path.join(tc, 'xwin');
if (!fs.existsSync(path.join(xwinOut, 'VC', 'Tools', 'MSVC'))) {
  console.log('[toolchain] xwin splat');
  const archive = path.join(cache, 'xwin.tar.gz');
  download(XWIN_URL, archive);
  const bin = path.join(tc, 'xwin-bin');
  fs.rmSync(bin, { recursive: true, force: true });
  extract(archive, bin);
  const dir = fs.readdirSync(bin).map((n) => path.join(bin, n)).find((p) => fs.existsSync(path.join(p, 'xwin.exe')));
  run(path.join(dir, 'xwin.exe'), [
    '--accept-license', '--cache-dir', path.join(cache, 'xwin-cache'), '--arch', 'x86_64', 'splat',
    '--output', xwinOut, '--use-winsysroot-style', '--preserve-ms-arch-notation', '--disable-symlinks',
  ]);
} else console.log('[toolchain] xwin already present');

// 3) VST3 SDK (public.sdk + base + pluginterfaces in one include root) --------
const sdkRoot = path.join(tc, 'vst3sdk');
if (!fs.existsSync(path.join(sdkRoot, 'public.sdk', 'source'))) {
  console.log('[toolchain] VST3 SDK');
  for (const [repoName, subdir] of Object.entries(VST3_REPOS)) {
    const archive = path.join(cache, `${repoName}.tar.gz`);
    download(`${GH_PROXY}https://github.com/steinbergmedia/${repoName}/archive/refs/heads/master.tar.gz`, archive);
    const tmp = path.join(cache, `_x_${repoName}`);
    fs.rmSync(tmp, { recursive: true, force: true });
    extract(archive, tmp);
    const inner = fs.readdirSync(tmp).map((n) => path.join(tmp, n)).find((p) => fs.statSync(p).isDirectory());
    const dest = path.join(sdkRoot, subdir);
    fs.rmSync(dest, { recursive: true, force: true });
    fs.mkdirSync(path.dirname(dest), { recursive: true });
    fs.renameSync(inner, dest);
  }
} else console.log('[toolchain] VST3 SDK already present');

// 4) ONNX Runtime 1.22.0 (MIT, x64) -------------------------------------------
const ORT_VERSION = '1.22.0';
const ortDir = path.join(tc, 'onnxruntime');
if (!fs.existsSync(path.join(ortDir, 'bin', 'onnxruntime.dll'))) {
  console.log('[toolchain] ONNX Runtime');
  const nupkg = path.join(cache, `microsoft.ml.onnxruntime.${ORT_VERSION}.nupkg`);
  download(`https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime/${ORT_VERSION}/microsoft.ml.onnxruntime.${ORT_VERSION}.nupkg`, nupkg);
  const tmp = path.join(tc, '_ort_tmp');
  fs.rmSync(tmp, { recursive: true, force: true });
  extract(nupkg, tmp);
  fs.rmSync(ortDir, { recursive: true, force: true });
  fs.mkdirSync(path.join(ortDir, 'bin'), { recursive: true });
  fs.cpSync(path.join(tmp, 'build', 'native', 'include'), path.join(ortDir, 'include'), { recursive: true });
  fs.copyFileSync(path.join(tmp, 'runtimes', 'win-x64', 'native', 'onnxruntime.dll'), path.join(ortDir, 'bin', 'onnxruntime.dll'));
  for (const f of ['LICENSE', 'ThirdPartyNotices.txt']) {
    if (fs.existsSync(path.join(tmp, f))) fs.copyFileSync(path.join(tmp, f), path.join(ortDir, f));
  }
  fs.rmSync(tmp, { recursive: true, force: true });
} else console.log('[toolchain] ONNX Runtime already present');

// 5) Models: Beat This! small (BPM, MIT weights) + S-KEY (key, non-commercial weights) ---
const modelsDir = path.join(tc, 'models');
fs.mkdirSync(modelsDir, { recursive: true });
const MODELS = [
  {
    name: 'beat_this_small0.onnx',
    url: 'https://huggingface.co/nilsbc/beat-this-onnx/resolve/main/beat_this_small0.onnx',
    sha256: '53fda6e96afae7f44d898fa5f020272eda967a92839306bf7a3d0898fb8a0d9a',
  },
  {
    name: 'skey.onnx',
    url: 'https://huggingface.co/musetric/skey-onnx/resolve/main/skey.onnx',
    sha256: '5113c1378c1007c8559fcb767593366ba9794397b060535eb80a113db50530fc',
  },
];
const modelProxy = systemProxy();
for (const model of MODELS) {
  const dest = path.join(modelsDir, model.name);
  if (fs.existsSync(dest) && sha256File(dest) === model.sha256) { console.log(`  [cached] ${model.name}`); continue; }
  const cached = path.join(cache, 'models', model.name);
  if (!fs.existsSync(cached) || sha256File(cached) !== model.sha256) download(model.url, cached, modelProxy);
  const actual = sha256File(cached);
  if (actual !== model.sha256) throw new Error(`sha256 mismatch for ${model.name}: ${actual}`);
  fs.copyFileSync(cached, dest);
  console.log(`  [model] ${model.name}`);
}

console.log('[toolchain] done — run: node scripts/build.mjs');
