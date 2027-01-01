#!/usr/bin/env node
// Packages a distributable Netmusic VST3 release zip from the single asset manifest
// (scripts/bundle-assets.mjs) and the repo version source (VERSION):
//   node scripts/package-release.mjs [--mode public|non-commercial-research]
//        [--skip-build] [--repo-root <dir>] [--out-dir <dir>] [--stage-dir <dir>]
//        [--manifest <file.json>] [--release-notes] [--self-test]
//
// - Refuses (nonzero, Chinese reason) when the manifest contains weights whose redistribution is
//   not 'allowed' for a public package, or 'forbidden' for any package, and clears the staging
//   directory so no restricted file can be left behind.
// - Stages into a freshly emptied directory by whitelist, writes a deterministic zip (fixed
//   timestamps, forward-slash paths, UTF-8 names) + <zip>.sha256, then re-reads the zip, extracts
//   it into a fresh temp dir, verifies the whitelist/hashes/license completeness, runs the smoke
//   host (probe.exe) against the extracted module, and checks the runtime data directory
//   derivation (nettest paths) on the extracted layout.
import { spawnSync } from 'node:child_process';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import zlib from 'node:zlib';
import {
  BUNDLE_DIR_NAME,
  LICENSES_DIR_REL,
  LICENSE_FILES,
  MODEL_ASSETS,
  RUNTIME_ASSETS,
  selectLicensesForAssets,
} from './bundle-assets.mjs';
import { loadVersion, PROJECT_NAME, releaseBaseName, VENDOR } from './version.mjs';

const scriptDir = path.dirname(fileURLToPath(import.meta.url));
const defaultRepo = path.resolve(scriptDir, '..');

export class PackageError extends Error {}

const MODES = ['public', 'non-commercial-research'];

//--- manifest ------------------------------------------------------------------------------------
export function loadManifest(repoRoot, manifestFile) {
  if (!manifestFile) {
    return { runtimeAssets: RUNTIME_ASSETS, modelAssets: MODEL_ASSETS, licenseFiles: LICENSE_FILES };
  }
  const file = path.resolve(manifestFile);
  let raw;
  try {
    raw = JSON.parse(fs.readFileSync(file, 'utf8'));
  } catch (err) {
    throw new PackageError(`无法读取资产清单 ${file}：${err.message}`);
  }
  if (!raw || !Array.isArray(raw.runtimeAssets) || !Array.isArray(raw.modelAssets) || !Array.isArray(raw.licenseFiles)) {
    throw new PackageError(`资产清单 ${file} 必须包含 runtimeAssets / modelAssets / licenseFiles 三个数组`);
  }
  return { runtimeAssets: raw.runtimeAssets, modelAssets: raw.modelAssets, licenseFiles: raw.licenseFiles };
}

function validateManifest(manifest) {
  const all = [...manifest.runtimeAssets, ...manifest.modelAssets];
  for (const a of all) {
    if (!a || typeof a.name !== 'string' || typeof a.source !== 'string' || typeof a.bundleTarget !== 'string') {
      throw new PackageError('资产清单条目缺少 name/source/bundleTarget');
    }
    if (!/^[a-f0-9]{64}$/.test(a.sha256 || '') || !Number.isInteger(a.size) || a.size <= 0) {
      throw new PackageError(`资产 ${a.name} 缺少有效的 sha256/size 固定值`);
    }
    if (!['allowed', 'non-commercial-research', 'forbidden'].includes(a.redistribution)) {
      throw new PackageError(`资产 ${a.name} 的 redistribution 无效：${JSON.stringify(a.redistribution)}`);
    }
    if (!Array.isArray(a.licenseFiles) || a.licenseFiles.length === 0) {
      throw new PackageError(`资产 ${a.name} 未声明 licenseFiles`);
    }
    if (a.bundleTarget.includes('..') || a.bundleTarget.startsWith('/') || a.bundleTarget.includes('\\')) {
      throw new PackageError(`资产 ${a.name} 的 bundleTarget 路径非法：${a.bundleTarget}`);
    }
  }
  for (const l of manifest.licenseFiles) {
    if (!l || typeof l.bundleName !== 'string' || lsSourcePath(l) === null) {
      throw new PackageError('许可清单条目缺少 bundleName 与 toolchainPath/repoPath');
    }
    if (!/^[a-f0-9]{64}$/.test(l.sha256 || '')) {
      throw new PackageError(`许可文件 ${l.bundleName} 缺少有效的 sha256 固定值`);
    }
  }
}

function lsSourcePath(l) {
  if (typeof l.repoPath === 'string' && l.repoPath) return ['repo', l.repoPath];
  if (typeof l.toolchainPath === 'string' && l.toolchainPath) return ['toolchain', l.toolchainPath];
  return null;
}

export function sourcePathFor(repoRoot, relKind, relPath) {
  return relKind === 'repo'
    ? path.join(repoRoot, ...relPath.split('/'))
    : path.join(repoRoot, '.toolchain', ...relPath.split('/'));
}

function assetSourcePath(repoRoot, asset) {
  return path.join(repoRoot, '.toolchain', ...asset.source.split('/'));
}

function licenseSourcePath(repoRoot, license) {
  const [kind, rel] = lsSourcePath(license);
  return sourcePathFor(repoRoot, kind, rel);
}

//--- license gate / plan -------------------------------------------------------------------------
function redistributionText(r) {
  if (r === 'allowed') return '允许公开再分发';
  if (r === 'non-commercial-research') return '仅限非商业研究，禁止商业分发';
  if (r === 'forbidden') return '禁止再分发';
  return `未知（${r}）`;
}

export function selectLicenses(manifest, activeAssets, mode) {
  const allAssets = [...manifest.runtimeAssets, ...manifest.modelAssets];
  return selectLicensesForAssets(allAssets, activeAssets, manifest.licenseFiles, {
    allowNonCommercialOnly: mode === 'non-commercial-research',
  });
}

export function planPackage({ manifest, mode, version }) {
  if (!MODES.includes(mode)) {
    throw new PackageError(`未知的打包模式 ${JSON.stringify(mode)}（可用：${MODES.join(' / ')}）`);
  }
  validateManifest(manifest);
  const allAssets = [...manifest.runtimeAssets, ...manifest.modelAssets];
  const forbidden = allAssets.filter((a) => a.redistribution === 'forbidden');
  const restricted = allAssets.filter((a) => a.redistribution !== 'allowed');
  if (forbidden.length > 0) {
    const list = forbidden.map((a) => `\`${a.name}\`（禁止再分发）`).join('、');
    throw new PackageError(`资产清单包含禁止再分发的资产：${list}；任何分发模式都拒绝打包，请先从清单移除该资产。`);
  }
  if (mode === 'public' && restricted.length > 0) {
    const list = restricted
      .map((a) => `\`${a.name}\`（${redistributionText(a.redistribution)}）`)
      .join('、');
    throw new PackageError(
      `资产清单包含非公开再分发的权重：${list}；公开 Release 打包已拒绝。` +
        '请改用 --mode non-commercial-research（仅适用于仅限非商业研究的资产）或先从清单移除该资产。',
    );
  }
  if (mode === 'non-commercial-research') {
    const hasResearch = allAssets.some((a) => a.redistribution === 'non-commercial-research');
    if (!hasResearch) {
      throw new PackageError(
        '资产清单中没有仅限非商业研究的资产，--mode non-commercial-research 不适用；请使用 --mode public。',
      );
    }
  }
  const activeAssets = allAssets; // forbidden already rejected; public has no restricted left
  const activeLicenses = selectLicenses(manifest, activeAssets, mode);
  const licenseNames = new Set(activeLicenses.map((l) => l.bundleName));
  for (const a of activeAssets) {
    for (const lf of a.licenseFiles) {
      if (!licenseNames.has(lf)) {
        throw new PackageError(`资产 ${a.name} 声明的许可文件 ${lf} 不在当前模式的有效许可清单中`);
      }
    }
  }
  return {
    mode,
    version,
    assets: activeAssets,
    runtimeAssets: manifest.runtimeAssets,
    modelAssets: manifest.modelAssets,
    licenses: activeLicenses,
    restrictedAssets: restricted,
  };
}

//--- text rendering ------------------------------------------------------------------------------
function bundleTreeLines(plan) {
  const lines = [];
  for (const a of plan.assets) lines.push(`  - \`${BUNDLE_DIR_NAME}\\${a.bundleTarget.replaceAll('/', '\\')}\``);
  lines.push(`  - \`${BUNDLE_DIR_NAME}\\${LICENSES_DIR_REL.replaceAll('/', '\\')}\\\`（许可与来源原文）`);
  return lines.join('\n');
}

function licenseTable(plan) {
  const lines = ['| 组件/模型 | 文件位置 | 许可/再分发 |', '|---|---|---|'];
  for (const a of plan.assets) {
    lines.push(
      `| ${a.name} | \`${BUNDLE_DIR_NAME}/${a.bundleTarget}\` | ${a.licenseLabel}（${redistributionText(a.redistribution)}） |`,
    );
  }
  for (const l of plan.licenses) {
    lines.push(`| 许可/声明文件 | \`${BUNDLE_DIR_NAME}/${LICENSES_DIR_REL}/${l.bundleName}\` | ${l.licenseLabel || l.bundleName} |`);
  }
  return lines.join('\n');
}

export function modeNotice(plan) {
  if (plan.mode === 'public') return '';
  const list = plan.restrictedAssets
    .map((a) => `\`${a.name}\`（${redistributionText(a.redistribution)}）`)
    .join('、');
  return (
    '> ## ⚠️ 仅限非商业研究用途（NON-COMMERCIAL RESEARCH ONLY）\n>\n' +
    `> 本包包含仅限非商业研究的模型/权重（${list}），**不得用于商业用途**，也**不得作为公开常规发行版分发**；` +
    '仅可在非商业研究、学习与个人评估范围内使用。\n' +
    '> 如需商业分发，请取得相关权利人授权，或改用不含受限权重的公开包。\n'
  );
}

function modeExtra(plan) {
  if (plan.mode === 'public') return '';
  return `\n- 本包为仅限非商业研究用途的构建（non-commercial-research），受限资产清单：${plan.restrictedAssets
    .map((a) => a.name)
    .join('、')}。`;
}

function zipNameFor(plan) {
  return `${releaseBaseName({ version: plan.version }, plan.mode)}.zip`;
}

function substitute(template, vars) {
  let out = template;
  for (const [k, v] of Object.entries(vars)) out = out.replaceAll(`{{${k}}}`, v);
  return out;
}

export function renderInstall(plan, zipName) {
  const template = fs.readFileSync(path.join(scriptDir, 'release-install-template.md'), 'utf8');
  return substitute(template, {
    VERSION: plan.version,
    ZIP_NAME: zipName,
    MODE_NOTICE: modeNotice(plan),
    MODE_EXTRA: modeExtra(plan),
    BUNDLE_FILES: bundleTreeLines(plan),
    LICENSE_TABLE: licenseTable(plan),
  });
}

export function renderReleaseNotes(plan, zipName) {
  const template = fs.readFileSync(path.join(scriptDir, 'release-notes-template.md'), 'utf8');
  return substitute(template, {
    VERSION: plan.version,
    ZIP_NAME: zipName,
    MODE_NOTICE: modeNotice(plan),
    MODE_EXTRA: modeExtra(plan),
    LICENSE_TABLE: licenseTable(plan),
  });
}

//--- deterministic zip --------------------------------------------------------------------------
const CRC_TABLE = (() => {
  const table = new Uint32Array(256);
  for (let n = 0; n < 256; n++) {
    let c = n;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
    table[n] = c >>> 0;
  }
  return table;
})();

export function crc32(buf) {
  let c = 0xffffffff;
  for (let i = 0; i < buf.length; i++) c = CRC_TABLE[(c ^ buf[i]) & 0xff] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}

export function assertSafeEntryName(name) {
  if (typeof name !== 'string' || !name || name.includes('\\') || name.startsWith('/')) {
    throw new PackageError(`zip 条目路径非法：${JSON.stringify(name)}`);
  }
  const segs = name.split('/');
  if (segs.some((s) => s === '' || s === '.' || s === '..')) {
    throw new PackageError(`zip 条目路径非法：${JSON.stringify(name)}`);
  }
}

export const FORBIDDEN_ZIP_PATTERNS = [
  /(^|\/)(\.runtime|\.git|\.toolchain|\.pi)(\/|$)/i,
  /(^|\/)(config\.json|AGENTS\.md|VERSION|1\.js)(\/|$)/i,
  /(^|\/)(cache|logs)(\/|$)/i,
  /\.(analysis\.txt|meta\.txt|log|pdb|obj|ilk|exp|tmp|part|wav|mp3|flac|mp4|pgm)$/i,
  /(^|\/)(probe|nettest|editortest)\.exe$/i,
];

export function forbiddenPathReason(entryPath) {
  for (const re of FORBIDDEN_ZIP_PATTERNS) {
    if (re.test(entryPath)) return `匹配禁止模式 ${re}`;
  }
  return null;
}

export function buildZip(entries) {
  const sorted = [...entries].sort((a, b) => (a.name < b.name ? -1 : a.name > b.name ? 1 : 0));
  const locals = [];
  const centrals = [];
  let offset = 0;
  for (const e of sorted) {
    assertSafeEntryName(e.name);
    const nameBuf = Buffer.from(e.name, 'utf8');
    const data = Buffer.isBuffer(e.data) ? e.data : Buffer.from(e.data);
    const comp = zlib.deflateRawSync(data, { level: 9 });
    const crc = crc32(data);
    const lh = Buffer.alloc(30);
    lh.writeUInt32LE(0x04034b50, 0);
    lh.writeUInt16LE(20, 4);
    lh.writeUInt16LE(0x0800, 6); // UTF-8 names
    lh.writeUInt16LE(8, 8); // deflate
    lh.writeUInt16LE(0, 10); // fixed DOS time
    lh.writeUInt16LE(0x0021, 12); // fixed DOS date 1980-01-01
    lh.writeUInt32LE(crc, 14);
    lh.writeUInt32LE(comp.length, 18);
    lh.writeUInt32LE(data.length, 22);
    lh.writeUInt16LE(nameBuf.length, 26);
    lh.writeUInt16LE(0, 28);
    locals.push(lh, nameBuf, comp);
    const ch = Buffer.alloc(46);
    ch.writeUInt32LE(0x02014b50, 0);
    ch.writeUInt16LE(20, 4);
    ch.writeUInt16LE(20, 6);
    ch.writeUInt16LE(0x0800, 8);
    ch.writeUInt16LE(8, 10);
    ch.writeUInt16LE(0, 12);
    ch.writeUInt16LE(0x0021, 14);
    ch.writeUInt32LE(crc, 16);
    ch.writeUInt32LE(comp.length, 20);
    ch.writeUInt32LE(data.length, 24);
    ch.writeUInt16LE(nameBuf.length, 28);
    ch.writeUInt16LE(0, 30);
    ch.writeUInt16LE(0, 32);
    ch.writeUInt16LE(0, 34);
    ch.writeUInt16LE(0, 36);
    ch.writeUInt32LE(0, 38);
    ch.writeUInt32LE(offset, 42);
    centrals.push(ch, nameBuf);
    offset += lh.length + nameBuf.length + comp.length;
  }
  const central = Buffer.concat(centrals);
  const eocd = Buffer.alloc(22);
  eocd.writeUInt32LE(0x06054b50, 0);
  eocd.writeUInt16LE(0, 4);
  eocd.writeUInt16LE(0, 6);
  eocd.writeUInt16LE(sorted.length, 8);
  eocd.writeUInt16LE(sorted.length, 10);
  eocd.writeUInt32LE(central.length, 12);
  eocd.writeUInt32LE(offset, 16);
  eocd.writeUInt16LE(0, 20);
  return Buffer.concat([...locals, central, eocd]);
}

export function readZipEntries(buf) {
  let eocd = -1;
  for (let i = buf.length - 22; i >= Math.max(0, buf.length - 22 - 65535); i--) {
    if (buf.readUInt32LE(i) === 0x06054b50) {
      eocd = i;
      break;
    }
  }
  if (eocd < 0) throw new PackageError('zip 文件损坏：找不到 EOCD');
  const count = buf.readUInt16LE(eocd + 10);
  const centralSize = buf.readUInt32LE(eocd + 12);
  const centralOffset = buf.readUInt32LE(eocd + 16);
  if (count === 0xffff || centralOffset === 0xffffffff) throw new PackageError('不支持 zip64');
  const entries = [];
  let p = centralOffset;
  for (let i = 0; i < count; i++) {
    if (buf.readUInt32LE(p) !== 0x02014b50) throw new PackageError('zip 中央目录损坏');
    const method = buf.readUInt16LE(p + 10);
    const crc = buf.readUInt32LE(p + 16);
    const compSize = buf.readUInt32LE(p + 20);
    const size = buf.readUInt32LE(p + 24);
    const nameLen = buf.readUInt16LE(p + 28);
    const extraLen = buf.readUInt16LE(p + 30);
    const commentLen = buf.readUInt16LE(p + 32);
    const localOffset = buf.readUInt32LE(p + 42);
    const name = buf.subarray(p + 46, p + 46 + nameLen).toString('utf8');
    entries.push({ name, method, crc, compSize, size, localOffset });
    p += 46 + nameLen + extraLen + commentLen;
  }
  if (p !== centralOffset + centralSize) throw new PackageError('zip 中央目录长度不一致');
  return entries;
}

export function extractZipEntry(buf, entry) {
  const p = entry.localOffset;
  if (buf.readUInt32LE(p) !== 0x04034b50) throw new PackageError(`zip 本地头损坏：${entry.name}`);
  const nameLen = buf.readUInt16LE(p + 26);
  const extraLen = buf.readUInt16LE(p + 28);
  const start = p + 30 + nameLen + extraLen;
  const comp = buf.subarray(start, start + entry.compSize);
  const data = entry.method === 8 ? zlib.inflateRawSync(comp) : Buffer.from(comp);
  if (data.length !== entry.size || crc32(data) !== entry.crc) {
    throw new PackageError(`zip 条目校验失败：${entry.name}`);
  }
  return data;
}

//--- packaging -----------------------------------------------------------------------------------
function sha256Buf(buf) {
  return crypto.createHash('sha256').update(buf).digest('hex');
}

function sha256File(file) {
  return sha256Buf(fs.readFileSync(file));
}

function clearDir(dir) {
  fs.rmSync(dir, { recursive: true, force: true });
  fs.mkdirSync(dir, { recursive: true });
}

function collectFiles(root) {
  const out = [];
  const walk = (dir) => {
    for (const ent of fs.readdirSync(dir, { withFileTypes: true })) {
      const full = path.join(dir, ent.name);
      if (ent.isDirectory()) walk(full);
      else if (ent.isFile()) out.push(path.relative(root, full).replaceAll('\\', '/'));
    }
  };
  walk(root);
  out.sort();
  return out;
}

function copyChecked(src, dest, expectedSha, expectedSize, label) {
  if (!fs.existsSync(src)) throw new PackageError(`缺少${label}源文件：${src}`);
  const data = fs.readFileSync(src);
  if (expectedSize !== undefined && data.length !== expectedSize) {
    throw new PackageError(`${label}大小不符：${src}（${data.length} != ${expectedSize}）`);
  }
  if (expectedSha !== undefined && sha256Buf(data) !== expectedSha) {
    throw new PackageError(`${label} sha256 不符：${src}`);
  }
  fs.mkdirSync(path.dirname(dest), { recursive: true });
  fs.writeFileSync(dest, data);
  return data.length;
}

function assembleStaging(plan, repoRoot, stageDir, zipName) {
  const bundle = path.join(stageDir, BUNDLE_DIR_NAME);
  const entries = [];
  const binRel = `Netmusic.vst3/Contents/x86_64-win/${PROJECT_NAME}.vst3`;
  const pluginSrc = path.join(repoRoot, 'dist', BUNDLE_DIR_NAME, 'Contents', 'x86_64-win', `${PROJECT_NAME}.vst3`);
  if (!fs.existsSync(pluginSrc)) {
    throw new PackageError(`缺少插件二进制：${pluginSrc}（请先运行 node scripts/build.mjs）`);
  }
  copyChecked(
    pluginSrc,
    path.join(stageDir, ...binRel.split('/')),
    undefined,
    undefined,
    `插件二进制 `,
  );
  entries.push(binRel);
  for (const a of plan.assets) {
    const src = assetSourcePath(repoRoot, a);
    const rel = `Netmusic.vst3/${a.bundleTarget}`;
    copyChecked(src, path.join(stageDir, ...rel.split('/')), a.sha256, a.size, `资产 ${a.name} `);
    entries.push(rel);
  }
  for (const l of plan.licenses) {
    const src = licenseSourcePath(repoRoot, l);
    const rel = `Netmusic.vst3/${LICENSES_DIR_REL}/${l.bundleName}`;
    copyChecked(src, path.join(stageDir, ...rel.split('/')), l.sha256, undefined, `许可文件 ${l.bundleName} `);
    entries.push(rel);
  }
  const install = renderInstall(plan, zipName);
  fs.writeFileSync(path.join(stageDir, 'INSTALL.md'), install);
  entries.push('INSTALL.md');
  entries.sort();
  const staged = collectFiles(stageDir);
  if (JSON.stringify(staged) !== JSON.stringify(entries)) {
    throw new PackageError(`暂存目录内容与白名单不一致：\n  预期 ${entries.join(', ')}\n  实际 ${staged.join(', ')}`);
  }
  for (const e of entries) {
    const reason = forbiddenPathReason(e);
    if (reason) throw new PackageError(`打包白名单包含禁止的路径 ${e}：${reason}`);
  }
  return entries;
}

function writeOutputs(stageDir, plan, outDir, zipName) {
  const entries = collectFiles(stageDir).map((name) => ({
    name,
    data: fs.readFileSync(path.join(stageDir, ...name.split('/'))),
  }));
  const zipBuf = buildZip(entries);
  fs.mkdirSync(outDir, { recursive: true });
  const zipPath = path.join(outDir, zipName);
  const shaPath = `${zipPath}.sha256`;
  fs.writeFileSync(`${zipPath}.tmp`, zipBuf);
  fs.renameSync(`${zipPath}.tmp`, zipPath);
  const hash = sha256Buf(zipBuf);
  fs.writeFileSync(shaPath, `${hash}  ${zipName}\n`);
  return { zipPath, shaPath, hash };
}

function parseKeyValues(text) {
  const out = {};
  for (const line of text.replaceAll('\r', '\n').split('\n')) {
    const idx = line.indexOf('=');
    if (idx > 0) out[line.slice(0, idx).trim()] = line.slice(idx + 1).trim();
  }
  return out;
}

function normalizeDir(p) {
  return p.replaceAll('/', '\\').replace(/\\+$/, '').toLowerCase();
}

function extractZipWithSystem(zipPath, destDir) {
  fs.mkdirSync(destDir, { recursive: true });
  const tar = spawnSync('tar.exe', ['-xf', zipPath, '-C', destDir], { encoding: 'utf8' });
  if (tar.status === 0) return;
  const ps = spawnSync(
    'powershell.exe',
    ['-NoProfile', '-NonInteractive', '-Command', `Expand-Archive -LiteralPath '${zipPath.replaceAll("'", "''")}' -DestinationPath '${destDir.replaceAll("'", "''")}' -Force`],
    { encoding: 'utf8' },
  );
  if (ps.status !== 0) {
    throw new PackageError(`无法解压校验包：tar.exe (${tar.status}) / Expand-Archive (${ps.status})\n${tar.stderr || ''}${ps.stderr || ''}`);
  }
}

function verifyPackage({ plan, zipPath, shaPath, zipName, repoRoot, probeExe, nettestExe }) {
  const zipBuf = fs.readFileSync(zipPath);
  const hash = sha256Buf(zipBuf);
  const shaText = fs.readFileSync(shaPath, 'utf8').trim();
  if (shaText !== `${hash}  ${zipName}`) {
    throw new PackageError(`.sha256 校验文件与 zip 不一致：\n  文件 ${shaText}\n  实际 ${hash}  ${zipName}`);
  }
  const entries = readZipEntries(zipBuf);
  const names = entries.map((e) => e.name);
  for (const e of entries) {
    assertSafeEntryName(e.name);
    const reason = forbiddenPathReason(e.name);
    if (reason) throw new PackageError(`zip 包含禁止的路径 ${e.name}：${reason}`);
  }
  const topLevel = new Set(names.map((n) => n.split('/')[0]));
  if (topLevel.size !== 2 || !topLevel.has(BUNDLE_DIR_NAME) || !topLevel.has('INSTALL.md')) {
    throw new PackageError(`zip 顶层条目不在白名单内：${[...topLevel].join(', ')}`);
  }
  const expectedEntries = [];
  expectedEntries.push(`Netmusic.vst3/Contents/x86_64-win/${PROJECT_NAME}.vst3`);
  for (const a of plan.assets) expectedEntries.push(`Netmusic.vst3/${a.bundleTarget}`);
  for (const l of plan.licenses) expectedEntries.push(`Netmusic.vst3/${LICENSES_DIR_REL}/${l.bundleName}`);
  expectedEntries.push('INSTALL.md');
  expectedEntries.sort();
  const sortedNames = [...names].sort();
  if (JSON.stringify(sortedNames) !== JSON.stringify(expectedEntries)) {
    throw new PackageError(
      `zip 文件清单与白名单不一致：\n  预期 ${expectedEntries.join(', ')}\n  实际 ${sortedNames.join(', ')}`,
    );
  }

  const extractRoot = fs.mkdtempSync(path.join(os.tmpdir(), 'netmusic-pkg-verify-'));
  try {
    const extractDir = path.join(extractRoot, 'extracted');
    extractZipWithSystem(zipPath, extractDir);
    const extractedFiles = collectFiles(extractDir);
    if (JSON.stringify(extractedFiles) !== JSON.stringify(expectedEntries)) {
      throw new PackageError(`解压文件清单与白名单不一致：${extractedFiles.join(', ')}`);
    }
    const topItems = fs.readdirSync(extractDir).sort();
    if (JSON.stringify(topItems) !== JSON.stringify(['INSTALL.md', BUNDLE_DIR_NAME].sort())) {
      throw new PackageError(`解压顶层条目不在白名单内：${topItems.join(', ')}`);
    }
    const bundleDir = path.join(extractDir, BUNDLE_DIR_NAME);
    const binDir = path.join(bundleDir, 'Contents', 'x86_64-win');
    const pluginExtracted = path.join(binDir, `${PROJECT_NAME}.vst3`);
    const pluginSrc = path.join(repoRoot, 'dist', BUNDLE_DIR_NAME, 'Contents', 'x86_64-win', `${PROJECT_NAME}.vst3`);
    if (!fs.existsSync(pluginExtracted) || sha256File(pluginExtracted) !== sha256File(pluginSrc)) {
      throw new PackageError('解压出的插件二进制与构建产物不一致');
    }
    for (const a of plan.assets) {
      const p = path.join(extractDir, BUNDLE_DIR_NAME, ...a.bundleTarget.split('/'));
      const data = fs.readFileSync(p);
      if (data.length !== a.size || sha256Buf(data) !== a.sha256) {
        throw new PackageError(`解压资产校验失败：${a.name}`);
      }
    }
    const licenseDir = path.join(extractDir, BUNDLE_DIR_NAME, ...LICENSES_DIR_REL.split('/'));
    const actualLicenses = fs.readdirSync(licenseDir).sort();
    const expectedLicenses = plan.licenses.map((l) => l.bundleName).sort();
    if (JSON.stringify(actualLicenses) !== JSON.stringify(expectedLicenses)) {
      throw new PackageError(`解压许可文件与清单不一致：${actualLicenses.join(', ')}`);
    }
    for (const l of plan.licenses) {
      const p = path.join(licenseDir, l.bundleName);
      if (sha256File(p) !== l.sha256) throw new PackageError(`解压许可文件校验失败：${l.bundleName}`);
    }
    const installText = fs.readFileSync(path.join(extractDir, 'INSTALL.md'), 'utf8');
    for (const required of [
      `Netmusic ${plan.version}`,
      '外层 `Netmusic.vst3` 文件夹',
      'plugclass',
      'MUSIC_U',
      '8821',
      'SmartScreen',
      '未声明开源许可证',
    ]) {
      if (!installText.includes(required)) {
        throw new PackageError(`INSTALL.md 缺少必需说明：${required}`);
      }
    }
    if (plan.mode === 'non-commercial-research') {
      if (!installText.includes('仅限非商业研究')) throw new PackageError('INSTALL.md 缺少非商业研究限制声明');
      for (const a of plan.restrictedAssets) {
        if (!installText.includes(a.name)) throw new PackageError(`INSTALL.md 未列出受限资产 ${a.name}`);
      }
    }
    // Scan packaged text files for leaked cookie values (MUSIC_U=<long token>).
    for (const rel of extractedFiles) {
      const data = fs.readFileSync(path.join(extractDir, ...rel.split('/')));
      if (data.length <= 2 * 1024 * 1024 && !data.includes(0)) {
        if (/MUSIC_U=[A-Za-z0-9%+/=_-]{16,}/.test(data.toString('utf8'))) {
          throw new PackageError(`解压文件疑似包含登录态 Cookie 明文：${rel}`);
        }
      }
    }

    // Smoke-test the extracted module with the repo probe.exe.
    if (!fs.existsSync(probeExe)) throw new PackageError(`缺少冒烟宿主 ${probeExe}（请先运行 node scripts/build.mjs）`);
    const probe = spawnSync(probeExe, [pluginExtracted], { encoding: 'utf8' });
    const probeOut = `${probe.stdout || ''}${probe.stderr || ''}`;
    if (probe.status !== 0) {
      throw new PackageError(`对解压出的插件运行 probe 失败（exit ${probe.status}）：\n${probeOut}`);
    }
    const expectedLoad = normalizeDir(pluginExtracted);
    const loadLine = probeOut.split(/\r?\n/).find((l) => l.includes('[probe] loading ')) || '';
    if (normalizeDir(loadLine) !== `[probe] loading ${expectedLoad}`) {
      throw new PackageError(`probe 未加载解压目录中的模块：${loadLine}`);
    }
    if (!probeOut.includes(`FileVersion="${plan.version}"`) || !probeOut.includes(`ProductVersion="${plan.version}"`)) {
      throw new PackageError('probe 未确认 VERSIONINFO 版本与 VERSION 一致');
    }

    // Runtime data dir derivation for the extracted bundle (plant a stray AGENTS.md in the parent).
    if (!fs.existsSync(nettestExe)) throw new PackageError(`缺少后端测试宿主 ${nettestExe}（请先运行 node scripts/build.mjs）`);
    fs.writeFileSync(path.join(extractDir, 'AGENTS.md'), 'stray marker for data-dir test\n');
    const localAppData = process.env.LOCALAPPDATA || '';
    if (!localAppData) throw new PackageError('环境变量 LOCALAPPDATA 缺失，无法验证数据目录');
    const expectedDataDir = path.join(localAppData, 'NetmusicVST');
    const cleanEnv = { ...process.env };
    delete cleanEnv.NETMUSIC_DATA_DIR;
    const paths = spawnSync(nettestExe, ['paths', '--module-dir', binDir], { encoding: 'utf8', env: cleanEnv });
    const kv = parseKeyValues(paths.stdout || '');
    if (paths.status !== 0 || kv.fallback !== 'true' || kv.mode !== 'installed' || kv.repoRoot !== '') {
      throw new PackageError(`解压目录的数据目录推导未按安装规则处理：\n${paths.stdout || ''}${paths.stderr || ''}`);
    }
    if (normalizeDir(kv.localAppData) !== normalizeDir(expectedDataDir) || normalizeDir(kv.defaultDataDir) !== normalizeDir(expectedDataDir)) {
      throw new PackageError(`解压目录默认数据目录不是 %LOCALAPPDATA%\\NetmusicVST：${kv.defaultDataDir}`);
    }
    if (normalizeDir(kv.defaultDataDir).startsWith(normalizeDir(extractDir))) {
      throw new PackageError('解压目录默认数据目录错误地指向了解压目录');
    }
    const overrideDir = path.join(extractRoot, 'override-data');
    const pathsOverride = spawnSync(nettestExe, ['paths', '--module-dir', binDir], {
      encoding: 'utf8',
      env: { ...cleanEnv, NETMUSIC_DATA_DIR: overrideDir },
    });
    const kvOverride = parseKeyValues(pathsOverride.stdout || '');
    if (pathsOverride.status !== 0 || normalizeDir(kvOverride.dataDir) !== normalizeDir(overrideDir)) {
      throw new PackageError('NETMUSIC_DATA_DIR 覆盖在分发路径下未生效');
    }
    fs.rmSync(path.join(extractDir, 'AGENTS.md'), { force: true });
    const afterFiles = collectFiles(extractDir);
    if (JSON.stringify(afterFiles) !== JSON.stringify(expectedEntries)) {
      throw new PackageError('解压目录在验证过程中被写入了额外文件');
    }
  } finally {
    fs.rmSync(extractRoot, { recursive: true, force: true });
  }
}

function runBuild(repoRoot) {
  const res = spawnSync(process.execPath, [path.join(repoRoot, 'scripts', 'build.mjs')], {
    cwd: repoRoot,
    stdio: 'inherit',
  });
  if (res.status !== 0) throw new PackageError(`构建失败（node scripts/build.mjs exit ${res.status}）`);
}

async function main() {
  const argv = process.argv.slice(2);
  const flag = (name, def = null) => {
    const i = argv.indexOf(name);
    return i >= 0 && i + 1 < argv.length ? argv[i + 1] : def;
  };
  if (argv.includes('--self-test')) {
    return runSelfTest();
  }
  const repoRoot = path.resolve(flag('--repo-root', defaultRepo));
  const mode = flag('--mode', 'public');
  const skipBuild = argv.includes('--skip-build');
  const manifestFile = flag('--manifest', null);
  const version = loadVersion(repoRoot);
  const outDir = path.resolve(flag('--out-dir', path.join(repoRoot, 'dist', 'release')));
  const stageDir = path.resolve(flag('--stage-dir', path.join(repoRoot, 'build', 'release-staging')));

  if (argv.includes('--release-notes')) {
    const manifest = loadManifest(repoRoot, manifestFile);
    const plan = planPackage({ manifest, mode, version: version.version });
    process.stdout.write(renderReleaseNotes(plan, zipNameFor(plan)));
    return;
  }

  const probeExe = path.join(repoRoot, 'build', 'probe.exe');
  const nettestExe = path.join(repoRoot, 'build', 'nettest.exe');
  let outputs = null;
  let stageCleared = false;
  try {
    // Always start from a freshly emptied staging directory (removes any stale restricted files).
    clearDir(stageDir);
    stageCleared = true;
    const manifest = loadManifest(repoRoot, manifestFile);
    const plan = planPackage({ manifest, mode, version: version.version });
    const zipName = zipNameFor(plan);
    console.log(`[package] ${PROJECT_NAME} ${plan.version} mode=${plan.mode} -> ${zipName}`);
    for (const a of plan.assets) console.log(`[package] asset ${a.name} (${redistributionText(a.redistribution)})`);
    if (!skipBuild) runBuild(repoRoot);
    assembleStaging(plan, repoRoot, stageDir, zipName);
    outputs = writeOutputs(stageDir, plan, outDir, zipName);
    verifyPackage({
      plan,
      zipPath: outputs.zipPath,
      shaPath: outputs.shaPath,
      zipName,
      repoRoot,
      probeExe,
      nettestExe,
    });
    console.log(`[package] ok ${path.relative(repoRoot, outputs.zipPath).replaceAll('\\', '/')}`);
    console.log(`[package] sha256 ${outputs.hash}`);
    console.log(`[package] verified: zip listing, extracted whitelist/hashes/licenses, probe on extracted module, installed data-dir rules`);
  } catch (err) {
    if (outputs) {
      for (const p of [outputs.zipPath, outputs.shaPath, `${outputs.zipPath}.tmp`]) {
        try {
          fs.rmSync(p, { force: true });
        } catch {
          /* best effort */
        }
      }
      console.error('[package] 已清理校验失败的产物');
    }
    throw err;
  } finally {
    if (stageCleared) fs.rmSync(stageDir, { recursive: true, force: true });
  }
}

//--- self-test -----------------------------------------------------------------------------------
function runSelfTest() {
  let checks = 0;
  const ok = (cond, msg) => {
    if (!cond) throw new Error(`self-test assertion failed: ${msg}`);
    checks++;
    console.log(`ok - ${msg}`);
  };
  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'netmusic-pkg-selftest-'));
  try {
    const parsed = loadVersion(defaultRepo);
    ok(/^\d+\.\d+\.\d+$/.test(parsed.version), 'VERSION parses as major.minor.patch');
    ok(releaseBaseName(parsed, 'public') === `${PROJECT_NAME}-${parsed.version}-win-x64`, 'public zip base name');
    ok(
      releaseBaseName(parsed, 'non-commercial-research') === `${PROJECT_NAME}-${parsed.version}-win-x64-non-commercial-research`,
      'non-commercial zip base name carries the restriction suffix',
    );

    // synthetic manifests
    const allowedLicense = {
      bundleName: 'common-LICENSE.txt',
      toolchainPath: 'licenses/common-LICENSE.txt',
      sha256: sha256Buf(Buffer.from('common license')),
      licenseLabel: 'Common MIT',
      nonCommercialOnly: false,
    };
    const restrictedLicense = {
      bundleName: 'restricted-LICENSE.txt',
      toolchainPath: 'licenses/restricted-LICENSE.txt',
      sha256: sha256Buf(Buffer.from('restricted license')),
      licenseLabel: 'Restricted Weights',
      nonCommercialOnly: true,
    };
    const allowedAsset = {
      id: 'runtime-x',
      name: 'fake-runtime.bin',
      source: 'runtime/fake-runtime.bin',
      sha256: sha256Buf(Buffer.from('runtime bytes')),
      size: Buffer.byteLength('runtime bytes'),
      bundleTarget: 'Contents/x86_64-win/fake-runtime.bin',
      redistribution: 'allowed',
      commercialUse: true,
      licenseLabel: 'MIT',
      licenseFiles: ['common-LICENSE.txt'],
    };
    const restrictedAsset = {
      id: 'model-r',
      name: 'fake-restricted.onnx',
      source: 'models/fake-restricted.onnx',
      sha256: sha256Buf(Buffer.from('restricted weights')),
      size: Buffer.byteLength('restricted weights'),
      bundleTarget: 'Contents/Resources/fake-restricted.onnx',
      redistribution: 'non-commercial-research',
      commercialUse: false,
      licenseLabel: 'Non-commercial research only',
      licenseFiles: ['restricted-LICENSE.txt'],
    };
    const forbiddenAsset = { ...restrictedAsset, id: 'model-f', name: 'forbidden.onnx', redistribution: 'forbidden' };
    const manifestPublic = { runtimeAssets: [allowedAsset], modelAssets: [], licenseFiles: [allowedLicense] };
    const manifestRestricted = {
      runtimeAssets: [allowedAsset],
      modelAssets: [restrictedAsset],
      licenseFiles: [allowedLicense, restrictedLicense],
    };
    const manifestForbidden = {
      runtimeAssets: [allowedAsset],
      modelAssets: [restrictedAsset, forbiddenAsset],
      licenseFiles: [allowedLicense, restrictedLicense],
    };
    const version = parsed.version;

    let publicRefusal = '';
    try {
      planPackage({ manifest: manifestRestricted, mode: 'public', version });
    } catch (err) {
      publicRefusal = err.message;
    }
    ok(
      publicRefusal.includes('公开 Release 打包已拒绝') && publicRefusal.includes('fake-restricted.onnx'),
      'public plan refuses a manifest with non-commercial research weights (Chinese reason)',
    );
    let forbiddenRefusal = '';
    try {
      planPackage({ manifest: manifestForbidden, mode: 'non-commercial-research', version });
    } catch (err) {
      forbiddenRefusal = err.message;
    }
    ok(forbiddenRefusal.includes('禁止再分发') && forbiddenRefusal.includes('forbidden.onnx'), 'forbidden weights are rejected in every mode');
    let noResearchRefusal = '';
    try {
      planPackage({ manifest: manifestPublic, mode: 'non-commercial-research', version });
    } catch (err) {
      noResearchRefusal = err.message;
    }
    ok(noResearchRefusal.includes('没有仅限非商业研究的资产'), 'research mode requires a research-only asset');
    const publicPlan = planPackage({ manifest: manifestPublic, mode: 'public', version });
    const researchPlan = planPackage({ manifest: manifestRestricted, mode: 'non-commercial-research', version });
    ok(
      publicPlan.assets.length === 1 && publicPlan.licenses.some((l) => l.bundleName === 'common-LICENSE.txt') &&
        !publicPlan.licenses.some((l) => l.bundleName === 'restricted-LICENSE.txt'),
      'public plan includes only allowed assets and non-restricted licenses',
    );
    ok(
      researchPlan.assets.length === 2 &&
        researchPlan.licenses.some((l) => l.bundleName === 'restricted-LICENSE.txt') &&
        researchPlan.restrictedAssets.length === 1,
      'research plan includes restricted assets and their licenses',
    );
    ok(modeNotice(publicPlan) === '', 'public install/release notice has no restriction banner');
    ok(
      modeNotice(researchPlan).includes('仅限非商业研究用途') && modeNotice(researchPlan).includes('fake-restricted.onnx'),
      'research notice banner names the restriction and restricted assets',
    );
    const installResearch = renderInstall(researchPlan, 'x.zip');
    ok(
      installResearch.includes('仅限非商业研究用途') && installResearch.includes('外层 `Netmusic.vst3` 文件夹') &&
        installResearch.includes('plugclass') && installResearch.includes('MUSIC_U') && installResearch.includes('8821') &&
        installResearch.includes('SmartScreen') && installResearch.includes('未声明开源许可证'),
      'install notes contain required sections and the research restriction banner',
    );
    const releaseResearch = renderReleaseNotes(researchPlan, 'x.zip');
    ok(
      releaseResearch.includes('仅限非商业研究用途') && releaseResearch.includes('fake-restricted.onnx') &&
        releaseResearch.includes('x.zip'),
      'release notes carry restriction banner and asset name in research mode',
    );
    ok(!renderReleaseNotes(publicPlan, 'y.zip').includes('仅限非商业研究用途'), 'public release notes have no research banner');

    // zip writer determinism + listing/extraction round trip
    const zipEntries = [
      { name: 'Netmusic.vst3/Contents/Resources/licenses/common-LICENSE.txt', data: Buffer.from('common license') },
      { name: 'INSTALL.md', data: Buffer.from('# 说明\n中文内容\n') },
    ];
    const z1 = buildZip(zipEntries);
    const z2 = buildZip([...zipEntries].reverse());
    ok(z1.equals(z2), 'zip output is byte-deterministic regardless of input order');
    const listed = readZipEntries(z1);
    ok(
      listed.length === 2 && listed[0].name === 'INSTALL.md' && listed[1].name.startsWith('Netmusic.vst3/'),
      'zip names use forward slashes and are sorted',
    );
    ok(extractZipEntry(z1, listed[0]).toString('utf8') === '# 说明\n中文内容\n', 'zip entries round-trip UTF-8 content');
    ok(forbiddenPathReason('Netmusic.vst3/config.json') && forbiddenPathReason('Netmusic.vst3/a.analysis.txt') &&
      forbiddenPathReason('probe.exe') && !forbiddenPathReason('Netmusic.vst3/Contents/Resources/keynet.onnx'),
      'forbidden path scanner catches config/cache/sidecar/test-exe entries');

    // check-release-tag script
    const goodTag = spawnSync(process.execPath, [path.join(scriptDir, 'check-release-tag.mjs'), `v${version}`], { encoding: 'utf8' });
    ok(goodTag.status === 0, 'check-release-tag accepts v<VERSION>');
    const badTag = spawnSync(process.execPath, [path.join(scriptDir, 'check-release-tag.mjs'), 'v9.9.9'], { encoding: 'utf8' });
    ok(badTag.status !== 0 && badTag.stderr.includes('不一致'), 'check-release-tag rejects a mismatched tag with a Chinese error');

    // CLI integration with a temporary repo: refusal residue test + research package end-to-end.
    const realPlugin = path.join(defaultRepo, 'dist', BUNDLE_DIR_NAME, 'Contents', 'x86_64-win', `${PROJECT_NAME}.vst3`);
    const realProbe = path.join(defaultRepo, 'build', 'probe.exe');
    const realNettest = path.join(defaultRepo, 'build', 'nettest.exe');
    if (!fs.existsSync(realPlugin) || !fs.existsSync(realProbe) || !fs.existsSync(realNettest)) {
      throw new Error('package self-test 需要先构建：缺少 dist/Netmusic.vst3 或 build/{probe,nettest}.exe，请先运行 node scripts/build.mjs');
    }
    const tmpRepo = path.join(tmp, 'repo');
    fs.mkdirSync(path.join(tmpRepo, 'dist', BUNDLE_DIR_NAME, 'Contents', 'x86_64-win'), { recursive: true });
    fs.mkdirSync(path.join(tmpRepo, 'build'), { recursive: true });
    fs.mkdirSync(path.join(tmpRepo, '.toolchain', 'runtime'), { recursive: true });
    fs.mkdirSync(path.join(tmpRepo, '.toolchain', 'models'), { recursive: true });
    fs.mkdirSync(path.join(tmpRepo, '.toolchain', 'licenses'), { recursive: true });
    fs.copyFileSync(path.join(defaultRepo, 'VERSION'), path.join(tmpRepo, 'VERSION'));
    fs.copyFileSync(realPlugin, path.join(tmpRepo, 'dist', BUNDLE_DIR_NAME, 'Contents', 'x86_64-win', `${PROJECT_NAME}.vst3`));
    fs.copyFileSync(realProbe, path.join(tmpRepo, 'build', 'probe.exe'));
    fs.copyFileSync(realNettest, path.join(tmpRepo, 'build', 'nettest.exe'));
    fs.writeFileSync(path.join(tmpRepo, '.toolchain', 'runtime', 'fake-runtime.bin'), 'runtime bytes');
    fs.writeFileSync(path.join(tmpRepo, '.toolchain', 'models', 'fake-restricted.onnx'), 'restricted weights');
    fs.writeFileSync(path.join(tmpRepo, '.toolchain', 'licenses', 'common-LICENSE.txt'), 'common license');
    fs.writeFileSync(path.join(tmpRepo, '.toolchain', 'licenses', 'restricted-LICENSE.txt'), 'restricted license');
    const manifestPath = path.join(tmp, 'manifest.json');
    fs.writeFileSync(manifestPath, JSON.stringify(manifestRestricted, null, 1));
    const cli = path.join(scriptDir, 'package-release.mjs');
    const stageDir = path.join(tmp, 'stage');
    const outDir = path.join(tmp, 'out');
    fs.mkdirSync(stageDir, { recursive: true });
    fs.writeFileSync(path.join(stageDir, 'fake-restricted.onnx'), 'stale restricted copy');
    const refuse = spawnSync(
      process.execPath,
      [cli, '--repo-root', tmpRepo, '--manifest', manifestPath, '--mode', 'public', '--skip-build', '--out-dir', outDir, '--stage-dir', stageDir],
      { encoding: 'utf8' },
    );
    const refuseOut = `${refuse.stdout || ''}${refuse.stderr || ''}`;
    ok(refuse.status !== 0 && refuseOut.includes('公开 Release 打包已拒绝') && refuseOut.includes('fake-restricted.onnx'), 'CLI refuses public packaging of a restricted manifest with a Chinese error');
    ok(!fs.existsSync(stageDir) && (!fs.existsSync(outDir) || fs.readdirSync(outDir).length === 0), 'refused packaging leaves no staging or output residue');
    const researchOut = path.join(tmp, 'out-research');
    const researchStage = path.join(tmp, 'stage-research');
    const publish = spawnSync(
      process.execPath,
      [cli, '--repo-root', tmpRepo, '--manifest', manifestPath, '--mode', 'non-commercial-research', '--skip-build', '--out-dir', researchOut, '--stage-dir', researchStage],
      { encoding: 'utf8' },
    );
    const publishOut = `${publish.stdout || ''}${publish.stderr || ''}`;
    ok(publish.status === 0 && publishOut.includes('verified'), `CLI produces and verifies a non-commercial research package (${(publishOut.trim().split('\n').pop() || '').trim()})`);
    const researchZip = path.join(researchOut, `${releaseBaseName(parsed, 'non-commercial-research')}.zip`);
    ok(fs.existsSync(researchZip) && fs.existsSync(`${researchZip}.sha256`), 'research zip and .sha256 exist with the restriction suffix');
    ok(!fs.existsSync(researchStage), 'staging directory is removed after packaging');
    const zipBuf = fs.readFileSync(researchZip);
    const researchEntries = readZipEntries(zipBuf);
    const entryNames = researchEntries.map((e) => e.name);
    ok(
      entryNames.includes('Netmusic.vst3/Contents/Resources/fake-restricted.onnx') &&
        entryNames.includes('Netmusic.vst3/Contents/Resources/licenses/restricted-LICENSE.txt') &&
        entryNames.includes('INSTALL.md'),
      'research zip contains the restricted asset, its license and INSTALL.md',
    );
    const installEntry = researchEntries.find((e) => e.name === 'INSTALL.md');
    const installText = extractZipEntry(zipBuf, installEntry).toString('utf8');
    ok(installText.includes('仅限非商业研究用途') && installText.includes('fake-restricted.onnx'), 'packaged INSTALL.md carries the restriction banner');
    const notes = spawnSync(
      process.execPath,
      [cli, '--repo-root', tmpRepo, '--manifest', manifestPath, '--mode', 'non-commercial-research', '--release-notes'],
      { encoding: 'utf8' },
    );
    ok(notes.status === 0 && notes.stdout.includes('仅限非商业研究用途') && notes.stdout.includes('fake-restricted.onnx'), '--release-notes carries the restriction banner');
    const shaText = fs.readFileSync(`${researchZip}.sha256`, 'utf8').trim();
    ok(shaText === `${sha256Buf(zipBuf)}  ${path.basename(researchZip)}`, '.sha256 matches the zip with standard format');

    console.log(`PACKAGE SELF-TEST OK (${checks} assertions, offline)`);
  } finally {
    fs.rmSync(tmp, { recursive: true, force: true });
  }
}

//--- entry ---------------------------------------------------------------------------------------
const invokedPath = process.argv[1] ? path.resolve(process.argv[1]) : '';
const thisPath = path.resolve(fileURLToPath(import.meta.url));
const isMain = process.platform === 'win32' ? invokedPath.toLowerCase() === thisPath.toLowerCase() : invokedPath === thisPath;

if (isMain) {
  try {
    await main();
  } catch (err) {
    if (err instanceof PackageError) {
      console.error(`[package] FAILED: ${err.message}`);
    } else {
      console.error(`[package] FAILED: ${err && err.stack ? err.stack : err}`);
    }
    process.exit(1);
  }
}
