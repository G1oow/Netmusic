#!/usr/bin/env node
// Reproduces the repo-local toolchain in /.toolchain (gitignored), idempotent.
// Nothing is installed outside this repository: no admin rights, no system installers.
// Sources (2026-12 verified):
//   - LLVM 23.1.7 win64 (clang-cl/lld-link): NJU GitHub-release mirror (fast in CN; ~18 MB/s)
//   - xwin 0.10.0 (MSVC CRT + Windows SDK, /winsysroot layout): GitHub releases; packages via Microsoft CDN
//   - VST3 SDK (public.sdk + pluginterfaces + base): steinbergmedia repos via gh-proxy.org
//   - WebView2 SDK 1.0.4402.50: nuget flat container
// Usage: node scripts/bootstrap-toolchain.mjs
import { spawnSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const repo = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const tc = path.join(repo, '.toolchain');
const cache = path.join(process.env.PI_SCRATCH_DIR || os.tmpdir(), 'netmusic-toolchain-cache');
fs.mkdirSync(tc, { recursive: true });
fs.mkdirSync(cache, { recursive: true });

const LLVM_URL = 'https://mirrors.nju.edu.cn/github-release/llvm/llvm-project/LLVM%2023.1.7/clang%2Bllvm-23.1.7-x86_64-pc-windows-msvc.tar.xz';
const XWIN_URL = 'https://github.com/Jake-Shadle/xwin/releases/download/0.10.0/xwin-0.10.0-x86_64-pc-windows-msvc.tar.gz';
const GH_PROXY = 'https://gh-proxy.org/';
const VST3_REPOS = { vst3_public_sdk: 'vst3sdk/public.sdk', vst3_base: 'vst3sdk/base', vst3_pluginterfaces: 'vst3sdk/pluginterfaces' };
const WV2_VERSION = '1.0.4402.50';
const WV2_URL = `https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/${WV2_VERSION}/microsoft.web.webview2.${WV2_VERSION}.nupkg`;

function run(exe, args) {
  const r = spawnSync(exe, args, { cwd: repo, stdio: 'inherit' });
  if (r.status !== 0) throw new Error(`${exe} ${args.join(' ')} -> exit ${r.status}`);
}
function download(url, to) {
  if (fs.existsSync(to) && fs.statSync(to).size > 0) { console.log(`  [cached] ${path.basename(to)}`); return; }
  console.log(`  [download] ${url}`);
  run('curl.exe', ['-sSL', '--retry', '3', '-o', to, url]);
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

// 4) WebView2 SDK -------------------------------------------------------------
if (!fs.existsSync(path.join(tc, 'webview2', 'build', 'native', 'include', 'WebView2.h'))) {
  console.log('[toolchain] WebView2 SDK');
  const nupkg = path.join(cache, 'webview2.nupkg');
  download(WV2_URL, nupkg);
  const dest = path.join(tc, 'webview2');
  fs.rmSync(dest, { recursive: true, force: true });
  fs.mkdirSync(dest, { recursive: true });
  fs.copyFileSync(nupkg, path.join(dest, 'package.zip'));
  extract(path.join(dest, 'package.zip'), dest);
  fs.rmSync(path.join(dest, 'package.zip'));
} else console.log('[toolchain] WebView2 SDK already present');

console.log('[toolchain] done — run: node scripts/build.mjs');
