#!/usr/bin/env node
// Packages a distributable Netmusic VST3 release installer (*-setup.exe) from the single asset
// manifest (scripts/bundle-assets.mjs) and the repo version source (VERSION):
//   node scripts/package-release.mjs [--mode public|non-commercial-research]
//        [--skip-build] [--repo-root <dir>] [--out-dir <dir>] [--stage-dir <dir>]
//        [--manifest <file.json>] [--stub-exe <setup-stub.exe>] [--skip-setup-build]
//        [--release-notes] [--self-test]
//
// - Refuses (nonzero, Chinese reason) when the manifest contains weights whose redistribution is
//   not 'allowed' for a public package, or 'forbidden' for any package, and clears the staging
//   directory so no restricted file can be left behind.
// - Stages the install layout into a freshly emptied directory by whitelist (plugin + runtime
//   assets + models under model\ + licenses + INSTALL.md), packs it with the native setup stub
//   (tools/setup/setup.cpp via scripts/build-setup.mjs) into a deterministic *-setup.exe, writes
//   <setup>.sha256, then re-reads the container (independent Node parser), runs setup --verify,
//   installs silently into a temporary directory whose path contains Chinese and spaces, and
//   verifies the installed tree (hashes, model\ placement + real inference, probe smoke test,
//   data-dir derivation, tamper rejection, uninstall safety).
import { spawnSync } from 'node:child_process';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import {
  BUNDLE_DIR_NAME,
  LICENSES_DIR_REL,
  LICENSE_FILES,
  MODEL_ASSETS,
  RUNTIME_ASSETS,
  selectLicensesForAssets,
} from './bundle-assets.mjs';
import { loadVersion, PROJECT_NAME, releaseBaseName } from './version.mjs';

const scriptDir = path.dirname(fileURLToPath(import.meta.url));
const defaultRepo = path.resolve(scriptDir, '..');

export class PackageError extends Error {}

const MODES = ['public', 'non-commercial-research'];

// Setup container limits (buf is stub + payload + 56-byte footer).
const SETUP_PAYLOAD_MAGIC = 'NMSETUP1';
const SETUP_FOOTER_MAGIC = 'NMEND001';
const SETUP_FOOTER_SIZE = 56;
const SETUP_FORMAT_VERSION = 1;
const MAX_ENTRIES = 4096;
const MAX_ENTRY_SIZE = 256 * 1024 * 1024;
const MAX_TOTAL_SIZE = 512 * 1024 * 1024;
const MAX_PATH_BYTES = 4096;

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
    if (a.bundleTarget.includes('..') || a.bundleTarget.startsWith('/') || a.bundleTarget.includes('\\\\')) {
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

//--- license gate / plan ---------------------------------------------------------------------------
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
  const runtimeNames = new Set(manifest.runtimeAssets.map((a) => a.name));
  const modelNames = new Set(manifest.modelAssets.map((a) => a.name));
  return {
    mode,
    version,
    assets: activeAssets,
    runtimeAssets: manifest.runtimeAssets,
    modelAssets: manifest.modelAssets,
    activeRuntimeAssets: activeAssets.filter((a) => runtimeNames.has(a.name)),
    activeModelAssets: activeAssets.filter((a) => modelNames.has(a.name)),
    licenses: activeLicenses,
    restrictedAssets: restricted,
  };
}

//--- setup container (independent Node parser, mirrors tools/setup/setup.cpp) ----------------------
function containerFooter(payloadOffset, payloadSize, bodyBuf) {
  const footer = Buffer.alloc(SETUP_FOOTER_SIZE);
  footer.write(SETUP_FOOTER_MAGIC, 0, 'latin1');
  footer.writeBigUInt64LE(BigInt(payloadOffset), 8);
  footer.writeBigUInt64LE(BigInt(payloadSize), 16);
  crypto.createHash('sha256').update(bodyBuf).digest().copy(footer, 24);
  return footer;
}

function readU64At(buf, offset, what, maxValue) {
  if (offset + 8 > buf.length) throw new PackageError(`安装器容器读取 ${what} 越界`);
  const v = buf.readBigUInt64LE(offset);
  if (v > BigInt(Number.MAX_SAFE_INTEGER)) throw new PackageError(`安装器容器 ${what} 超出安全整数范围：${v}`);
  const n = Number(v);
  if (n > maxValue) throw new PackageError(`安装器容器 ${what} 超出上限（${n} > ${maxValue}）`);
  return n;
}

export function parseSetupContainer(buf) {
  if (!Buffer.isBuffer(buf)) throw new PackageError('安装器容器必须是 Buffer');
  const len = buf.length;
  if (len < 8 + SETUP_FOOTER_SIZE) throw new PackageError('安装器文件过短，不是有效的 setup.exe');
  const footerOffset = len - SETUP_FOOTER_SIZE;
  if (buf.subarray(footerOffset, footerOffset + 8).toString('latin1') !== SETUP_FOOTER_MAGIC) {
    throw new PackageError('安装器容器缺少 NMEND001 尾部标记');
  }
  const payloadOffset = readU64At(buf, footerOffset + 8, 'footer.payloadOffset', Number.MAX_SAFE_INTEGER);
  const payloadSize = readU64At(buf, footerOffset + 16, 'footer.payloadSize', Number.MAX_SAFE_INTEGER);
  const contentSha = Buffer.from(buf.subarray(footerOffset + 24, footerOffset + 56));
  if (payloadOffset + payloadSize !== footerOffset) {
    throw new PackageError(
      `安装器容器尾部偏移不一致：payloadOffset(${payloadOffset}) + payloadSize(${payloadSize}) != ${footerOffset}`,
    );
  }
  if (payloadSize < 8 + 12) throw new PackageError(`安装器容器负载过短：${payloadSize}`);
  const actualSha = crypto.createHash('sha256').update(buf.subarray(0, footerOffset)).digest();
  if (!actualSha.equals(contentSha)) {
    throw new PackageError('安装器容器内容 sha256 与尾部记录不一致（文件被修改或损坏）');
  }

  let p = payloadOffset;
  const need = (n, what) => {
    if (!Number.isInteger(n) || n < 0 || p + n > footerOffset) {
      throw new PackageError(`安装器容器在 ${what} 处越界（offset=${p}, need=${n}）`);
    }
  };
  const readU32 = (what) => {
    need(4, what);
    const v = buf.readUInt32LE(p);
    p += 4;
    return v;
  };
  const readString = (what) => {
    const n = readU32(`${what} 长度`);
    if (n === 0 || n > 512) throw new PackageError(`安装器负载的 ${what} 长度非法：${n}`);
    need(n, what);
    const bytes = buf.subarray(p, p + n);
    p += n;
    return bytes.toString('utf8');
  };

  need(8, 'payload magic');
  if (buf.subarray(p, p + 8).toString('latin1') !== SETUP_PAYLOAD_MAGIC) {
    throw new PackageError('安装器容器缺少 NMSETUP1 负载标记');
  }
  p += 8;
  const formatVersion = readU32('formatVersion');
  if (formatVersion !== SETUP_FORMAT_VERSION) {
    throw new PackageError(`不支持的安装器负载格式版本：${formatVersion}`);
  }
  const version = readString('version');
  const mode = readString('mode');
  const entryCount = readU32('entryCount');
  if (entryCount < 1 || entryCount > MAX_ENTRIES) {
    throw new PackageError(`安装器负载条目数非法：${entryCount}`);
  }

  const entries = [];
  let prevNameBuf = null;
  const seenLower = new Set();
  let totalUncompressed = 0;
  let totalCompressed = 0;
  for (let i = 0; i < entryCount; i++) {
    const relPathLen = readU32('relPathLen');
    if (relPathLen === 0 || relPathLen > MAX_PATH_BYTES) {
      throw new PackageError(`安装器条目路径长度非法：${relPathLen}`);
    }
    need(relPathLen, 'relPath');
    const relPathBuf = Buffer.from(buf.subarray(p, p + relPathLen));
    p += relPathLen;
    const relPath = relPathBuf.toString('utf8');
    if (!Buffer.from(relPath, 'utf8').equals(relPathBuf)) {
      throw new PackageError('安装器条目路径不是合法 UTF-8');
    }
    assertSafeEntryName(relPath);
    const reason = forbiddenPathReason(relPath);
    if (reason) throw new PackageError(`安装器包含禁止的路径 ${relPath}：${reason}`);
    if (prevNameBuf !== null && Buffer.compare(prevNameBuf, relPathBuf) >= 0) {
      throw new PackageError(`安装器条目不按字典序递增：${relPath}`);
    }
    prevNameBuf = relPathBuf;
    const lower = relPath.toLowerCase();
    if (seenLower.has(lower)) throw new PackageError(`安装器条目忽略大小写重复：${relPath}`);
    seenLower.add(lower);

    const method = readU32('method');
    if (method !== 0 && method !== 4) {
      throw new PackageError(`安装器条目 ${relPath} 使用了不支持的压缩方法 ${method}`);
    }
    const uncompressedSize = readU64At(buf, p, `条目 ${relPath} 的 uncompressedSize`, MAX_ENTRY_SIZE);
    p += 8;
    const compressedSize = readU64At(buf, p, `条目 ${relPath} 的 compressedSize`, MAX_ENTRY_SIZE);
    p += 8;
    if (method === 0 && compressedSize !== uncompressedSize) {
      throw new PackageError(`安装器未压缩条目 ${relPath} 的大小字段不一致`);
    }
    need(32, 'sha256');
    const sha256 = buf.subarray(p, p + 32).toString('hex');
    p += 32;
    need(compressedSize, `条目 ${relPath} 的 data`);
    const dataOffset = p;
    p += compressedSize;
    totalUncompressed += uncompressedSize;
    totalCompressed += compressedSize;
    if (totalUncompressed > MAX_TOTAL_SIZE || totalCompressed > MAX_TOTAL_SIZE) {
      throw new PackageError('安装器负载总大小超出上限');
    }
    entries.push({ relPath, method, uncompressedSize, compressedSize, sha256, dataOffset });
  }
  if (p !== payloadOffset + payloadSize) {
    throw new PackageError(`安装器负载末尾游标不吻合：cursor=${p} != ${payloadOffset + payloadSize}`);
  }
  return {
    formatVersion,
    version,
    mode,
    entryCount,
    entries,
    payloadOffset,
    payloadSize,
    footerOffset,
    contentSha256: contentSha.toString('hex'),
  };
}

//--- path safety -----------------------------------------------------------------------------------
export function assertSafeEntryName(name) {
  if (typeof name !== 'string' || !name || name.includes('\\') || name.startsWith('/')) {
    throw new PackageError(`条目路径非法：${JSON.stringify(name)}`);
  }
  const segs = name.split('/');
  if (segs.some((s) => s === '' || s === '.' || s === '..')) {
    throw new PackageError(`条目路径非法：${JSON.stringify(name)}`);
  }
}

export const FORBIDDEN_ENTRY_PATTERNS = [
  /(^|\/)(\.runtime|\.git|\.toolchain|\.pi)(\/|$)/i,
  /(^|\/)(config\.json|AGENTS\.md|VERSION|1\.js)(\/|$)/i,
  /(^|\/)(cache|logs)(\/|$)/i,
  /\.(analysis\.txt|meta\.txt|log|pdb|obj|ilk|exp|tmp|part|wav|mp3|flac|mp4|pgm)$/i,
  /(^|\/)(probe|nettest|editortest)\.exe$/i,
];

export const FORBIDDEN_ZIP_PATTERNS = FORBIDDEN_ENTRY_PATTERNS;

export function forbiddenPathReason(entryPath) {
  for (const re of FORBIDDEN_ENTRY_PATTERNS) {
    if (re.test(entryPath)) return `匹配禁止模式 ${re}`;
  }
  return null;
}

//--- install layout --------------------------------------------------------------------------------
// Maps a package plan onto the installed layout under <InstallDir>:
//   Netmusic.vst3\Contents\x86_64-win\Netmusic.vst3   (plugin)
//   Netmusic.vst3\<bundleTarget>                     (runtime assets, e.g. onnxruntime.dll in bin dir)
//   model\<name>                                      (model assets; never Contents\Resources)
//   Netmusic.vst3\Contents\Resources\licenses\<file> (licenses)
//   INSTALL.md
export function planInstallLayout(plan) {
  const entries = [];
  const seen = new Map();
  const add = (entry) => {
    assertSafeEntryName(entry.relPath);
    const reason = forbiddenPathReason(entry.relPath);
    if (reason) throw new PackageError(`安装布局包含禁止的路径 ${entry.relPath}：${reason}`);
    const lower = entry.relPath.toLowerCase();
    const dup = seen.get(lower);
    if (dup !== undefined) throw new PackageError(`安装布局存在重复路径：${entry.relPath} 与 ${dup}`);
    seen.set(lower, entry.relPath);
    entries.push(entry);
  };

  add({ relPath: `${BUNDLE_DIR_NAME}/Contents/x86_64-win/${PROJECT_NAME}.vst3`, kind: 'plugin' });

  let knownBytes = 0;
  for (const a of plan.activeRuntimeAssets || []) {
    if (!Number.isInteger(a.size) || a.size <= 0 || a.size > MAX_ENTRY_SIZE) {
      throw new PackageError(`运行时资产 ${a.name} 大小无效或超出上限`);
    }
    knownBytes += a.size;
    add({ relPath: `${BUNDLE_DIR_NAME}/${a.bundleTarget}`, kind: 'runtime', asset: a });
  }

  const modelNames = new Set();
  for (const a of plan.activeModelAssets || []) {
    if (
      typeof a.name !== 'string' ||
      !a.name ||
      a.name === '.' ||
      a.name === '..' ||
      a.name.includes('/') ||
      a.name.includes('\\') ||
      a.name.includes(':')
    ) {
      throw new PackageError(`模型文件名非法：${JSON.stringify(a.name)}（必须是不含路径分隔符的纯文件名）`);
    }
    const lower = a.name.toLowerCase();
    if (modelNames.has(lower)) throw new PackageError(`模型文件名忽略大小写重复：${a.name}`);
    modelNames.add(lower);
    if (!Number.isInteger(a.size) || a.size <= 0 || a.size > MAX_ENTRY_SIZE) {
      throw new PackageError(`模型资产 ${a.name} 大小无效或超出上限`);
    }
    knownBytes += a.size;
    add({ relPath: `model/${a.name}`, kind: 'model', asset: a });
  }

  for (const l of plan.licenses || []) {
    if (
      typeof l.bundleName !== 'string' ||
      !l.bundleName ||
      l.bundleName === '.' ||
      l.bundleName === '..' ||
      l.bundleName.includes('/') ||
      l.bundleName.includes('\\')
    ) {
      throw new PackageError(`许可文件名非法：${JSON.stringify(l.bundleName)}`);
    }
    add({ relPath: `${BUNDLE_DIR_NAME}/${LICENSES_DIR_REL}/${l.bundleName}`, kind: 'license', license: l });
  }

  if (knownBytes > MAX_TOTAL_SIZE) {
    throw new PackageError(`安装文件总大小超出上限（${knownBytes} > ${MAX_TOTAL_SIZE}）`);
  }
  add({ relPath: 'INSTALL.md', kind: 'install-md' });

  entries.sort((a, b) => (a.relPath < b.relPath ? -1 : a.relPath > b.relPath ? 1 : 0));
  return { entries, paths: entries.map((e) => e.relPath) };
}

//--- text rendering --------------------------------------------------------------------------------
function renderTree(rootLabel, relPaths) {
  const root = { name: rootLabel, children: new Map() };
  for (const rel of relPaths) {
    let node = root;
    for (const seg of rel.split('/')) {
      if (!node.children.has(seg)) node.children.set(seg, { name: seg, children: new Map() });
      node = node.children.get(seg);
    }
  }
  const lines = [`${rootLabel}\\`];
  const walk = (node, prefix) => {
    const kids = [...node.children.values()].sort((a, b) => {
      const ad = a.children.size > 0 ? 0 : 1;
      const bd = b.children.size > 0 ? 0 : 1;
      if (ad !== bd) return ad - bd;
      return a.name < b.name ? -1 : a.name > b.name ? 1 : 0;
    });
    kids.forEach((kid, i) => {
      const last = i === kids.length - 1;
      const isDir = kid.children.size > 0;
      lines.push(`${prefix}${last ? '└─ ' : '├─ '}${kid.name}${isDir ? '\\' : ''}`);
      if (isDir) walk(kid, prefix + (last ? '   ' : '│  '));
    });
  };
  walk(root, '');
  return `\`\`\`text\n${lines.join('\n')}\n\`\`\``;
}

function bundleTreeLines(plan) {
  const layout = planInstallLayout(plan);
  return renderTree('<安装目录>', [...layout.paths, 'uninstall.exe', '.netmusic-install.json']);
}

function licenseTable(plan) {
  const modelSet = new Set(plan.activeModelAssets || []);
  const runtimeSet = new Set(plan.activeRuntimeAssets || []);
  const lines = [
    '| 组件/模型 | 安装后位置（相对 `<安装目录>`） | 许可/再分发 |',
    '|---|---|---|',
  ];
  for (const a of plan.assets) {
    let where;
    if (modelSet.has(a)) where = `model/${a.name}`;
    else if (runtimeSet.has(a)) where = `${BUNDLE_DIR_NAME}/${a.bundleTarget}`;
    else where = `model/${a.name}`;
    lines.push(`| ${a.name} | \`${where}\` | ${a.licenseLabel}（${redistributionText(a.redistribution)}） |`);
  }
  for (const l of plan.licenses) {
    lines.push(
      `| 许可/声明文件 | \`${BUNDLE_DIR_NAME}/${LICENSES_DIR_REL}/${l.bundleName}\` | ${l.licenseLabel || l.bundleName} |`,
    );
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

export function setupNameFor(plan) {
  return `${releaseBaseName({ version: plan.version }, plan.mode)}-setup.exe`;
}

export function substitute(template, vars) {
  let out = template;
  for (const [k, v] of Object.entries(vars)) out = out.replaceAll(`{{${k}}}`, () => String(v));
  return out;
}

function templateVars(plan, setupName, withBundleFiles) {
  const vars = {
    VERSION: plan.version,
    SETUP_NAME: setupName,
    ZIP_NAME: setupName, // legacy placeholder key: templates use {{SETUP_NAME}}
    MODE_NOTICE: modeNotice(plan),
    MODE_EXTRA: modeExtra(plan),
    LICENSE_TABLE: licenseTable(plan),
  };
  if (withBundleFiles) vars.BUNDLE_FILES = bundleTreeLines(plan);
  return vars;
}

export function renderInstall(plan, setupName) {
  const template = fs.readFileSync(path.join(scriptDir, 'release-install-template.md'), 'utf8');
  return substitute(template, templateVars(plan, setupName, true));
}

export function renderReleaseNotes(plan, setupName) {
  const template = fs.readFileSync(path.join(scriptDir, 'release-notes-template.md'), 'utf8');
  return substitute(template, templateVars(plan, setupName, false));
}

//--- packaging ------------------------------------------------------------------------------------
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

function assembleStaging(plan, repoRoot, stageDir, setupName) {
  const layout = planInstallLayout(plan);
  const pluginSrc = path.join(repoRoot, 'dist', BUNDLE_DIR_NAME, 'Contents', 'x86_64-win', `${PROJECT_NAME}.vst3`);
  if (!fs.existsSync(pluginSrc)) {
    throw new PackageError(`缺少插件二进制：${pluginSrc}（请先运行 node scripts/build.mjs）`);
  }
  for (const e of layout.entries) {
    const dest = path.join(stageDir, ...e.relPath.split('/'));
    if (e.kind === 'plugin') {
      copyChecked(pluginSrc, dest, undefined, undefined, '插件二进制 ');
    } else if (e.kind === 'runtime') {
      copyChecked(assetSourcePath(repoRoot, e.asset), dest, e.asset.sha256, e.asset.size, `运行时资产 ${e.asset.name} `);
    } else if (e.kind === 'model') {
      copyChecked(assetSourcePath(repoRoot, e.asset), dest, e.asset.sha256, e.asset.size, `模型资产 ${e.asset.name} `);
    } else if (e.kind === 'license') {
      copyChecked(licenseSourcePath(repoRoot, e.license), dest, e.license.sha256, undefined, `许可文件 ${e.license.bundleName} `);
    } else if (e.kind === 'install-md') {
      fs.mkdirSync(path.dirname(dest), { recursive: true });
      fs.writeFileSync(dest, renderInstall(plan, setupName), 'utf8');
    } else {
      throw new PackageError(`未知的安装布局条目类型：${e.kind}`);
    }
  }
  const staged = collectFiles(stageDir);
  const expected = [...layout.paths].sort();
  if (JSON.stringify(staged) !== JSON.stringify(expected)) {
    throw new PackageError(`暂存目录内容与白名单不一致：\n  预期 ${expected.join(', ')}\n  实际 ${staged.join(', ')}`);
  }
  return layout;
}

function packSetup({ stubPath, stageDir, outDir, setupName, plan }) {
  const staged = collectFiles(stageDir);
  const entries = staged.map((relPath) => {
    const data = fs.readFileSync(path.join(stageDir, ...relPath.split('/')));
    return { path: relPath, size: data.length, sha256: sha256Buf(data) };
  });
  entries.sort((a, b) => Buffer.compare(Buffer.from(a.path, 'utf8'), Buffer.from(b.path, 'utf8')));
  const packJsonDir = fs.mkdtempSync(path.join(os.tmpdir(), 'netmusic-pack-manifest-'));
  const packJsonPath = path.join(packJsonDir, 'pack-manifest.json');
  try {
    fs.writeFileSync(packJsonPath, JSON.stringify({ version: plan.version, mode: plan.mode, entries }, null, 1), 'utf8');
    fs.mkdirSync(outDir, { recursive: true });
    const setupPath = path.join(outDir, setupName);
    const shaPath = `${setupPath}.sha256`;
    try {
      const res = spawnSync(
        stubPath,
        ['--pack', '--input-dir', stageDir, '--manifest', packJsonPath, '--out', setupPath, '--stub', stubPath],
        { encoding: 'utf8', maxBuffer: 16 * 1024 * 1024, env: { ...process.env } },
      );
      if (res.error) throw new PackageError(`无法运行安装器打包器 ${stubPath}：${res.error.message}`);
      const outText = `${res.stdout || ''}${res.stderr || ''}`;
      if (res.status !== 0 || !(res.stdout || '').includes('pack=ok')) {
        throw new PackageError(`安装器打包失败（exit ${res.status}）：\n${outText}`);
      }
      const setupBuf = fs.readFileSync(setupPath);
      const hash = sha256Buf(setupBuf);
      fs.writeFileSync(shaPath, `${hash}  ${setupName}\n`, 'utf8');
      return { setupPath, shaPath, hash };
    } catch (err) {
      for (const p of [setupPath, shaPath, `${setupPath}.tmp`]) {
        try {
          fs.rmSync(p, { force: true });
        } catch {
          /* best effort */
        }
      }
      throw err;
    }
  } finally {
    fs.rmSync(packJsonDir, { recursive: true, force: true });
  }
}

//--- verification ----------------------------------------------------------------------------------
function parseKeyValues(text) {
  const out = {};
  for (const line of text.replaceAll('\r', '\n').split('\n')) {
    const idx = line.indexOf('=');
    if (idx > 0) out[line.slice(0, idx).trim()] = line.slice(idx + 1).trim();
  }
  return out;
}

function normalizeDir(p) {
  return String(p ?? '')
    .replaceAll('/', '\\')
    .replace(/\\+$/, '')
    .toLowerCase();
}

function sleepSync(ms) {
  const sab = new Int32Array(new SharedArrayBuffer(4));
  Atomics.wait(sab, 0, 0, ms);
}

function waitUntil(predicate, timeoutMs, stepMs = 100) {
  const deadline = Date.now() + timeoutMs;
  while (Date.now() < deadline) {
    if (predicate()) return true;
    sleepSync(stepMs);
  }
  return predicate();
}

function expectedInstallFiles(plan, repoRoot, setupName, layout) {
  const map = new Map();
  const pluginSrc = path.join(repoRoot, 'dist', BUNDLE_DIR_NAME, 'Contents', 'x86_64-win', `${PROJECT_NAME}.vst3`);
  if (!fs.existsSync(pluginSrc)) {
    throw new PackageError(`缺少插件二进制：${pluginSrc}（请先运行 node scripts/build.mjs）`);
  }
  const pluginBuf = fs.readFileSync(pluginSrc);
  const installBuf = Buffer.from(renderInstall(plan, setupName), 'utf8');
  for (const e of layout.entries) {
    if (e.kind === 'plugin') {
      map.set(e.relPath, { size: pluginBuf.length, sha256: sha256Buf(pluginBuf) });
    } else if (e.kind === 'runtime' || e.kind === 'model') {
      map.set(e.relPath, { size: e.asset.size, sha256: e.asset.sha256 });
    } else if (e.kind === 'license') {
      const src = licenseSourcePath(repoRoot, e.license);
      if (!fs.existsSync(src)) throw new PackageError(`缺少许可文件源：${src}`);
      const buf = fs.readFileSync(src);
      const sha = sha256Buf(buf);
      if (sha !== e.license.sha256) {
        throw new PackageError(`许可文件 ${e.license.bundleName} 的 sha256 与清单不符`);
      }
      map.set(e.relPath, { size: buf.length, sha256: sha });
    } else if (e.kind === 'install-md') {
      map.set(e.relPath, { size: installBuf.length, sha256: sha256Buf(installBuf) });
    }
  }
  return map;
}

function verifyPackage({ plan, setupPath, shaPath, setupName, repoRoot, probeExe, nettestExe }) {
  const setupBuf = fs.readFileSync(setupPath);
  const setupHash = sha256Buf(setupBuf);
  const shaText = fs.readFileSync(shaPath, 'utf8').trim();
  if (shaText !== `${setupHash}  ${setupName}`) {
    throw new PackageError(
      `.sha256 校验文件与安装包不一致：\n  文件 ${shaText}\n  实际 ${setupHash}  ${setupName}`,
    );
  }

  const layout = planInstallLayout(plan);
  const expected = expectedInstallFiles(plan, repoRoot, setupName, layout);
  const expectedPaths = [...layout.paths].sort();

  // 1) Independent Node parser cross-check of the container written by tools/setup/setup.cpp.
  const container = parseSetupContainer(setupBuf);
  if (container.version !== plan.version) {
    throw new PackageError(`安装器负载版本不符：${container.version} != ${plan.version}`);
  }
  if (container.mode !== plan.mode) {
    throw new PackageError(`安装器负载模式不符：${container.mode} != ${plan.mode}`);
  }
  const containerPaths = container.entries.map((e) => e.relPath).sort();
  if (JSON.stringify(containerPaths) !== JSON.stringify(expectedPaths)) {
    throw new PackageError(
      `安装器负载条目与安装布局不一致：\n  预期 ${expectedPaths.join(', ')}\n  实际 ${containerPaths.join(', ')}`,
    );
  }
  for (const e of container.entries) {
    const exp = expected.get(e.relPath);
    if (!exp) throw new PackageError(`安装器负载含未知条目：${e.relPath}`);
    if (e.uncompressedSize !== exp.size) {
      throw new PackageError(`安装器负载条目大小不符：${e.relPath}（${e.uncompressedSize} != ${exp.size}）`);
    }
    if (e.sha256.toLowerCase() !== exp.sha256.toLowerCase()) {
      throw new PackageError(`安装器负载条目 sha256 不符：${e.relPath}`);
    }
  }

  // 2) C++ self-verify: decompresses every payload entry (XPRESS_HUFF included) and re-checks hashes.
  const selfVerify = spawnSync(setupPath, ['--verify', setupPath], {
    encoding: 'utf8',
    maxBuffer: 16 * 1024 * 1024,
  });
  if (selfVerify.error) throw new PackageError(`无法运行安装器自校验 ${setupPath}：${selfVerify.error.message}`);
  const selfVerifyOut = `${selfVerify.stdout || ''}${selfVerify.stderr || ''}`;
  if (selfVerify.status !== 0 || !(selfVerify.stdout || '').includes('verify=ok')) {
    throw new PackageError(`安装器自校验失败（exit ${selfVerify.status}）：\n${selfVerifyOut}`);
  }

  const verifyRoot = fs.mkdtempSync(path.join(os.tmpdir(), 'netmusic-pkg-verify-'));
  let modelTestExe = null;
  try {
    const baseEnv = { ...process.env };
    for (const k of ['NETMUSIC_DATA_DIR', 'NETMUSIC_MODELS_DIR', 'NETMUSIC_ONNXRUNTIME_DLL', 'NETMUSIC_EDITOR_TEST']) {
      delete baseEnv[k];
    }
    if ('NETMUSIC_MODELS_DIR' in baseEnv || 'NETMUSIC_ONNXRUNTIME_DLL' in baseEnv) {
      throw new PackageError('无法从子进程环境中移除 NETMUSIC_MODELS_DIR / NETMUSIC_ONNXRUNTIME_DLL');
    }
    const dataDir = path.join(verifyRoot, 'data-dir');
    const installEnv = { ...baseEnv, NETMUSIC_DATA_DIR: dataDir };
    const parentDir = path.join(verifyRoot, '自定义 安装 目录');
    const installDir = path.join(parentDir, setupName.replace(/\.exe$/i, ''));
    if (fs.existsSync(installDir)) throw new PackageError(`校验用临时安装目录不应预先存在：${installDir}`);

    // --- silent install into a custom directory whose path contains Chinese and spaces ---
    const inst = spawnSync(setupPath, ['/SILENT', '/DIR=' + installDir], {
      encoding: 'utf8',
      env: installEnv,
      maxBuffer: 16 * 1024 * 1024,
    });
    if (inst.error) throw new PackageError(`无法运行安装器 ${setupPath}：${inst.error.message}`);
    const instOut = `${inst.stdout || ''}${inst.stderr || ''}`;
    if (inst.status !== 0 || !(inst.stdout || '').includes('install=ok')) {
      throw new PackageError(`静默安装到自定义目录失败（exit ${inst.status}）：\n${instOut}`);
    }
    const ikv = parseKeyValues(inst.stdout || '');
    if (normalizeDir(ikv.dir) !== normalizeDir(installDir)) {
      throw new PackageError(`安装器报告的安装目录不符：\n  报告 ${ikv.dir}\n  预期 ${installDir}`);
    }
    const expectedModelDir = path.join(installDir, 'model');
    if (normalizeDir(ikv.modelDir) !== normalizeDir(expectedModelDir)) {
      throw new PackageError(`安装器报告的模型目录不符：\n  报告 ${ikv.modelDir}\n  预期 ${expectedModelDir}`);
    }

    const expectedTop = ['.netmusic-install.json', 'INSTALL.md', BUNDLE_DIR_NAME, 'model', 'uninstall.exe'].sort();
    const actualTop = fs.readdirSync(installDir).sort();
    if (JSON.stringify(actualTop) !== JSON.stringify(expectedTop)) {
      throw new PackageError(
        `安装目录顶层条目不在白名单内：\n  预期 ${expectedTop.join(', ')}\n  实际 ${actualTop.join(', ')}`,
      );
    }

    const expectedInstallAll = [...layout.paths, 'uninstall.exe', '.netmusic-install.json'].sort();
    const checkInstalledTree = (phase) => {
      const files = collectFiles(installDir);
      if (JSON.stringify(files) !== JSON.stringify(expectedInstallAll)) {
        throw new PackageError(
          `${phase}：安装目录文件清单与预期不一致：\n  预期 ${expectedInstallAll.join(', ')}\n  实际 ${files.join(', ')}`,
        );
      }
      for (const rel of layout.paths) {
        const data = fs.readFileSync(path.join(installDir, ...rel.split('/')));
        const exp = expected.get(rel);
        if (data.length !== exp.size || sha256Buf(data) !== exp.sha256) {
          throw new PackageError(`${phase}：已安装文件与源不一致：${rel}`);
        }
      }
      if (sha256Buf(fs.readFileSync(path.join(installDir, 'uninstall.exe'))) !== setupHash) {
        throw new PackageError(`${phase}：uninstall.exe 不是 setup.exe 的完整副本`);
      }
    };
    checkInstalledTree('静默安装后');

    // Models live under <InstallDir>\model only; Contents\Resources only holds licenses.
    const resourcesDir = path.join(installDir, BUNDLE_DIR_NAME, 'Contents', 'Resources');
    const expectedResources = plan.licenses.length > 0 ? ['licenses'] : [];
    const actualResources = fs.existsSync(resourcesDir) ? fs.readdirSync(resourcesDir).sort() : [];
    if (JSON.stringify(actualResources) !== JSON.stringify(expectedResources)) {
      throw new PackageError(
        `安装目录 Contents\\Resources 应只包含 licenses（模型统一在 model\\）：${actualResources.join(', ') || '(空)'}`,
      );
    }
    for (const rel of collectFiles(installDir)) {
      if (/\.onnx$/i.test(rel) && !rel.startsWith('model/')) {
        throw new PackageError(`模型文件未安装到 model\\ 目录：${rel}`);
      }
    }
    const licenseDir = path.join(installDir, BUNDLE_DIR_NAME, ...LICENSES_DIR_REL.split('/'));
    const actualLicenses = fs.existsSync(licenseDir) ? fs.readdirSync(licenseDir).sort() : [];
    const expectedLicenses = plan.licenses.map((l) => l.bundleName).sort();
    if (JSON.stringify(actualLicenses) !== JSON.stringify(expectedLicenses)) {
      throw new PackageError(`安装后的许可文件与清单不一致：${actualLicenses.join(', ')}`);
    }
    for (const l of plan.licenses) {
      if (sha256File(path.join(licenseDir, l.bundleName)) !== l.sha256) {
        throw new PackageError(`安装后的许可文件校验失败：${l.bundleName}`);
      }
    }
    for (const a of plan.activeModelAssets) {
      const data = fs.readFileSync(path.join(installDir, 'model', a.name));
      if (data.length !== a.size || sha256Buf(data) !== a.sha256) {
        throw new PackageError(`模型文件未按固定哈希安装到 model\\${a.name}`);
      }
    }
    for (const a of plan.activeRuntimeAssets) {
      const p = path.join(installDir, BUNDLE_DIR_NAME, ...a.bundleTarget.split('/'));
      if (!fs.existsSync(p)) throw new PackageError(`运行时资产未安装到位：${BUNDLE_DIR_NAME}/${a.bundleTarget}`);
    }
    const binDir = path.join(installDir, BUNDLE_DIR_NAME, 'Contents', 'x86_64-win');
    const pluginInstalled = path.join(binDir, `${PROJECT_NAME}.vst3`);

    // Install manifest .netmusic-install.json
    const metaPath = path.join(installDir, '.netmusic-install.json');
    let meta;
    try {
      meta = JSON.parse(fs.readFileSync(metaPath, 'utf8'));
    } catch (err) {
      throw new PackageError(`无法解析安装清单 .netmusic-install.json：${err.message}`);
    }
    if (meta.createdRoot !== true) throw new PackageError('安装清单 createdRoot 应为 true（安装前目录不存在）');
    if (meta.version !== plan.version) throw new PackageError(`安装清单 version 不符：${meta.version} != ${plan.version}`);
    if (meta.mode !== plan.mode) throw new PackageError(`安装清单 mode 不符：${meta.mode} != ${plan.mode}`);
    if (!Array.isArray(meta.files)) throw new PackageError('安装清单缺少 files 数组');
    const expectedManifestFiles = [...layout.paths, 'uninstall.exe'].sort();
    const actualManifestFiles = [...meta.files].sort();
    if (JSON.stringify(actualManifestFiles) !== JSON.stringify(expectedManifestFiles)) {
      throw new PackageError(
        `安装清单 files 与预期不一致：\n  预期 ${expectedManifestFiles.join(', ')}\n  实际 ${actualManifestFiles.join(', ')}`,
      );
    }

    // Leaked cookie scan over installed text files.
    for (const rel of collectFiles(installDir)) {
      const data = fs.readFileSync(path.join(installDir, ...rel.split('/')));
      if (data.length <= 2 * 1024 * 1024 && !data.includes(0)) {
        if (/MUSIC_U=[A-Za-z0-9%+/=_-]{16,}/.test(data.toString('utf8'))) {
          throw new PackageError(`安装文件疑似包含登录态 Cookie 明文：${rel}`);
        }
      }
    }

    // INSTALL.md content requirements.
    const installText = fs.readFileSync(path.join(installDir, 'INSTALL.md'), 'utf8');
    for (const required of [
      `Netmusic ${plan.version}`,
      '/SILENT',
      '/DIR',
      'plugclass',
      'MUSIC_U',
      '8821',
      'SmartScreen',
      '未声明开源许可证',
      'model\\',
    ]) {
      if (!installText.includes(required)) {
        throw new PackageError(`INSTALL.md 缺少必需说明：${required}`);
      }
    }
    if (!installText.toLowerCase().includes('setup.exe')) {
      throw new PackageError('INSTALL.md 缺少 setup.exe 安装说明');
    }
    if (plan.mode === 'non-commercial-research') {
      if (!installText.includes('仅限非商业研究')) throw new PackageError('INSTALL.md 缺少非商业研究限制声明');
      for (const a of plan.restrictedAssets) {
        if (!installText.includes(a.name)) throw new PackageError(`INSTALL.md 未列出受限资产 ${a.name}`);
      }
    }

    // 3) Smoke-test the installed module with probe.exe (isolated data dir).
    if (!fs.existsSync(probeExe)) {
      throw new PackageError(`缺少冒烟宿主 ${probeExe}（请先运行 node scripts/build.mjs）`);
    }
    const probe = spawnSync(probeExe, [pluginInstalled], { encoding: 'utf8', env: installEnv });
    const probeOut = `${probe.stdout || ''}${probe.stderr || ''}`;
    if (probe.status !== 0) {
      throw new PackageError(`对安装后的插件运行 probe 失败（exit ${probe.status}）：\n${probeOut}`);
    }
    const loadLine = probeOut.split(/\r?\n/).find((l) => l.includes('[probe] loading ')) || '';
    if (normalizeDir(loadLine) !== `[probe] loading ${normalizeDir(pluginInstalled)}`) {
      throw new PackageError(`probe 未加载安装目录中的模块：${loadLine}`);
    }
    if (!probeOut.includes(`FileVersion="${plan.version}"`) || !probeOut.includes(`ProductVersion="${plan.version}"`)) {
      throw new PackageError('probe 未确认 VERSIONINFO 版本与 VERSION 一致');
    }
    checkInstalledTree('probe 冒烟测试后');

    // 4) Runtime data-directory derivation on the installed layout (stray AGENTS.md in ancestors).
    if (!fs.existsSync(nettestExe)) {
      throw new PackageError(`缺少后端测试宿主 ${nettestExe}（请先运行 node scripts/build.mjs）`);
    }
    const strayAgentFiles = [];
    for (const d of [parentDir, verifyRoot]) {
      const f = path.join(d, 'AGENTS.md');
      fs.writeFileSync(f, 'stray marker for data-dir test\n');
      strayAgentFiles.push(f);
    }
    try {
      const localAppData = process.env.LOCALAPPDATA || '';
      if (!localAppData) throw new PackageError('环境变量 LOCALAPPDATA 缺失，无法验证数据目录');
      const expectedDataDir = path.join(localAppData, 'NetmusicVST');
      const paths = spawnSync(nettestExe, ['paths', '--module-dir', binDir], { encoding: 'utf8', env: baseEnv });
      const pkv = parseKeyValues(paths.stdout || '');
      if (paths.status !== 0 || pkv.fallback !== 'true' || pkv.mode !== 'installed' || pkv.repoRoot !== '') {
        throw new PackageError(`安装目录的数据目录推导未按安装规则处理：\n${paths.stdout || ''}${paths.stderr || ''}`);
      }
      if (
        normalizeDir(pkv.localAppData) !== normalizeDir(expectedDataDir) ||
        normalizeDir(pkv.defaultDataDir) !== normalizeDir(expectedDataDir)
      ) {
        throw new PackageError(`安装目录默认数据目录不是 %LOCALAPPDATA%\\NetmusicVST：${pkv.defaultDataDir}`);
      }
      if (normalizeDir(pkv.defaultDataDir).startsWith(normalizeDir(installDir))) {
        throw new PackageError('安装目录默认数据目录错误地指向了安装目录');
      }
      const overrideDir = path.join(verifyRoot, 'override-data');
      const pathsOverride = spawnSync(nettestExe, ['paths', '--module-dir', binDir], {
        encoding: 'utf8',
        env: { ...baseEnv, NETMUSIC_DATA_DIR: overrideDir },
      });
      const kvOverride = parseKeyValues(pathsOverride.stdout || '');
      if (pathsOverride.status !== 0 || normalizeDir(kvOverride.dataDir) !== normalizeDir(overrideDir)) {
        throw new PackageError('NETMUSIC_DATA_DIR 覆盖在安装路径下未生效');
      }
    } finally {
      for (const f of strayAgentFiles) fs.rmSync(f, { force: true });
    }

    // 5) Model resolution + real model inference from <InstallDir>\model\.
    const modelNames = plan.activeModelAssets.map((a) => a.name);
    if (modelNames.length === 0) throw new PackageError('安装布局缺少模型资产，无法验证 model\\ 目录加载');
    modelTestExe = path.join(binDir, 'nettest-modeltest.exe');
    fs.copyFileSync(nettestExe, modelTestExe);
    for (const name of modelNames) {
      const mp = spawnSync(nettestExe, ['modelpath', '--module-dir', binDir, name], {
        encoding: 'utf8',
        env: baseEnv,
      });
      const mkv = parseKeyValues(mp.stdout || '');
      if (mp.status !== 0 || mkv.found !== 'true') {
        throw new PackageError(`模型路径解析失败（应解析到 <安装目录>\\model\\${name}）：\n${mp.stdout || ''}${mp.stderr || ''}`);
      }
    }
    const emptyModelDir = path.join(verifyRoot, 'empty-models');
    fs.mkdirSync(emptyModelDir, { recursive: true });
    const mpExclusive = spawnSync(nettestExe, ['modelpath', '--module-dir', binDir, modelNames[0]], {
      encoding: 'utf8',
      env: { ...baseEnv, NETMUSIC_MODELS_DIR: emptyModelDir },
    });
    const mkvExclusive = parseKeyValues(mpExclusive.stdout || '');
    if (mpExclusive.status !== 0 || mkvExclusive.found !== 'false') {
      throw new PackageError(
        `NETMUSIC_MODELS_DIR 设置后应独占生效（不再回退安装目录 model\\）：\n${mpExclusive.stdout || ''}${mpExclusive.stderr || ''}`,
      );
    }
    const lowerModelNames = new Set(modelNames.map((n) => n.toLowerCase()));
    const hasBothRealModels = lowerModelNames.has('beat_this_small0.onnx') && lowerModelNames.has('keynet.onnx');
    const modelInstallArgs = ['modelinstalltest', '--expect-model-dir', path.join(installDir, 'model')];
    if (hasBothRealModels) {
      const analyzeDir = path.join(verifyRoot, 'model-wav');
      fs.mkdirSync(analyzeDir, { recursive: true });
      modelInstallArgs.push('--analyze-dir', analyzeDir);
    }
    modelInstallArgs.push(...modelNames);
    const mi = spawnSync(modelTestExe, modelInstallArgs, {
      encoding: 'utf8',
      env: { ...baseEnv, NETMUSIC_DATA_DIR: dataDir },
      maxBuffer: 16 * 1024 * 1024,
    });
    if (mi.error) throw new PackageError(`无法运行 modelinstalltest：${mi.error.message}`);
    if (mi.status !== 0 || !(mi.stdout || '').includes('modelinstalltest=ok')) {
      throw new PackageError(`modelinstalltest 失败（exit ${mi.status}）：\n${mi.stdout || ''}${mi.stderr || ''}`);
    }
    fs.rmSync(modelTestExe, { force: true });
    modelTestExe = null;
    checkInstalledTree('模型路径与推理验证后');

    // 6) Tampered installer must be rejected with zero residue.
    const tamperedPath = path.join(verifyRoot, 'tampered-setup.exe');
    const tamperedBuf = Buffer.from(setupBuf);
    const mid = Math.floor(tamperedBuf.length / 2);
    tamperedBuf[mid] ^= 0xff;
    fs.writeFileSync(tamperedPath, tamperedBuf);
    const tamperedDir = path.join(verifyRoot, '不应生成的篡改目录');
    const tamp = spawnSync(tamperedPath, ['/SILENT', '/DIR=' + tamperedDir], {
      encoding: 'utf8',
      env: installEnv,
      maxBuffer: 16 * 1024 * 1024,
    });
    const tampText = `${tamp.stdout || ''}${tamp.stderr || ''}`;
    if (tamp.status === 0) {
      throw new PackageError(`被篡改的安装器不应安装成功：\n${tampText}`);
    }
    if (!/error/i.test(tampText) && !/校验|错误|失败|损坏/.test(tampText)) {
      throw new PackageError(`被篡改的安装器未给出错误说明（exit ${tamp.status}）：\n${tampText}`);
    }
    const tampLeft = fs.existsSync(tamperedDir) ? collectFiles(tamperedDir) : [];
    if (tampLeft.length > 0) {
      throw new PackageError(`被篡改的安装器留下了半截文件：${tampLeft.join(', ')}`);
    }
    fs.rmSync(tamperedDir, { recursive: true, force: true });
    for (const rel of collectFiles(verifyRoot)) {
      if (/\.netmusic-setup-[^/]*\.tmp$/i.test(path.basename(rel))) {
        throw new PackageError(`安装/失败流程残留临时文件：${rel}`);
      }
    }
    fs.rmSync(tamperedPath, { force: true });

    // 7) Uninstall safety (external setup.exe /UNINSTALL): keeps user files, removes only manifest files.
    const userKeep = path.join(installDir, 'user-keep.txt');
    const userExtra = path.join(installDir, 'model', 'user-extra.txt');
    fs.writeFileSync(userKeep, 'user file that uninstall must keep\n', 'utf8');
    fs.writeFileSync(userExtra, 'user model extra file that uninstall must keep\n', 'utf8');
    const un1 = spawnSync(setupPath, ['/UNINSTALL', '/SILENT', '/DIR=' + installDir], {
      encoding: 'utf8',
      env: installEnv,
      maxBuffer: 16 * 1024 * 1024,
    });
    const un1Out = `${un1.stdout || ''}${un1.stderr || ''}`;
    if (un1.status !== 0 || !(un1.stdout || '').includes('uninstall=ok')) {
      throw new PackageError(`静默卸载失败（exit ${un1.status}）：\n${un1Out}`);
    }
    for (const rel of [...layout.paths, 'uninstall.exe', '.netmusic-install.json']) {
      if (fs.existsSync(path.join(installDir, ...rel.split('/')))) {
        throw new PackageError(`卸载后仍残留清单内文件：${rel}`);
      }
    }
    if (!fs.existsSync(userKeep) || !fs.existsSync(userExtra)) {
      throw new PackageError('卸载错误删除了用户额外文件');
    }
    if (!fs.existsSync(installDir)) throw new PackageError('卸载删除了仍含用户文件的自定义安装根目录');
    if (!fs.existsSync(path.join(installDir, 'model'))) {
      throw new PackageError('卸载删除了仍含用户文件的 model 目录');
    }
    fs.rmSync(userKeep, { force: true });
    fs.rmSync(userExtra, { force: true });
    fs.rmSync(installDir, { recursive: true, force: true });

    // 8) Second install + uninstall.exe /SILENT self-delete path (createdRoot=true removes the root).
    const installDir2 = path.join(verifyRoot, '二次安装 目录');
    if (fs.existsSync(installDir2)) throw new PackageError(`二次安装目录不应预先存在：${installDir2}`);
    const inst2 = spawnSync(setupPath, ['/SILENT', '/DIR=' + installDir2], {
      encoding: 'utf8',
      env: installEnv,
      maxBuffer: 16 * 1024 * 1024,
    });
    const inst2Out = `${inst2.stdout || ''}${inst2.stderr || ''}`;
    if (inst2.status !== 0 || !(inst2.stdout || '').includes('install=ok')) {
      throw new PackageError(`二次静默安装失败（exit ${inst2.status}）：\n${inst2Out}`);
    }
    const uninstaller2 = path.join(installDir2, 'uninstall.exe');
    if (!fs.existsSync(uninstaller2)) throw new PackageError('二次安装缺少 uninstall.exe');
    const un2 = spawnSync(uninstaller2, ['/SILENT'], { encoding: 'utf8', env: installEnv });
    if (un2.error) throw new PackageError(`无法运行 uninstall.exe：${un2.error.message}`);
    if (un2.status !== 0) {
      throw new PackageError(`uninstall.exe /SILENT 失败（exit ${un2.status}）：\n${un2.stdout || ''}${un2.stderr || ''}`);
    }
    if (!waitUntil(() => !fs.existsSync(uninstaller2), 15000, 100)) {
      throw new PackageError('uninstall.exe 静默卸载后 15 秒内未完成自删');
    }
    if (!waitUntil(() => !fs.existsSync(installDir2), 15000, 100)) {
      const left = fs.existsSync(installDir2) ? collectFiles(installDir2) : [];
      throw new PackageError(
        `二次安装目录（createdRoot=true，无用户文件）卸载后应整体移除，当前残留：${left.join(', ') || '(空目录)'}`,
      );
    }
  } finally {
    if (modelTestExe) {
      try {
        fs.rmSync(modelTestExe, { force: true });
      } catch {
        /* best effort */
      }
    }
    fs.rmSync(verifyRoot, { recursive: true, force: true });
  }
}

function runBuild(repoRoot) {
  const res = spawnSync(process.execPath, [path.join(repoRoot, 'scripts', 'build.mjs')], {
    cwd: repoRoot,
    stdio: 'inherit',
  });
  if (res.status !== 0) throw new PackageError(`构建失败（node scripts/build.mjs exit ${res.status}）`);
}

//--- CLI -------------------------------------------------------------------------------------------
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
    process.stdout.write(renderReleaseNotes(plan, setupNameFor(plan)));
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
    // License gate runs before outDir is created: a refusal leaves no staging or output residue.
    const plan = planPackage({ manifest, mode, version: version.version });
    const setupName = setupNameFor(plan);
    console.log(`[package] ${PROJECT_NAME} ${plan.version} mode=${plan.mode} -> ${setupName}`);
    for (const a of plan.assets) console.log(`[package] asset ${a.name} (${redistributionText(a.redistribution)})`);
    if (!skipBuild) runBuild(repoRoot);

    // The setup stub is always refreshed (single-file incremental build), even with --skip-build.
    let stubPath = flag('--stub-exe', null);
    if (stubPath) {
      stubPath = path.resolve(stubPath);
      if (!fs.existsSync(stubPath)) throw new PackageError(`--stub-exe 指定的安装器 stub 不存在：${stubPath}`);
    } else if (argv.includes('--skip-setup-build')) {
      stubPath = path.join(repoRoot, 'build', 'setup-stub.exe');
      if (!fs.existsSync(stubPath)) {
        throw new PackageError(`缺少安装器 stub：${stubPath}（请先运行 node scripts/build-setup.mjs）`);
      }
    } else {
      const { buildSetupStub } = await import('./build-setup.mjs');
      const built = await buildSetupStub({ repoRoot });
      stubPath = built && built.stubPath ? built.stubPath : path.join(repoRoot, 'build', 'setup-stub.exe');
      if (!stubPath || !fs.existsSync(stubPath)) throw new PackageError(`安装器 stub 构建结果不存在：${stubPath}`);
    }

    assembleStaging(plan, repoRoot, stageDir, setupName);
    outputs = packSetup({ stubPath, stageDir, outDir, setupName, plan });
    verifyPackage({
      plan,
      setupPath: outputs.setupPath,
      shaPath: outputs.shaPath,
      setupName,
      repoRoot,
      probeExe,
      nettestExe,
    });
    console.log(`[package] ok ${path.relative(repoRoot, outputs.setupPath).replaceAll('\\', '/')}`);
    console.log(`[package] sha256 ${outputs.hash}`);
    console.log(
      '[package] verified: setup container entries/hashes, --verify, silent install to custom dir, ' +
        'installed tree hashes, probe on installed module, installed data-dir rules, ' +
        'model\\ path + inference, tamper rejection, uninstall safety',
    );
  } catch (err) {
    if (outputs) {
      for (const p of [outputs.setupPath, outputs.shaPath, `${outputs.setupPath}.tmp`]) {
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

//--- self-test -------------------------------------------------------------------------------------
const TEST_STUB = Buffer.from('MZteststub', 'latin1');

function buildTestContainer({ version = '0.1.0', mode = 'public', entries = [], stub = TEST_STUB, preserveOrder = false } = {}) {
  const u32 = (n) => {
    const b = Buffer.alloc(4);
    b.writeUInt32LE(n >>> 0, 0);
    return b;
  };
  const u64 = (n) => {
    const b = Buffer.alloc(8);
    b.writeBigUInt64LE(BigInt(n), 0);
    return b;
  };
  const str = (s) => {
    const b = Buffer.from(s, 'utf8');
    return Buffer.concat([u32(b.length), b]);
  };
  const list = preserveOrder
    ? [...entries]
    : [...entries].sort((a, b) => Buffer.compare(Buffer.from(a.relPath, 'utf8'), Buffer.from(b.relPath, 'utf8')));
  const parts = [Buffer.from(SETUP_PAYLOAD_MAGIC, 'latin1'), u32(SETUP_FORMAT_VERSION), str(version), str(mode), u32(list.length)];
  for (const e of list) {
    const data = Buffer.isBuffer(e.data) ? e.data : Buffer.from(e.data, 'utf8');
    const nameBuf = Buffer.from(e.relPath, 'utf8');
    const method = e.method === undefined ? 0 : e.method;
    const uncompressedSize = e.uncompressedSize === undefined ? data.length : e.uncompressedSize;
    const compressedSize = e.compressedSize === undefined ? data.length : e.compressedSize;
    parts.push(
      u32(nameBuf.length),
      nameBuf,
      u32(method),
      u64(uncompressedSize),
      u64(compressedSize),
      crypto.createHash('sha256').update(data).digest(),
      data,
    );
  }
  const payload = Buffer.concat(parts);
  const body = Buffer.concat([stub, payload]);
  return Buffer.concat([body, containerFooter(stub.length, payload.length, body)]);
}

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
    const version = parsed.version;
    ok(/^\d+\.\d+\.\d+$/.test(parsed.version), 'VERSION parses as major.minor.patch');
    ok(releaseBaseName(parsed, 'public') === `${PROJECT_NAME}-${parsed.version}-win-x64`, 'public release base name');
    ok(
      releaseBaseName(parsed, 'non-commercial-research') === `${PROJECT_NAME}-${parsed.version}-win-x64-non-commercial-research`,
      'non-commercial release base name carries the restriction suffix',
    );

    // synthetic manifests (runtime asset is the real onnxruntime.dll so modelinstalltest has a real ORT)
    const realRuntime = RUNTIME_ASSETS.find((a) => a.name === 'onnxruntime.dll');
    ok(Boolean(realRuntime), 'bundle manifest declares the real onnxruntime.dll runtime asset');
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
      ...realRuntime,
      id: 'runtime-onnxruntime',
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
      publicPlan.assets.length === 1 &&
        publicPlan.licenses.some((l) => l.bundleName === 'common-LICENSE.txt') &&
        !publicPlan.licenses.some((l) => l.bundleName === 'restricted-LICENSE.txt'),
      'public plan includes only allowed assets and non-restricted licenses',
    );
    ok(
      publicPlan.activeRuntimeAssets.length === 1 && publicPlan.activeModelAssets.length === 0,
      'plan exposes activeRuntimeAssets / activeModelAssets (public has runtime only)',
    );
    ok(
      researchPlan.assets.length === 2 &&
        researchPlan.licenses.some((l) => l.bundleName === 'restricted-LICENSE.txt') &&
        researchPlan.restrictedAssets.length === 1 &&
        researchPlan.activeModelAssets.length === 1 &&
        researchPlan.activeModelAssets[0].name === 'fake-restricted.onnx',
      'research plan includes restricted assets, their licenses and active model assets',
    );

    const publicSetupName = setupNameFor(publicPlan);
    const researchSetupName = setupNameFor(researchPlan);
    ok(
      publicSetupName === `${PROJECT_NAME}-${version}-win-x64-setup.exe` && publicSetupName.endsWith('-setup.exe'),
      'setupNameFor(public) yields the -setup.exe release name',
    );
    ok(
      researchSetupName === `${PROJECT_NAME}-${version}-win-x64-non-commercial-research-setup.exe` &&
        !researchSetupName.endsWith('.zip'),
      'setupNameFor(research) yields the restricted -setup.exe name (never .zip)',
    );

    ok(modeNotice(publicPlan) === '', 'public install/release notice has no restriction banner');
    ok(
      modeNotice(researchPlan).includes('仅限非商业研究用途') && modeNotice(researchPlan).includes('fake-restricted.onnx'),
      'research notice banner names the restriction and restricted assets',
    );

    // install layout
    const researchLayout = planInstallLayout(researchPlan);
    const layoutPaths = researchLayout.paths;
    ok(
      layoutPaths.includes('model/fake-restricted.onnx') &&
        !layoutPaths.some((p) => p === 'Netmusic.vst3/Contents/Resources/fake-restricted.onnx'),
      'planInstallLayout maps model assets to model/<name> (not Contents/Resources)',
    );
    ok(
      layoutPaths.includes('Netmusic.vst3/Contents/x86_64-win/Netmusic.vst3') &&
        layoutPaths.includes('Netmusic.vst3/Contents/x86_64-win/onnxruntime.dll'),
      'planInstallLayout keeps plugin and runtime assets together under Contents/x86_64-win',
    );
    ok(
      layoutPaths.includes(`Netmusic.vst3/${LICENSES_DIR_REL}/common-LICENSE.txt`) &&
        layoutPaths.includes(`Netmusic.vst3/${LICENSES_DIR_REL}/restricted-LICENSE.txt`) &&
        layoutPaths.includes('INSTALL.md'),
      'planInstallLayout places licenses under Contents/Resources/licenses and adds INSTALL.md',
    );
    ok(
      layoutPaths.length === 6 &&
        JSON.stringify(layoutPaths) === JSON.stringify([...layoutPaths].sort()) &&
        new Set(layoutPaths.map((p) => p.toLowerCase())).size === layoutPaths.length,
      'planInstallLayout returns a sorted, de-duplicated 6-entry layout',
    );
    ok(
      researchLayout.entries.find((e) => e.relPath === 'model/fake-restricted.onnx').kind === 'model' &&
        researchLayout.entries.find((e) => e.relPath === 'model/fake-restricted.onnx').asset === restrictedAsset &&
        researchLayout.entries.find((e) => e.relPath === 'INSTALL.md').kind === 'install-md',
      'planInstallLayout entries carry kind and asset/license references',
    );

    const evilManifest = {
      runtimeAssets: [allowedAsset],
      modelAssets: [{ ...restrictedAsset, name: '../evil.onnx' }],
      licenseFiles: [allowedLicense, restrictedLicense],
    };
    let evilLayoutMsg = '';
    try {
      planInstallLayout(planPackage({ manifest: evilManifest, mode: 'non-commercial-research', version }));
    } catch (err) {
      evilLayoutMsg = err.message;
    }
    ok(evilLayoutMsg.includes('模型文件名非法'), 'planInstallLayout rejects malicious model names (../evil.onnx)');
    const dupModelManifest = {
      runtimeAssets: [allowedAsset],
      modelAssets: [
        { ...restrictedAsset, name: 'case.onnx' },
        { ...restrictedAsset, id: 'model-r2', name: 'CASE.onnx' },
      ],
      licenseFiles: [allowedLicense, restrictedLicense],
    };
    let dupModelMsg = '';
    try {
      planInstallLayout(planPackage({ manifest: dupModelManifest, mode: 'non-commercial-research', version }));
    } catch (err) {
      dupModelMsg = err.message;
    }
    ok(dupModelMsg.includes('忽略大小写重复'), 'planInstallLayout rejects case-insensitively duplicated model names');

    // templates
    const installResearch = renderInstall(researchPlan, researchSetupName);
    ok(
      installResearch.includes('仅限非商业研究用途') &&
        installResearch.includes('未声明开源许可证') &&
        installResearch.includes(`Netmusic ${version}`) &&
        installResearch.includes(researchSetupName) &&
        !/\{\{[A-Z_]+\}\}/.test(installResearch),
      'research install notes carry the banner, setup name and no leftover placeholders',
    );
    ok(
      installResearch.toLowerCase().includes('setup.exe') &&
        installResearch.includes('model\\') &&
        installResearch.includes('/SILENT') &&
        installResearch.includes('/DIR') &&
        installResearch.includes('plugclass') &&
        installResearch.includes('MUSIC_U') &&
        installResearch.includes('8821') &&
        installResearch.includes('SmartScreen'),
      'install notes document setup.exe, /SILENT, /DIR, model\\, plugclass, cookie and SmartScreen',
    );
    const installPublic = renderInstall(publicPlan, publicSetupName);
    ok(
      !installPublic.includes('仅限非商业研究用途') && !/\{\{[A-Z_]+\}\}/.test(installPublic),
      'public install notes have no research banner and no leftover placeholders',
    );
    const releaseResearch = renderReleaseNotes(researchPlan, researchSetupName);
    ok(
      releaseResearch.includes('仅限非商业研究用途') &&
        releaseResearch.includes('fake-restricted.onnx') &&
        releaseResearch.includes(researchSetupName) &&
        releaseResearch.includes('model\\') &&
        !releaseResearch.includes('.zip') &&
        !/\{\{[A-Z_]+\}\}/.test(releaseResearch),
      'research release notes carry restriction banner, asset name and the .exe name (no zip residue)',
    );
    const releasePublic = renderReleaseNotes(publicPlan, publicSetupName);
    ok(
      !releasePublic.includes('仅限非商业研究用途') &&
        releasePublic.includes(publicSetupName) &&
        !releasePublic.includes('.zip') &&
        !/\{\{[A-Z_]+\}\}/.test(releasePublic),
      'public release notes have no research banner and no leftover placeholders',
    );

    // forbidden path scanner
    ok(
      Boolean(forbiddenPathReason('Netmusic.vst3/config.json')) &&
        Boolean(forbiddenPathReason('Netmusic.vst3/a.analysis.txt')) &&
        Boolean(forbiddenPathReason('probe.exe')) &&
        Boolean(forbiddenPathReason('model/cache/x')) &&
        !forbiddenPathReason('model/keynet.onnx') &&
        !forbiddenPathReason('Netmusic.vst3/Contents/Resources/keynet.onnx'),
      'forbidden path scanner catches config/cache/sidecar/test-exe entries but not model files',
    );

    // setup container parser (pure Node, synthetic method=0 containers)
    const stubLen = TEST_STUB.length;
    const posBuf = buildTestContainer({
      version,
      mode: 'non-commercial-research',
      entries: [
        { relPath: 'model/keynet.onnx', data: 'model bytes' },
        { relPath: 'INSTALL.md', data: '# 说明\n' },
      ],
    });
    const parsedContainer = parseSetupContainer(posBuf);
    ok(
      parsedContainer.formatVersion === 1 &&
        parsedContainer.version === version &&
        parsedContainer.mode === 'non-commercial-research' &&
        parsedContainer.entryCount === 2 &&
        parsedContainer.entries.length === 2,
      'parseSetupContainer reads header fields and entry count',
    );
    ok(
      parsedContainer.entries[0].relPath === 'INSTALL.md' &&
        parsedContainer.entries[1].relPath === 'model/keynet.onnx',
      'parseSetupContainer returns entries in payload (byte-sorted) order',
    );
    ok(
      parsedContainer.entries[1].sha256 === sha256Buf(Buffer.from('model bytes')) &&
        parsedContainer.entries[1].uncompressedSize === Buffer.byteLength('model bytes') &&
        parsedContainer.entries[1].compressedSize === Buffer.byteLength('model bytes') &&
        parsedContainer.entries[1].method === 0,
      'parseSetupContainer exposes entry size, method and sha256',
    );
    ok(
      parsedContainer.payloadOffset === stubLen &&
        parsedContainer.payloadOffset + parsedContainer.payloadSize === posBuf.length - SETUP_FOOTER_SIZE,
      'parseSetupContainer reports payload bounds matching the footer',
    );
    const compBuf = buildTestContainer({
      entries: [{ relPath: 'INSTALL.md', method: 4, data: 'c', uncompressedSize: 123, compressedSize: 1 }],
    });
    const compParsed = parseSetupContainer(compBuf);
    ok(
      compParsed.entries[0].method === 4 && compParsed.entries[0].uncompressedSize === 123,
      'parseSetupContainer accepts method=4 (XPRESS_HUFF) entries without decompressing them',
    );

    const throwsPkg = (buf, msg) => {
      let threwPkg = false;
      try {
        parseSetupContainer(buf);
      } catch (err) {
        threwPkg = err instanceof PackageError;
        if (!threwPkg) throw err;
      }
      ok(threwPkg, msg);
    };
    const payloadLen = posBuf.length - SETUP_FOOTER_SIZE - stubLen;
    const footerAt = posBuf.length - SETUP_FOOTER_SIZE;
    const rewriteFooter = (buf, payloadOffset, payloadSize, bodyBuf) => {
      containerFooter(payloadOffset, payloadSize, bodyBuf).copy(buf, footerAt);
    };

    const badFooterMagic = Buffer.from(posBuf);
    badFooterMagic[footerAt] = 0x58;
    throwsPkg(badFooterMagic, 'parseSetupContainer rejects a bad footer magic');

    const badPayloadMagic = Buffer.from(posBuf);
    badPayloadMagic[stubLen] = 0x58;
    rewriteFooter(badPayloadMagic, stubLen, payloadLen, badPayloadMagic.subarray(0, footerAt));
    throwsPkg(badPayloadMagic, 'parseSetupContainer rejects a bad payload magic');

    const badContentSha = Buffer.from(posBuf);
    badContentSha[badContentSha.length - 1] ^= 0xff;
    throwsPkg(badContentSha, 'parseSetupContainer rejects a mismatched content sha256');

    throwsPkg(posBuf.subarray(0, posBuf.length - 10), 'parseSetupContainer rejects a truncated container');
    throwsPkg(Buffer.concat([posBuf, Buffer.from('junk')]), 'parseSetupContainer rejects trailing bytes after the footer');

    const badOffset = Buffer.from(posBuf);
    rewriteFooter(badOffset, stubLen + 1, payloadLen, badOffset.subarray(0, footerAt));
    throwsPkg(badOffset, 'parseSetupContainer rejects payloadOffset off by one');

    throwsPkg(
      buildTestContainer({ entries: [{ relPath: 'INSTALL.md', method: 99, data: 'x' }] }),
      'parseSetupContainer rejects an unknown compression method',
    );
    throwsPkg(
      buildTestContainer({ entries: [{ relPath: 'model/../evil.onnx', data: 'x' }] }),
      'parseSetupContainer rejects relPath traversal',
    );
    throwsPkg(
      buildTestContainer({
        entries: [
          { relPath: 'model/keynet.onnx', data: 'm' },
          { relPath: 'INSTALL.md', data: 'd' },
        ],
        preserveOrder: true,
      }),
      'parseSetupContainer rejects out-of-order entries',
    );
    throwsPkg(
      buildTestContainer({ entries: [{ relPath: 'INSTALL.md', data: 'abc', uncompressedSize: 4 }] }),
      'parseSetupContainer rejects method=0 size mismatch',
    );
    throwsPkg(
      buildTestContainer({
        entries: [{ relPath: 'INSTALL.md', data: 'abc', uncompressedSize: 300 * 1024 * 1024, compressedSize: 300 * 1024 * 1024 }],
      }),
      'parseSetupContainer rejects an entry larger than the 256 MiB cap',
    );
    throwsPkg(
      buildTestContainer({
        entries: [
          { relPath: 'INSTALL.md', data: 'a' },
          { relPath: 'install.md', data: 'b' },
        ],
      }),
      'parseSetupContainer rejects case-insensitively duplicated entry paths',
    );
    {
      const body = posBuf.subarray(0, footerAt);
      const withTail = Buffer.concat([body, Buffer.from('tailjunk')]);
      const tailCursor = Buffer.concat([
        withTail,
        containerFooter(stubLen, payloadLen + 8, withTail),
      ]);
      throwsPkg(tailCursor, 'parseSetupContainer rejects a payload whose end cursor does not match its size');
    }
    {
      const body = posBuf.subarray(0, footerAt);
      const cutBody = body.subarray(0, body.length - 1);
      throwsPkg(
        Buffer.concat([cutBody, containerFooter(stubLen, payloadLen - 1, cutBody)]),
        'parseSetupContainer rejects a payload cut short of its declared size',
      );
    }

    // check-release-tag script
    const goodTag = spawnSync(process.execPath, [path.join(scriptDir, 'check-release-tag.mjs'), `v${version}`], { encoding: 'utf8' });
    ok(goodTag.status === 0, 'check-release-tag accepts v<VERSION>');
    const badTag = spawnSync(process.execPath, [path.join(scriptDir, 'check-release-tag.mjs'), 'v9.9.9'], { encoding: 'utf8' });
    ok(badTag.status !== 0 && badTag.stderr.includes('不一致'), 'check-release-tag rejects a mismatched tag with a Chinese error');

    // CLI integration with a temporary repo: refusal residue test + research package end-to-end.
    const realPlugin = path.join(defaultRepo, 'dist', BUNDLE_DIR_NAME, 'Contents', 'x86_64-win', `${PROJECT_NAME}.vst3`);
    const realProbe = path.join(defaultRepo, 'build', 'probe.exe');
    const realNettest = path.join(defaultRepo, 'build', 'nettest.exe');
    const realStub = path.join(defaultRepo, 'build', 'setup-stub.exe');
    const realOrt = path.join(defaultRepo, '.toolchain', 'onnxruntime', 'bin', 'onnxruntime.dll');
    if (!fs.existsSync(realPlugin) || !fs.existsSync(realProbe) || !fs.existsSync(realNettest)) {
      throw new Error(
        'package self-test 需要先构建：缺少 dist/Netmusic.vst3 或 build/{probe,nettest}.exe，请先运行 node scripts/build.mjs',
      );
    }
    if (!fs.existsSync(realStub)) {
      throw new Error(
        'package self-test 需要安装器 stub：缺少 build/setup-stub.exe，请先运行 node scripts/build-setup.mjs 或 node scripts/package-release.mjs',
      );
    }
    if (!fs.existsSync(realOrt)) {
      throw new Error(
        'package self-test 需要真实 onnxruntime.dll：缺少 .toolchain/onnxruntime/bin/onnxruntime.dll，请先运行 node scripts/bootstrap-toolchain.mjs',
      );
    }
    const tmpRepo = path.join(tmp, 'repo');
    fs.mkdirSync(path.join(tmpRepo, 'dist', BUNDLE_DIR_NAME, 'Contents', 'x86_64-win'), { recursive: true });
    fs.mkdirSync(path.join(tmpRepo, 'build'), { recursive: true });
    fs.mkdirSync(path.join(tmpRepo, '.toolchain', 'onnxruntime', 'bin'), { recursive: true });
    fs.mkdirSync(path.join(tmpRepo, '.toolchain', 'models'), { recursive: true });
    fs.mkdirSync(path.join(tmpRepo, '.toolchain', 'licenses'), { recursive: true });
    fs.copyFileSync(path.join(defaultRepo, 'VERSION'), path.join(tmpRepo, 'VERSION'));
    fs.copyFileSync(realPlugin, path.join(tmpRepo, 'dist', BUNDLE_DIR_NAME, 'Contents', 'x86_64-win', `${PROJECT_NAME}.vst3`));
    fs.copyFileSync(realProbe, path.join(tmpRepo, 'build', 'probe.exe'));
    fs.copyFileSync(realNettest, path.join(tmpRepo, 'build', 'nettest.exe'));
    fs.copyFileSync(realOrt, path.join(tmpRepo, '.toolchain', 'onnxruntime', 'bin', 'onnxruntime.dll'));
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
      [
        cli,
        '--repo-root',
        tmpRepo,
        '--manifest',
        manifestPath,
        '--mode',
        'public',
        '--skip-build',
        '--stub-exe',
        realStub,
        '--out-dir',
        outDir,
        '--stage-dir',
        stageDir,
      ],
      { encoding: 'utf8' },
    );
    const refuseOut = `${refuse.stdout || ''}${refuse.stderr || ''}`;
    ok(
      refuse.status !== 0 && refuseOut.includes('公开 Release 打包已拒绝') && refuseOut.includes('fake-restricted.onnx'),
      'CLI refuses public packaging of a restricted manifest with a Chinese error',
    );
    ok(
      !fs.existsSync(stageDir) && (!fs.existsSync(outDir) || fs.readdirSync(outDir).length === 0),
      'refused packaging leaves no staging or output residue',
    );

    const researchOut = path.join(tmp, 'out-research');
    const researchStage = path.join(tmp, 'stage-research');
    const publish = spawnSync(
      process.execPath,
      [
        cli,
        '--repo-root',
        tmpRepo,
        '--manifest',
        manifestPath,
        '--mode',
        'non-commercial-research',
        '--skip-build',
        '--stub-exe',
        realStub,
        '--out-dir',
        researchOut,
        '--stage-dir',
        researchStage,
      ],
      { encoding: 'utf8' },
    );
    const publishOut = `${publish.stdout || ''}${publish.stderr || ''}`;
    ok(
      publish.status === 0 && publishOut.includes('verified'),
      `CLI produces and verifies a non-commercial research setup.exe (${(publishOut.trim().split('\n').pop() || '').trim()})`,
    );
    const researchSetupPath = path.join(researchOut, researchSetupName);
    ok(
      fs.existsSync(researchSetupPath) && fs.existsSync(`${researchSetupPath}.sha256`),
      'research setup.exe and .sha256 exist with the restriction suffix',
    );
    ok(
      JSON.stringify(fs.readdirSync(researchOut).sort()) ===
        JSON.stringify([researchSetupName, `${researchSetupName}.sha256`].sort()),
      'research output contains only the setup.exe and its .sha256 (no .zip)',
    );
    ok(!fs.existsSync(researchStage), 'staging directory is removed after packaging');

    const exeBuf1 = fs.readFileSync(researchSetupPath);
    const researchContainer = parseSetupContainer(exeBuf1);
    const entryNames = researchContainer.entries.map((e) => e.relPath);
    ok(
      entryNames.includes('model/fake-restricted.onnx') &&
        entryNames.includes(`Netmusic.vst3/${LICENSES_DIR_REL}/restricted-LICENSE.txt`) &&
        entryNames.includes('Netmusic.vst3/Contents/x86_64-win/onnxruntime.dll') &&
        entryNames.includes('INSTALL.md') &&
        !entryNames.some((n) => n.includes('Contents/Resources/fake-restricted.onnx')),
      'research setup payload maps the model to model\\ and keeps licenses under Contents\\Resources\\licenses',
    );
    ok(
      researchContainer.version === version &&
        researchContainer.mode === 'non-commercial-research' &&
        researchContainer.entryCount === entryNames.length,
      'research setup payload records version and mode',
    );
    const expectedInstallBuf = Buffer.from(renderInstall(researchPlan, researchSetupName), 'utf8');
    const installEntry = researchContainer.entries.find((e) => e.relPath === 'INSTALL.md');
    ok(
      installEntry.sha256 === sha256Buf(expectedInstallBuf) &&
        installEntry.uncompressedSize === expectedInstallBuf.length,
      'packaged INSTALL.md matches the rendered research install notes (hash and size)',
    );
    const packagedInstallText = expectedInstallBuf.toString('utf8');
    ok(
      packagedInstallText.includes('仅限非商业研究用途') &&
        packagedInstallText.includes('fake-restricted.onnx') &&
        packagedInstallText.includes('model\\'),
      'packaged INSTALL.md carries the restriction banner and model\\ layout',
    );
    const shaText = fs.readFileSync(`${researchSetupPath}.sha256`, 'utf8').trim();
    ok(shaText === `${sha256Buf(exeBuf1)}  ${researchSetupName}`, '.sha256 matches the setup.exe with standard format');

    // determinism: a second run into a different out dir must be byte-identical
    const researchOut2 = path.join(tmp, 'out-research-2');
    const researchStage2 = path.join(tmp, 'stage-research-2');
    const publish2 = spawnSync(
      process.execPath,
      [
        cli,
        '--repo-root',
        tmpRepo,
        '--manifest',
        manifestPath,
        '--mode',
        'non-commercial-research',
        '--skip-build',
        '--stub-exe',
        realStub,
        '--out-dir',
        researchOut2,
        '--stage-dir',
        researchStage2,
      ],
      { encoding: 'utf8' },
    );
    ok(
      publish2.status === 0,
      `second packaging run succeeds (${(publish2.stdout || publish2.stderr || '').trim().split('\n').pop() || ''})`,
    );
    const exeBuf2 = fs.readFileSync(path.join(researchOut2, researchSetupName));
    ok(exeBuf1.equals(exeBuf2), 'setup.exe output is byte-deterministic across runs');
    ok(
      fs.readFileSync(`${researchSetupPath}.sha256`, 'utf8') ===
        fs.readFileSync(path.join(researchOut2, `${researchSetupName}.sha256`), 'utf8'),
      '.sha256 output is deterministic across runs',
    );

    const notes = spawnSync(
      process.execPath,
      [cli, '--repo-root', tmpRepo, '--manifest', manifestPath, '--mode', 'non-commercial-research', '--release-notes'],
      { encoding: 'utf8' },
    );
    const notesOut = notes.stdout || '';
    ok(
      notes.status === 0 &&
        notesOut.includes('仅限非商业研究用途') &&
        notesOut.includes('fake-restricted.onnx') &&
        notesOut.includes(researchSetupName) &&
        !notesOut.includes('.zip') &&
        !/\{\{[A-Z_]+\}\}/.test(notesOut),
      '--release-notes emits setup.exe notes with restriction banner and no zip residue',
    );

    console.log(`PACKAGE SELF-TEST OK (${checks} assertions)`);
  } finally {
    fs.rmSync(tmp, { recursive: true, force: true });
  }
}

//--- entry -----------------------------------------------------------------------------------------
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
