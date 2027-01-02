#!/usr/bin/env node
// Packages a distributable Netmusic VST3 release installer (*-setup.exe) from the single asset
// manifest (scripts/bundle-assets.mjs) and the repo version source (VERSION) with NSIS 3:
//   node scripts/package-release.mjs [--mode public|non-commercial-research]
//        [--skip-build] [--repo-root <dir>] [--out-dir <dir>] [--stage-dir <dir>]
//        [--manifest <file.json>] [--release-notes] [--self-test]
//
// - Refuses (nonzero, Chinese reason) when the manifest contains weights whose redistribution is
//   not 'allowed' for a public package, or 'forbidden' for any package, and clears the staging
//   directory so no restricted file can be left behind.
// - Stages the install layout into a freshly emptied directory by whitelist: the self-contained
//   `Netmusic.vst3` bundle (plugin + runtime assets under Contents/x86_64-win, models and licenses
//   under Contents/Resources) plus INSTALL.md.
// - Compiles the generated NSIS script (scripts/installer/netmusic.nsi -> .toolchain/nsis/makensis.exe)
//   into <outDir>/<setupName>, writes <setup>.sha256, then verifies the installer in a sandbox
//   (dedicated HKCU uninstall / FL search-path test keys and temporary directories): silent install
//   into a directory whose path contains Chinese and spaces, installed tree (hashes, bundle model
//   placement + real ONNX inference, probe smoke test, data-dir derivation, uninstall registry
//   entry), overwrite install, FL search-path seed/rollback, sandbox migration, QuietUninstallString
//   uninstall, tamper rejection, uninstall safety, and a before/after snapshot of the real keys.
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
  OBSOLETE_BUNDLE_FILES,
  RUNTIME_ASSETS,
  selectLicensesForAssets,
} from './bundle-assets.mjs';
import { loadVersion, PROJECT_NAME, VENDOR, releaseBaseName } from './version.mjs';

const scriptDir = path.dirname(fileURLToPath(import.meta.url));
const defaultRepo = path.resolve(scriptDir, '..');
const NSIS_TEMPLATE = path.join(scriptDir, 'installer', 'netmusic.nsi');
const NSIS_ASSETS_DIR = path.join(scriptDir, 'installer', 'assets');

export class PackageError extends Error {}

const MODES = ['public', 'non-commercial-research'];

// Install layout limits (per entry / total payload).
const MAX_ENTRY_SIZE = 256 * 1024 * 1024;
const MAX_TOTAL_SIZE = 512 * 1024 * 1024;

// NSIS installer identity. The app id is fixed so upgrades overwrite the same installation and
// Windows "Apps & features" keeps a single entry.
const APP_ID = `${PROJECT_NAME}.VST3.${VENDOR}`;
const APP_NAME = `${PROJECT_NAME} VST3`;
const UNINSTALL_DISPLAY_NAME = `${PROJECT_NAME} VST3 插件`;
const HKCU_UNINSTALL_ROOT = 'HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall';
const HKLM_UNINSTALL_ROOT = 'HKLM\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall';
const MODEL_BUNDLE_TARGET_PREFIX = 'Contents/Resources/';

// Real (production) keys that verifyPackage must never touch — only snapshotted before/after.
const REAL_UNINSTALL_KEY_IS1_HKCU = `${HKCU_UNINSTALL_ROOT}\\${APP_ID}_is1`;
const REAL_UNINSTALL_KEY_IS1_HKLM = `${HKLM_UNINSTALL_ROOT}\\${APP_ID}_is1`;
const REAL_UNINSTALL_KEY_NSIS_HKCU = `${HKCU_UNINSTALL_ROOT}\\${APP_ID}`;
const REAL_UNINSTALL_KEY_NSIS_HKLM = `${HKLM_UNINSTALL_ROOT}\\${APP_ID}`;
const REAL_FL_SEARCH_PATHS_KEY = 'HKCU\\SOFTWARE\\Image-Line\\Shared\\Plugin search paths';
const REAL_FL_INSTALL_DIR = 'G:\\FL26\\Plugins\\Netmusic';

// Tampered-copy offsets as fractions of the installer size (flip 1 byte each): 4 points in the
// compressed payload, all of which the NSIS `CRCCheck on` gate must reject. Tune this array if a
// future NSIS build rejects different payload offsets.
const TAMPER_OFFSET_RATIOS = [0.2, 0.35, 0.5, 0.8];
const INSTALL_TIMEOUT_MS = 180000;
const UNINSTALL_TIMEOUT_MS = 180000;
const TOOL_TIMEOUT_MS = 60000;
const MODEL_TEST_TIMEOUT_MS = 180000;
const TAMPER_TIMEOUT_MS = 60000;
const UNINSTALL_WAIT_MS = 60000;

// Default install directory of a fresh install: a `Netmusic` subfolder of the standard VST3
// directory, so the last path segment is the product name (issue #22) while the parent stays in
// FL Studio's default VST3 scan directory. An explicit `/DIR=<dir>` is used verbatim instead — no
// extra `Netmusic` segment is appended.
const DEFAULT_INSTALL_DIR_LEAF = PROJECT_NAME;
const DEFAULT_INSTALL_DIR_ADMIN = `C:\\Program Files\\Common Files\\VST3\\${DEFAULT_INSTALL_DIR_LEAF}`;
const DEFAULT_INSTALL_DIR_USER = `%LOCALAPPDATA%\\Programs\\Common\\VST3\\${DEFAULT_INSTALL_DIR_LEAF}`;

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
  /(^|\/)model(\/|$)/i,
  /\.(analysis\.txt|meta\.txt|log|pdb|obj|ilk|exp|tmp|part|wav|mp3|flac|mp4|pgm)$/i,
  /(^|\/)(probe|nettest|editortest)\.exe$/i,
  /(^|\/)(\.netmusic-install\.json|uninstall\.exe)$/i,
];

export const FORBIDDEN_ZIP_PATTERNS = FORBIDDEN_ENTRY_PATTERNS;

export function forbiddenPathReason(entryPath) {
  for (const re of FORBIDDEN_ENTRY_PATTERNS) {
    if (re.test(entryPath)) return `匹配禁止模式 ${re}`;
  }
  return null;
}

//--- install layout --------------------------------------------------------------------------------
// Maps a package plan onto the installed layout under <InstallDir> ($INSTDIR, i.e. the directory
// i.e. the directory that directly contains the Netmusic.vst3 folder — by default the Netmusic
// subfolder of the standard VST3 directory, or whatever an explicit /DIR= names):
//   Netmusic.vst3\Contents\x86_64-win\Netmusic.vst3   (plugin)
//   Netmusic.vst3\<bundleTarget>                      (runtime assets, e.g. onnxruntime.dll in bin dir)
//   Netmusic.vst3\Contents\Resources\<name>           (model assets, inside the self-contained bundle)
//   Netmusic.vst3\Contents\Resources\licenses\<file>  (licenses)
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
    if (a.bundleTarget !== `${MODEL_BUNDLE_TARGET_PREFIX}${a.name}`) {
      throw new PackageError(
        `模型资产 ${a.name} 的 bundleTarget 必须是 ${MODEL_BUNDLE_TARGET_PREFIX}${a.name}` +
          `（当前：${JSON.stringify(a.bundleTarget)}）：安装版模型统一放进插件 bundle 的 Contents/Resources`,
      );
    }
    knownBytes += a.size;
    add({ relPath: `${BUNDLE_DIR_NAME}/${a.bundleTarget}`, kind: 'model', asset: a });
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
  return '```text\n' + lines.join('\n') + '\n```';
}

function bundleTreeLines(plan) {
  const layout = planInstallLayout(plan);
  // Uninstall.exe is generated by the NSIS installer at install time (not part of the payload).
  return renderTree('<安装目录>', [...layout.paths, 'Uninstall.exe']);
}

function licenseTable(plan) {
  const lines = [
    '| 组件/模型 | 安装后位置（相对 `<安装目录>`） | 许可/再分发 |',
    '|---|---|---|',
  ];
  for (const a of plan.assets) {
    const where = `${BUNDLE_DIR_NAME}/${a.bundleTarget}`;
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

// Text shown in the NSIS installer's step 01 info panel (embedded in the installer via the
// INFO_BEFORE_TEXT placeholder; never part of the installed payload).
export function renderInfoBefore(plan, setupName) {
  const lines = [];
  if (plan.mode === 'non-commercial-research') {
    const list = (plan.restrictedAssets || []).map((a) => a.name).join('、') || '(未列出)';
    lines.push('⚠️ 仅限非商业研究用途（NON-COMMERCIAL RESEARCH ONLY）');
    lines.push(`受限资产：${list}。不得商业使用或公开再分发，仅限非商业研究学习。`);
    lines.push('');
  }
  lines.push(`Netmusic ${plan.version} 安装前说明`);
  lines.push(`- 安装包：${setupName}（NSIS 3 暗色四步品牌向导，详见安装目录 INSTALL.md）。`);
  lines.push(`- 模式：仅当前用户（免 UAC，默认 ${DEFAULT_INSTALL_DIR_USER}）或为所有用户（需 UAC，默认 ${DEFAULT_INSTALL_DIR_ADMIN}）。`);
  lines.push('- 目录与静默：安装目录直接包含 Netmusic.vst3；/DIR="..." 原样使用；静默建议带 /S（兼容 /VERYSILENT）。');
  lines.push('- 内容：模型与许可位于 Netmusic.vst3\\Contents\\Resources\\（含 licenses\\），bundle 自包含无并列 model\\ 目录。');
  lines.push('- FL Studio 搜索路径：默认自动登记（plugclass=7、卸载精确还原），/NOFLPATH=1 或取消勾选关闭；不强杀 FL Studio。');
  lines.push('- 升级与更新：自动覆盖迁移旧版；抽屉「04 版本与更新」校验 SHA-256 后拉起安装器等 FL 退出。');
  lines.push('- 数据与卸载：数据写入 %LOCALAPPDATA%\\NetmusicVST；卸载保留用户额外文件与数据目录。');
  lines.push('- 未签名：SmartScreen 可能提示未知发布者；请核对同名 .sha256（安装器内置 NSIS CRC 自检）。');
  if (plan.mode === 'non-commercial-research') {
    lines.push('- 本包为非商业研究构建（non-commercial-research）。');
  }
  lines.push('');
  return `${lines.join(String.fromCharCode(13, 10))}`;
}

//--- NSIS script ------------------------------------------------------------------------------------
// The 15 (and only these 15) placeholders allowed in scripts/installer/netmusic.nsi.
export const NSIS_TEMPLATE_KEYS = [
  'APP_ID',
  'APP_NAME',
  'APP_VERSION',
  'VERSION_QUAD',
  'APP_PUBLISHER',
  'APP_PUBLISHER_URL',
  'APP_COMMENTS',
  'UNINSTALL_DISPLAY_NAME',
  'SETUP_NAME',
  'OUT_FILE',
  'ASSETS_DIR',
  'INFO_BEFORE_TEXT',
  'NSIS_INSTALL_FILES',
  'NSIS_UNINSTALL_DELETE_LINES',
  'NSIS_PREINSTALL_CLEANUP',
];

// Escapes a value inserted into an NSIS double-quoted string: `$` is the variable/escape prefix
// (doubled to `$$`), `"` ends the string (becomes `$\"`); CR/LF/NUL (script injection) and braces
// (NSIS constants) are rejected outright. Backslash is not an escape character in NSIS.
export function escapeNsisString(value, what = '值') {
  const s = String(value ?? '');
  if (/[\r\n\0]/.test(s)) {
    throw new PackageError(`NSIS 脚本插值${what}不能包含换行或 NUL 字符：${JSON.stringify(s)}`);
  }
  if (/[{}]/.test(s)) {
    throw new PackageError(`NSIS 脚本插值${what}不能包含花括号（会被 NSIS 当作常量展开）：${JSON.stringify(s)}`);
  }
  return s.replace(/[$\"]/g, (ch) => (ch === '$' ? '$$' : '$\\"'));
}

// Escapes the multi-line INFO_BEFORE_TEXT body (value without surrounding quotes): rejects NUL
// and a lone CR, normalises CRLF to LF, then maps `$`, `"` and newline in ONE pass so nothing is
// escaped twice: `$` -> `$$`, `"` -> `$\"`, LF -> `$\r$\n`.
export function escapeNsisInfoBeforeText(value, what = '安装前说明') {
  let s = String(value ?? '');
  if (/\0/.test(s)) {
    throw new PackageError(`NSIS ${what}不能包含 NUL 字符`);
  }
  if (/\r(?!\n)/.test(s)) {
    throw new PackageError(`NSIS ${what}不能包含孤立的 CR 字符（换行必须是 CRLF 或 LF）`);
  }
  s = s.replace(/\r\n/g, '\n');
  return s.replace(/[$\"\n]/g, (ch) => {
    if (ch === '$') return '$$';
    if (ch === '"') return '$\\"';
    return '$\\r$\\n';
  });
}

// Paths interpolated into NSIS `File`/`Delete`/`SetOutPath` commands must not carry a quote, a
// dollar sign (variable expansion), CR/LF or NUL.
function assertNsisPathSafe(value, what) {
  const s = String(value ?? '');
  if (/["$\r\n\0]/.test(s)) {
    throw new PackageError(`NSIS ${what}包含非法字符（不允许 "、$、换行或 NUL）：${JSON.stringify(s)}`);
  }
  return s;
}

// Per-entry `SetOutPath "$INSTDIR\<dir>"` + `File "<absolute staged source>"` lines (never
// `File /r`, so no file outside the whitelisted layout can be picked up; INSTALL.md included,
// Uninstall.exe never).
export function renderNsisInstallFiles(layout, stageDir) {
  if (!layout || !Array.isArray(layout.entries)) {
    throw new PackageError('NSIS 安装文件片段需要有效的安装布局');
  }
  const stageRoot = String(stageDir ?? '');
  if (!stageRoot) throw new PackageError('NSIS 安装文件片段缺少暂存目录');
  assertNsisPathSafe(stageRoot, '暂存目录路径');
  const lines = ['SetOutPath "$INSTDIR"'];
  for (const e of layout.entries) {
    assertSafeEntryName(e.relPath);
    assertNsisPathSafe(e.relPath, '安装布局条目路径');
    const src = path.join(stageRoot, ...e.relPath.split('/'));
    assertNsisPathSafe(src, `安装源路径 ${e.relPath}`);
    const idx = e.relPath.lastIndexOf('/');
    const destDir = idx < 0 ? '$INSTDIR' : `$INSTDIR\\${e.relPath.slice(0, idx).replaceAll('/', '\\')}`;
    lines.push(`SetOutPath "${destDir}"`);
    lines.push(`File "${src}"`);
  }
  return lines.join('\n');
}

// Per-entry `Delete "$INSTDIR\<relPath>"` lines; Uninstall.exe is handled by the template itself.
export function renderNsisUninstallDeleteLines(layout) {
  if (!layout || !Array.isArray(layout.entries)) {
    throw new PackageError('NSIS 卸载删除片段需要有效的安装布局');
  }
  const lines = [];
  for (const e of layout.entries) {
    assertSafeEntryName(e.relPath);
    assertNsisPathSafe(e.relPath, '安装布局条目路径');
    lines.push(`Delete "$INSTDIR\\${e.relPath.replaceAll('/', '\\')}"`);
  }
  return lines.join('\n');
}

// Pre-install cleanup of obsolete historical bundle payload (OBSOLETE_BUNDLE_FILES from
// bundle-assets.mjs), restricted to `$INSTDIR\Netmusic.vst3\Contents\...`.
export function renderNsisPreinstallCleanup(obsoleteFiles = OBSOLETE_BUNDLE_FILES) {
  const list = Array.isArray(obsoleteFiles) ? obsoleteFiles : [];
  const lines = [];
  for (const rel of list) {
    if (typeof rel !== 'string' || !rel.startsWith('Contents/')) {
      throw new PackageError(`NSIS 预清理路径必须以 Contents/ 开头（bundle 相对路径）：${JSON.stringify(rel)}`);
    }
    if (rel.includes('..') || rel.includes('\\')) {
      throw new PackageError(`NSIS 预清理路径非法（不允许 .. 或反斜杠）：${JSON.stringify(rel)}`);
    }
    assertSafeEntryName(rel);
    assertNsisPathSafe(rel, '预清理路径');
    lines.push(`Delete "$INSTDIR\\${BUNDLE_DIR_NAME}\\${rel.replaceAll('/', '\\')}"`);
  }
  return lines.join('\n');
}

// Builds the 15 placeholder values for scripts/installer/netmusic.nsi (all escaped for NSIS).
export function buildNsisTemplateVars({ plan, setupName, stageDir, outDir, layout = null }) {
  if (!plan || typeof plan.version !== 'string' || !/^\d+\.\d+\.\d+$/.test(plan.version)) {
    throw new PackageError(`版本号必须形如 major.minor.patch：${JSON.stringify(plan && plan.version)}`);
  }
  if (typeof setupName !== 'string' || !/^[A-Za-z0-9._-]+\.exe$/i.test(setupName)) {
    throw new PackageError(`安装器输出文件名非法：${JSON.stringify(setupName)}`);
  }
  if (typeof outDir !== 'string' || !outDir.trim()) {
    throw new PackageError('缺少安装器输出目录（OUT_FILE）');
  }
  if (typeof stageDir !== 'string' || !stageDir.trim()) {
    throw new PackageError('缺少暂存目录（NSIS_INSTALL_FILES）');
  }
  const resolvedLayout = layout || planInstallLayout(plan);
  const infoBeforeEsc = escapeNsisInfoBeforeText(renderInfoBefore(plan, setupName));
  if (infoBeforeEsc.length > 980) {
    throw new PackageError(
      `INFO_BEFORE_TEXT 转义后长度 ${infoBeforeEsc.length} 超过 980 字符上限（NSIS 默认字符串槽上限 1023 字符，超限会被静默截断），请精简 renderInfoBefore`,
    );
  }
  return {
    APP_ID: escapeNsisString(APP_ID, ' APP_ID'),
    APP_NAME: escapeNsisString(APP_NAME, ' APP_NAME'),
    APP_VERSION: escapeNsisString(plan.version, ' 版本号'),
    VERSION_QUAD: escapeNsisString(`${plan.version}.0`, ' 版本号'),
    APP_PUBLISHER: escapeNsisString(VENDOR, ' APP_PUBLISHER'),
    APP_PUBLISHER_URL: escapeNsisString('https://github.com/G1oow/Netmusic', ' APP_PUBLISHER_URL'),
    APP_COMMENTS: escapeNsisString(`${PROJECT_NAME} VST3：网易云音乐链接解析与本地节拍分析插件`, ' APP_COMMENTS'),
    UNINSTALL_DISPLAY_NAME: escapeNsisString(UNINSTALL_DISPLAY_NAME, ' UNINSTALL_DISPLAY_NAME'),
    SETUP_NAME: escapeNsisString(setupName, ' SETUP_NAME'),
    OUT_FILE: escapeNsisString(path.join(outDir, setupName), ' OUT_FILE'),
    ASSETS_DIR: escapeNsisString(NSIS_ASSETS_DIR, ' ASSETS_DIR'),
    INFO_BEFORE_TEXT: infoBeforeEsc,
    NSIS_INSTALL_FILES: renderNsisInstallFiles(resolvedLayout, stageDir),
    NSIS_UNINSTALL_DELETE_LINES: renderNsisUninstallDeleteLines(resolvedLayout),
    NSIS_PREINSTALL_CLEANUP: renderNsisPreinstallCleanup(),
  };
}

// Pure function: builds the NSIS script text from the template (scripts/installer/netmusic.nsi by
// default, or an in-memory templateText for offline self-tests) and the staged layout. Every
// placeholder must be one of the 15 declared keys, every declared key must be present, and no
// `{{...}}` may survive substitution.
export function renderNsisScript({ plan, setupName, stageDir, outDir, layout = null }, templateText = undefined) {
  const vars = buildNsisTemplateVars({ plan, setupName, stageDir, outDir, layout });
  const template =
    templateText === undefined || templateText === null
      ? fs.readFileSync(NSIS_TEMPLATE, 'utf8')
      : String(templateText);
  const tokens = new Set([...template.matchAll(/\{\{([^{}]*)\}\}/g)].map((m) => m[1]));
  for (const tok of tokens) {
    if (!Object.prototype.hasOwnProperty.call(vars, tok)) {
      throw new PackageError(`NSIS 脚本模板存在未知占位符：{{${tok}}}（只允许 15 个约定占位符）`);
    }
  }
  for (const key of NSIS_TEMPLATE_KEYS) {
    if (!tokens.has(key)) {
      throw new PackageError(`NSIS 脚本模板缺少占位符：{{${key}}}`);
    }
  }
  const out = substitute(template, vars);
  const leftover = /\{\{[^}]*\}\}/.exec(out) || /\{\{/.exec(out);
  if (leftover) {
    throw new PackageError(`NSIS 脚本渲染后仍残留未替换的占位符：${leftover[0]}`);
  }
  return out;
}

//--- packaging --------------------------------------------------------------------------------------
function sha256Buf(buf) {
  return crypto.createHash('sha256').update(buf).digest('hex');
}

function sha256File(file) {
  return sha256Buf(fs.readFileSync(file));
}

function tailText(text, max) {
  const s = String(text ?? '');
  return s.length <= max ? s : `…(已截断 ${s.length - max} 字符)…\n${s.slice(s.length - max)}`;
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
    throw new PackageError(
      `暂存目录内容与白名单不一致：\n  预期 ${expected.join(', ')}\n  实际 ${staged.join(', ')}`,
    );
  }
  return layout;
}

function toolchainDirFor(repoRoot) {
  const override = process.env.NETMUSIC_TOOLCHAIN_DIR;
  return override && override.trim() ? path.resolve(override) : path.join(repoRoot, '.toolchain');
}

function requireNsisCompiler(repoRoot) {
  const toolchainDir = toolchainDirFor(repoRoot);
  const makensis = path.join(toolchainDir, 'nsis', 'makensis.exe');
  const assetsDir = NSIS_ASSETS_DIR;
  const required = [
    ['NSIS 编译器 makensis.exe', makensis, '请先运行 node scripts/bootstrap-toolchain.mjs 安装工具链（nsis 组件）'],
    ['NSIS 安装脚本模板', NSIS_TEMPLATE, '请确认 scripts/installer/netmusic.nsi 已存在'],
    ['安装器图标 assets/netmusic.ico', path.join(assetsDir, 'netmusic.ico'), '请先运行 node scripts/installer/generate-assets.mjs 生成品牌资产'],
    ['安装器侧栏位图 assets/rail-vinyl.bmp', path.join(assetsDir, 'rail-vinyl.bmp'), '请先运行 node scripts/installer/generate-assets.mjs 生成品牌资产'],
  ];
  // 16 pre-rendered vinyl rotation frames (22.5 degree steps) unpacked next to rail-vinyl.bmp
  for (let i = 0; i < 16; i++) {
    required.push([
      `安装器侧栏旋转帧 assets/rail-vinyl-f${i}.bmp`,
      path.join(assetsDir, `rail-vinyl-f${i}.bmp`),
      '请先运行 node scripts/installer/generate-assets.mjs 生成品牌资产',
    ]);
  }
  const missing = [];
  for (const [label, file, hint] of required) {
    let okFile = false;
    try {
      const st = fs.statSync(file);
      okFile = st.isFile() && st.size > 0;
    } catch {
      okFile = false;
    }
    if (!okFile) missing.push(`  - 缺少或为空：${label}（${file}）\n    ${hint}`);
  }
  if (missing.length > 0) {
    throw new PackageError(
      `NSIS 打包环境不完整：\n${missing.join('\n')}\n` +
        '请先运行 node scripts/bootstrap-toolchain.mjs 与 node scripts/installer/generate-assets.mjs。',
    );
  }
  return { toolchainDir, makensis, assetsDir };
}

// Compiles the staged layout into <outDir>/<setupName> with NSIS (makensis) and writes the .sha256 file.
function buildSetupWithNsis({ plan, setupName, stageDir, outDir, repoRoot, layout }) {
  const { makensis } = requireNsisCompiler(repoRoot);
  const setupPath = path.join(outDir, setupName);
  const shaPath = `${setupPath}.sha256`;
  const tempDir = fs.mkdtempSync(path.join(os.tmpdir(), 'netmusic-nsis-'));
  try {
    const nsiText = renderNsisScript({ plan, setupName, stageDir, outDir, layout });
    const nsiPath = path.join(tempDir, 'Netmusic.nsi');
    fs.writeFileSync(nsiPath, `\uFEFF${nsiText}`, 'utf8');
    fs.mkdirSync(outDir, { recursive: true });
    console.log('[package] NSIS（makensis）编译中…');
    const res = spawnSync(makensis, ['/V2', nsiPath], {
      cwd: repoRoot,
      encoding: 'utf8',
      windowsHide: true,
      timeout: 300000,
      maxBuffer: 32 * 1024 * 1024,
    });
    if (res.error) throw new PackageError(`无法运行 NSIS 编译器 ${makensis}：${res.error.message}`);
    if (res.signal) throw new PackageError(`NSIS 编译器被信号 ${res.signal} 终止（可能超时 300000ms）`);
    const outTail =
      `--- stdout ---\n${tailText(res.stdout || '', 4000)}\n--- stderr ---\n${tailText(res.stderr || '', 4000)}`;
    if (res.status !== 0) {
      throw new PackageError(`NSIS 编译失败（exit ${res.status}）：\n${outTail}`);
    }
    if (!fs.existsSync(setupPath)) {
      throw new PackageError(`NSIS 未产出安装器 ${setupPath}：\n${outTail}`);
    }
    const setupBuf = fs.readFileSync(setupPath);
    if (setupBuf.length < 1024 || setupBuf.subarray(0, 2).toString('latin1') !== 'MZ') {
      throw new PackageError(`NSIS 产出的安装器不是有效的 PE 可执行文件：${setupPath}`);
    }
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
  } finally {
    fs.rmSync(tempDir, { recursive: true, force: true });
  }
}

//--- verification helpers ---------------------------------------------------------------------------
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

function regExec(args, timeoutMs = 30000) {
  const res = spawnSync('reg.exe', args, {
    encoding: 'utf8',
    maxBuffer: 16 * 1024 * 1024,
    windowsHide: true,
    timeout: timeoutMs,
  });
  if (res.error) {
    throw new PackageError(`无法运行 reg.exe ${args.join(' ')}：${res.error.message}`);
  }
  return res;
}

// reg.exe writes piped output in the console/ANSI code page on some systems and UTF-8 on others;
// decode as UTF-8 first and fall back to GBK when the bytes are not valid UTF-8.
function decodeRegText(buf) {
  if (!buf || buf.length === 0) return '';
  const utf8 = new TextDecoder('utf-8', { fatal: false }).decode(buf);
  if (!utf8.includes('\uFFFD')) return utf8;
  try {
    return new TextDecoder('gbk').decode(buf);
  } catch {
    return utf8;
  }
}

function regExecText(args, timeoutMs = 30000) {
  const res = spawnSync('reg.exe', args, {
    maxBuffer: 16 * 1024 * 1024,
    windowsHide: true,
    timeout: timeoutMs,
  });
  if (res.error) {
    throw new PackageError(`无法运行 reg.exe ${args.join(' ')}：${res.error.message}`);
  }
  return { status: res.status, text: `${decodeRegText(res.stdout)}${decodeRegText(res.stderr)}` };
}

function regKeyExists(key) {
  return regExec(['query', key, '/reg:64']).status === 0;
}

function regQueryText(key) {
  return regExecText(['query', key, '/s', '/reg:64']);
}

// Parses `reg query <key> /s` output into Map<full key path (lower-case HKEY_* form), values>.
function parseRegTree(text) {
  const map = new Map();
  let current = null;
  for (const raw of String(text || '').replaceAll('\r', '').split('\n')) {
    if (/^HKEY_/i.test(raw)) {
      current = raw.trim().toLowerCase();
      if (!map.has(current)) map.set(current, {});
    } else if (current) {
      const m = /^\s+(\S.*?)\s+(REG_[A-Z_]+)(?:\s+(.*))?$/.exec(raw);
      if (m) map.get(current)[m[1].trim()] = { type: m[2], data: (m[3] || '').trim() };
    }
  }
  return map;
}

function regFullPath(key) {
  const s = String(key).toLowerCase();
  if (s.startsWith('hkcu\\')) return `hkey_current_user\\${s.slice(5)}`;
  if (s.startsWith('hklm\\')) return `hkey_local_machine\\${s.slice(5)}`;
  return s;
}

function regQueryValuesDetailed(key) {
  const res = regExecText(['query', key, '/reg:64']);
  if (res.status !== 0) return null;
  const values = {};
  for (const line of res.text.replaceAll('\r', '').split('\n')) {
    const m = /^\s+(\S.*?)\s+(REG_[A-Z_]+)(?:\s+(.*))?$/.exec(line);
    if (m) values[m[1].trim()] = { type: m[2], data: (m[3] || '').trim() };
  }
  return values;
}

function regDword(entry) {
  if (!entry || entry.type !== 'REG_DWORD') return null;
  const m = /^0x([0-9a-f]+)$/i.exec(entry.data);
  return m ? parseInt(m[1], 16) : null;
}

// NSIS installers write /LOG text as UTF-16LE with BOM (or UTF-8); ANSI logs fall back to GBK.
// Accepts a file path or an in-memory Buffer.
export function readLogText(input) {
  let buf;
  if (typeof input === 'string') {
    if (!fs.existsSync(input)) return '';
    buf = fs.readFileSync(input);
  } else if (Buffer.isBuffer(input)) {
    buf = input;
  } else if (input instanceof Uint8Array) {
    buf = Buffer.from(input);
  } else {
    return '';
  }
  if (buf.length >= 2 && buf[0] === 0xff && buf[1] === 0xfe) {
    return buf.subarray(2).toString('utf16le');
  }
  if (buf.length >= 3 && buf[0] === 0xef && buf[1] === 0xbb && buf[2] === 0xbf) {
    return buf.subarray(3).toString('utf8');
  }
  const utf8 = buf.toString('utf8');
  if (utf8.includes('\uFFFD')) {
    try {
      return new TextDecoder('gbk').decode(buf);
    } catch {
      return utf8;
    }
  }
  return utf8;
}

function dirTreeSnapshot(dir) {
  try {
    if (!fs.existsSync(dir)) return 'missing';
    const files = collectFiles(dir);
    const lines = files.map((rel) => {
      const st = fs.statSync(path.join(dir, ...rel.split('/')));
      return `${rel}:${st.size}`;
    });
    return `exists\n${lines.join('\n')}`;
  } catch (err) {
    return `error:${err.message}`;
  }
}

// Read-only snapshot of the real (production) environment that verifyPackage must never change:
// the old Inno `_is1` uninstall keys (HKCU/HKLM), the real NSIS uninstall keys (HKCU/HKLM), the
// real FL Studio search-path key and the real old install directory. Compared before/after.
function takeRealEnvSnapshot() {
  const items = [
    ['HKCU 旧 Inno 卸载键 Netmusic.VST3.G1oow_is1', REAL_UNINSTALL_KEY_IS1_HKCU],
    ['HKLM 旧 Inno 卸载键 Netmusic.VST3.G1oow_is1', REAL_UNINSTALL_KEY_IS1_HKLM],
    ['HKCU NSIS 卸载键 Netmusic.VST3.G1oow', REAL_UNINSTALL_KEY_NSIS_HKCU],
    ['HKLM NSIS 卸载键 Netmusic.VST3.G1oow', REAL_UNINSTALL_KEY_NSIS_HKLM],
    ['HKCU FL 搜索路径 Image-Line', REAL_FL_SEARCH_PATHS_KEY],
  ].map(([label, key]) => {
    const res = regExecText(['query', key, '/s', '/reg:64']);
    return { label, value: `exit=${res.status}\n${res.text}` };
  });
  items.push({
    label: `真实旧安装目录 ${REAL_FL_INSTALL_DIR}`,
    value: dirTreeSnapshot(REAL_FL_INSTALL_DIR),
  });
  // Real Start Menu: only Netmusic-related entries (never hash the whole Programs tree, the
  // user may install unrelated software between the two snapshots).
  const startMenuRoots = [
    ['用户', process.env.APPDATA || '', path.join(process.env.APPDATA || '', 'Microsoft', 'Windows', 'Start Menu', 'Programs')],
    ['公共', process.env.ProgramData || '', path.join(process.env.ProgramData || '', 'Microsoft', 'Windows', 'Start Menu', 'Programs')],
  ];
  const startMenuLines = [];
  for (const [label, base, root] of startMenuRoots) {
    if (!base) {
      startMenuLines.push(`${label}: (env missing)`);
      continue;
    }
    const netmusicDir = path.join(root, 'Netmusic');
    if (fs.existsSync(netmusicDir)) {
      const entries = [];
      const walk = (dir, prefix) => {
        for (const ent of fs.readdirSync(dir, { withFileTypes: true }).sort((a, b) => a.name.localeCompare(b.name))) {
          const rel = prefix ? `${prefix}/${ent.name}` : ent.name;
          const p = path.join(dir, ent.name);
          if (ent.isDirectory()) walk(p, rel);
          else entries.push(`${rel}:${fs.statSync(p).size}`);
        }
      };
      walk(netmusicDir, '');
      startMenuLines.push(`${label}: Netmusic dir exists [${entries.join(', ')}]`);
    } else {
      startMenuLines.push(`${label}: Netmusic dir missing`);
    }
    const topEntries = fs.existsSync(root)
      ? fs.readdirSync(root).filter((n) => /netmusic/i.test(n)).sort()
      : [];
    startMenuLines.push(`${label}: top-level Netmusic entries [${topEntries.join(', ')}]`);
  }
  items.push({ label: '真实开始菜单 Netmusic 相关条目', value: startMenuLines.join('\n') });
  // Real runtime data dir: metadata only (relative path + size + mtime), never file contents
  // because config.json holds the plaintext login cookie.
  const realDataDir = path.join(process.env.LOCALAPPDATA || '', 'NetmusicVST');
  let dataValue = 'missing';
  if (process.env.LOCALAPPDATA && fs.existsSync(realDataDir)) {
    const lines = [];
    const walk = (dir, prefix) => {
      for (const ent of fs.readdirSync(dir, { withFileTypes: true }).sort((a, b) => a.name.localeCompare(b.name))) {
        const rel = prefix ? `${prefix}/${ent.name}` : ent.name;
        const p = path.join(dir, ent.name);
        if (ent.isDirectory()) walk(p, rel);
        else {
          const st = fs.statSync(p);
          lines.push(`${rel}:${st.size}:${Math.floor(st.mtimeMs)}`);
        }
      }
    };
    walk(realDataDir, '');
    dataValue = `exists\n${lines.join('\n')}`;
  }
  items.push({ label: `真实运行时数据目录 ${realDataDir}（仅元数据）`, value: dataValue });
  return items;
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

//--- verification -------------------------------------------------------------------------------------
// Runs the full sandbox verification against the freshly built NSIS installer. Every installer and
// uninstaller call uses dedicated HKCU sandbox keys (/UNINSTALLSUBKEY, /PREVSUBKEY, /FLREGKEY) and
// temporary directories under verifyRoot, so the real installation (old Inno `_is1` keys, real FL
// search paths, G:\FL26\Plugins\Netmusic) is only ever read. A before/after `reg query` snapshot of
// the real keys proves zero intrusion.
function verifyPackage({ plan, setupPath, shaPath, setupName, repoRoot, probeExe, nettestExe }) {
  // 1) .sha256 text and PE header of the compiled NSIS installer.
  const setupBuf = fs.readFileSync(setupPath);
  const setupHash = sha256Buf(setupBuf);
  const shaText = fs.readFileSync(shaPath, 'utf8').trim();
  if (shaText !== `${setupHash}  ${setupName}`) {
    throw new PackageError(
      `.sha256 校验文件与安装包不一致：\n  文件 ${shaText}\n  实际 ${setupHash}  ${setupName}`,
    );
  }
  if (setupBuf.length < 1024 || setupBuf.subarray(0, 2).toString('latin1') !== 'MZ') {
    throw new PackageError(`安装器不是有效的 PE 可执行文件：${setupPath}`);
  }

  const layout = planInstallLayout(plan);
  const expected = expectedInstallFiles(plan, repoRoot, setupName, layout);
  const expectedPaths = [...layout.paths].sort();

  const verifyRoot = fs.mkdtempSync(path.join(os.tmpdir(), 'netmusic-pkg-verify-'));
  // Unique sandbox names for this verifyPackage run; never the production key names.
  const suffix = `${process.pid}.${crypto.randomBytes(4).toString('hex')}`;
  const currentSubKey = `${APP_ID}.Verify.${suffix}`;
  const prevSubKey = `${APP_ID}.VerifyPrev.${suffix}`;
  const flTestRoot = `SOFTWARE\\NetmusicVST.VerifyTest.${suffix}`;
  const flBaseKey = `${flTestRoot}\\Plugin search paths`;
  const sandboxUninstallKey = `${HKCU_UNINSTALL_ROOT}\\${currentSubKey}`;
  const sandboxPrevUninstallKey = `${HKCU_UNINSTALL_ROOT}\\${prevSubKey}`;
  const flListKey = `HKCU\\${flBaseKey}\\List`;
  let modelTestExe = null;
  let mainErr = null;
  let snapshotBefore = null;
  try {
    // 2) Sandbox safety: the sandbox keys must not exist beforehand; snapshot the real environment.
    for (const key of [sandboxUninstallKey, sandboxPrevUninstallKey, `HKCU\\${flTestRoot}`]) {
      if (regKeyExists(key)) {
        throw new PackageError(`沙箱测试注册表键已存在，拒绝运行以免覆盖或污染：${key}`);
      }
    }
    snapshotBefore = takeRealEnvSnapshot();
    console.log(
      '[verify] 已记录真实环境只读快照（旧 Inno 卸载键、真实 NSIS 卸载键、FL 搜索路径、旧安装目录、真实开始菜单 Netmusic 条目与真实运行时数据目录元数据）',
    );

    const baseEnv = { ...process.env };
    for (const k of ['NETMUSIC_DATA_DIR', 'NETMUSIC_MODELS_DIR', 'NETMUSIC_ONNXRUNTIME_DLL', 'NETMUSIC_EDITOR_TEST']) {
      delete baseEnv[k];
    }
    if ('NETMUSIC_MODELS_DIR' in baseEnv || 'NETMUSIC_ONNXRUNTIME_DLL' in baseEnv) {
      throw new PackageError('无法从子进程环境中移除 NETMUSIC_MODELS_DIR / NETMUSIC_ONNXRUNTIME_DLL');
    }
    const dataDir = path.join(verifyRoot, 'data-dir');
    const installEnv = { ...baseEnv, NETMUSIC_DATA_DIR: dataDir };

    // Spawn a command through `cmd.exe /d /s /c` with a verbatim, explicitly quoted command line.
    // Node's default argv quoting wraps a whole `/DIR=<path with spaces>` argument in quotes,
    // which NSIS `${GetOptions}`-style parsers do not see; the documented `/DIR="<dir>"` form
    // does (verified against a minimal NSIS script with Chinese + space paths).
    const assertCmdToken = (token, what) => {
      const s = String(token);
      if (/["%\r\n\0]/.test(s)) {
        throw new PackageError(`${what}含非法字符（不允许 "、%、换行或 NUL）：${JSON.stringify(s)}`);
      }
      return s;
    };
    const quoteCmdValue = (value, what) => `"${assertCmdToken(value, what)}"`;
    const spawnCmdLine = (exe, argLine, { timeoutMs, env = installEnv }) => {
      const exePath = assertCmdToken(exe, '可执行文件路径');
      const inner = `"${exePath}"${argLine ? ` ${argLine}` : ''}`;
      const wrapped = `"${inner}"`;
      return spawnSync(process.env.ComSpec || 'cmd.exe', ['/d', '/s', '/c', wrapped], {
        encoding: 'utf8',
        env,
        windowsHide: true,
        timeout: timeoutMs,
        maxBuffer: 32 * 1024 * 1024,
        windowsVerbatimArguments: true,
      });
    };
    const runCmdLine = (exe, argLine, { label, logFile = null, timeoutMs, env = installEnv }) => {
      const res = spawnCmdLine(exe, argLine, { timeoutMs, env });
      if (res.error) throw new PackageError(`无法运行${label} ${exe}：${res.error.message}`);
      if (res.signal) {
        throw new PackageError(`${label}被信号 ${res.signal} 终止（可能超时 ${timeoutMs}ms）`);
      }
      if (res.status !== 0) {
        const logTail = logFile && fs.existsSync(logFile) ? tailText(readLogText(logFile), 4000) : '(无日志)';
        const outTail = tailText(`${res.stdout || ''}${res.stderr || ''}`, 2000);
        throw new PackageError(`${label}失败（exit ${res.status}）：\n${outTail}\n--- 安装器日志尾部 ---\n${logTail}`);
      }
      return res;
    };
    // Sandbox Start Menu root for every verifyPackage install: the uninstall shortcut must land
    // under verifyRoot and never in the real Start Menu.
    const smRoot = path.join(verifyRoot, 'sm-sandbox');
    const installArgs = (
      dir,
      logFile,
      { uninstallSubKey = currentSubKey, prevSubKeyArg = null, noFlPath = false, smDir = smRoot, noShortcuts = false, dataDir = null } = {},
    ) => {
      const parts = [
        '/S',
        '/VERYSILENT',
        '/SUPPRESSMSGBOXES',
        '/NORESTART',
        '/CURRENTUSER',
        `/UNINSTALLSUBKEY=${assertCmdToken(uninstallSubKey, '沙箱卸载子键')}`,
      ];
      if (prevSubKeyArg) parts.push(`/PREVSUBKEY=${assertCmdToken(prevSubKeyArg, '沙箱迁移卸载子键')}`);
      if (noFlPath) parts.push('/NOFLPATH=1');
      parts.push(`/FLREGKEY=${quoteCmdValue(flBaseKey, '沙箱 FL 注册表根键')}`);
      parts.push(`/DIR=${quoteCmdValue(dir, '安装目录')}`);
      parts.push(`/STARTMENUDIR=${quoteCmdValue(smDir, '沙箱开始菜单目录')}`);
      if (noShortcuts) parts.push('/NOSHORTCUTS=1');
      if (dataDir) parts.push(`/DATADIR=${quoteCmdValue(dataDir, '沙箱数据目录')}`);
      if (logFile) parts.push(`/LOG=${quoteCmdValue(logFile, '安装日志路径')}`);
      return parts.join(' ');
    };
    const uninstallArgs = (keyName, logFile, { cleanUserData = false, dataDir = null } = {}) =>
      [
        '/S',
        '/VERYSILENT',
        '/SUPPRESSMSGBOXES',
        '/NORESTART',
        '/CURRENTUSER',
        `/UNINSTALLSUBKEY=${assertCmdToken(keyName, '卸载子键')}`,
        cleanUserData ? '/CLEANUSERDATA=1' : '',
        dataDir ? `/DATADIR=${quoteCmdValue(dataDir, '沙箱数据目录')}` : '',
        logFile ? `/LOG=${quoteCmdValue(logFile, '卸载日志路径')}` : '',
      ]
        .filter(Boolean)
        .join(' ');

    const regAdd = (key, name, type, data) => {
      const res = regExec(['add', key, '/v', name, '/t', type, '/d', String(data), '/f', '/reg:64']);
      if (res.status !== 0) {
        throw new PackageError(
          `reg add 失败：${key} ${name}=${JSON.stringify(String(data))}：${(res.stderr || res.stdout || '').trim() || `exit ${res.status}`}`,
        );
      }
    };
    const regDeleteTree = (key) => {
      regExec(['delete', key, '/f', '/reg:64']);
    };

    const assertTreeAt = (dir, phase, extraAllowed = []) => {
      const files = collectFiles(dir);
      const expectAll = [...expectedPaths, 'Uninstall.exe', ...extraAllowed].sort();
      if (JSON.stringify(files) !== JSON.stringify(expectAll)) {
        throw new PackageError(
          `${phase}：安装目录文件清单与预期不一致：\n  预期 ${expectAll.join(', ')}\n  实际 ${files.join(', ')}`,
        );
      }
      for (const rel of expectedPaths) {
        const data = fs.readFileSync(path.join(dir, ...rel.split('/')));
        const exp = expected.get(rel);
        if (data.length !== exp.size || sha256Buf(data) !== exp.sha256) {
          throw new PackageError(`${phase}：已安装文件与源不一致：${rel}`);
        }
      }
      const unBuf = fs.readFileSync(path.join(dir, 'Uninstall.exe'));
      if (unBuf.length < 1024 || unBuf.subarray(0, 2).toString('latin1') !== 'MZ') {
        throw new PackageError(`${phase}：安装目录中的 Uninstall.exe 不是有效的 PE 可执行文件`);
      }
    };
    const waitForUninstall = (installDir, keyName, label) => {
      const key = `${HKCU_UNINSTALL_ROOT}\\${keyName}`;
      const leftover = () => {
        const out = [];
        if (fs.existsSync(path.join(installDir, 'Uninstall.exe'))) out.push('Uninstall.exe');
        if (regKeyExists(key)) out.push(`卸载注册项 ${key}`);
        if (fs.existsSync(path.join(smRoot, 'Netmusic'))) out.push('沙箱开始菜单 Netmusic 目录');
        for (const rel of layout.paths) {
          if (fs.existsSync(path.join(installDir, ...rel.split('/')))) out.push(rel);
        }
        return out;
      };
      if (!waitUntil(() => leftover().length === 0, UNINSTALL_WAIT_MS, 250)) {
        throw new PackageError(
          `${label}：卸载后 ${UNINSTALL_WAIT_MS / 1000} 秒内未完成清理，残留：${leftover().join('、') || '(未知)'}`,
        );
      }
    };
    const runUninstall = (installDir, keyName, logFile, label, opts = {}) => {
      const uninstaller = path.join(installDir, 'Uninstall.exe');
      if (!fs.existsSync(uninstaller)) throw new PackageError(`${label}：安装目录缺少卸载程序 Uninstall.exe`);
      runCmdLine(uninstaller, uninstallArgs(keyName, logFile, opts), {
        label,
        logFile,
        timeoutMs: UNINSTALL_TIMEOUT_MS,
      });
      waitForUninstall(installDir, keyName, label);
    };
    const runTool = (exe, args, { label, timeoutMs, env = baseEnv, maxBuffer = 16 * 1024 * 1024 }) => {
      const res = spawnSync(exe, args, {
        encoding: 'utf8',
        env,
        windowsHide: true,
        timeout: timeoutMs,
        maxBuffer,
      });
      if (res.error) throw new PackageError(`无法运行${label} ${exe}：${res.error.message}`);
      if (res.signal) throw new PackageError(`${label}被信号 ${res.signal} 终止（可能超时 ${timeoutMs}ms）`);
      return res;
    };

    // 3) Silent install into a custom directory whose path contains Chinese and spaces.
    console.log('[verify] 静默安装到自定义目录（沙箱卸载键 + 沙箱 FL 注册表根键）…');
    const parentDir = path.join(verifyRoot, '自定义 安装 目录');
    const installDir = path.join(parentDir, setupName.replace(/\.exe$/i, ''));
    if (fs.existsSync(installDir)) throw new PackageError(`校验用临时安装目录不应预先存在：${installDir}`);
    const installLog = path.join(verifyRoot, 'install.log');
    runCmdLine(setupPath, installArgs(installDir, installLog), {
      label: '静默安装到自定义目录',
      logFile: installLog,
      timeoutMs: INSTALL_TIMEOUT_MS,
    });

    const uninstallKeyValues = regQueryValuesDetailed(sandboxUninstallKey);
    if (!uninstallKeyValues) {
      throw new PackageError(`静默安装后未写入沙箱卸载注册项 ${sandboxUninstallKey}（Windows「应用和功能」集成缺失）`);
    }
    const expectedUninstaller = path.join(installDir, 'Uninstall.exe');
    const uninstallString = (uninstallKeyValues.UninstallString || {}).data || '';
    const uninstallStringLower = uninstallString.toLowerCase();
    if (!normalizeDir(uninstallString).includes(normalizeDir(expectedUninstaller))) {
      throw new PackageError(
        `卸载注册项的 UninstallString 未指向安装目录下的 Uninstall.exe：\n  实际 ${uninstallString}\n  预期包含 ${expectedUninstaller}`,
      );
    }
    if (!uninstallStringLower.includes(`/uninstallsubkey=${currentSubKey.toLowerCase()}`)) {
      throw new PackageError(
        `UninstallString 缺少沙箱卸载子键参数 /UNINSTALLSUBKEY=${currentSubKey}：\n  实际 ${uninstallString}`,
      );
    }
    if (!uninstallStringLower.includes('/currentuser')) {
      throw new PackageError(`UninstallString 缺少模式参数 /CURRENTUSER：\n  实际 ${uninstallString}`);
    }
    const quietUninstallString = (uninstallKeyValues.QuietUninstallString || {}).data || '';
    if (!quietUninstallString.trim()) {
      throw new PackageError('卸载注册项缺少 QuietUninstallString');
    }
    const quietTokens = quietUninstallString.split(/\s+/).map((t) => t.toUpperCase());
    if (!quietTokens.some((t) => t === '/S' || t === '/SILENT' || t === '/VERYSILENT')) {
      throw new PackageError(`QuietUninstallString 缺少静默参数（/S 或 /VERYSILENT）：\n  实际 ${quietUninstallString}`);
    }
    if (!quietUninstallString.toLowerCase().includes(`/uninstallsubkey=${currentSubKey.toLowerCase()}`)) {
      throw new PackageError(
        `QuietUninstallString 缺少沙箱卸载子键参数 /UNINSTALLSUBKEY=${currentSubKey}：\n  实际 ${quietUninstallString}`,
      );
    }
    if (!normalizeDir(quietUninstallString).includes(normalizeDir(expectedUninstaller))) {
      throw new PackageError(`QuietUninstallString 未指向 ${expectedUninstaller}：\n  实际 ${quietUninstallString}`);
    }
    const installLocation = (uninstallKeyValues.InstallLocation || {}).data || '';
    if (normalizeDir(installLocation) !== normalizeDir(installDir)) {
      throw new PackageError(
        `卸载注册项的 InstallLocation 与安装目录不一致：\n  实际 ${installLocation}\n  预期 ${installDir}`,
      );
    }
    const displayVersion = (uninstallKeyValues.DisplayVersion || {}).data || '';
    if (displayVersion !== plan.version) {
      throw new PackageError(`卸载注册项的 DisplayVersion 与 VERSION 不一致：实际 ${displayVersion}，预期 ${plan.version}`);
    }
    const installMode = regDword(uninstallKeyValues.InstallMode);
    if (installMode !== 0) {
      throw new PackageError(
        `卸载注册项的 InstallMode 应为 DWORD 0（当前用户安装）：实际 ${JSON.stringify(uninstallKeyValues.InstallMode)}`,
      );
    }
    assertTreeAt(installDir, '静默安装后');

    // Models live inside the plugin bundle (Contents\Resources); no external model\ directory.
    const bundleDir = path.join(installDir, BUNDLE_DIR_NAME);
    const binDir = path.join(bundleDir, 'Contents', 'x86_64-win');
    const resourcesDir = path.join(bundleDir, 'Contents', 'Resources');
    if (!fs.existsSync(resourcesDir)) throw new PackageError('安装后的插件 bundle 缺少 Contents\\Resources 目录');
    if (fs.existsSync(path.join(installDir, 'model'))) {
      throw new PackageError('安装目录不应出现顶层 model\\ 目录（模型已放回插件 bundle 的 Contents\\Resources）');
    }
    if (fs.existsSync(path.join(installDir, '.netmusic-install.json'))) {
      throw new PackageError('安装目录不应包含旧版 .netmusic-install.json 安装清单');
    }
    for (const legacy of ['unins000.exe', 'unins000.dat', 'unins000.msg']) {
      if (fs.existsSync(path.join(installDir, legacy))) {
        throw new PackageError(`安装目录不应残留旧 Inno 卸载器文件：${legacy}（卸载由 Uninstall.exe 完成）`);
      }
    }
    for (const obsolete of OBSOLETE_BUNDLE_FILES) {
      if (fs.existsSync(path.join(bundleDir, ...obsolete.split('/')))) {
        throw new PackageError(`安装目录不应包含已废弃的历史模型/许可：${BUNDLE_DIR_NAME}/${obsolete}`);
      }
    }
    const installedModels = fs
      .readdirSync(resourcesDir)
      .filter((n) => /\.onnx$/i.test(n))
      .sort();
    const expectedModels = plan.activeModelAssets.map((a) => a.name).sort();
    if (JSON.stringify(installedModels) !== JSON.stringify(expectedModels)) {
      throw new PackageError(
        `插件 bundle 的 Contents\\Resources 下模型文件与清单不一致：\n  预期 ${expectedModels.join(', ')}\n  实际 ${installedModels.join(', ') || '(无)'}`,
      );
    }
    for (const a of plan.activeModelAssets) {
      const p = path.join(bundleDir, ...a.bundleTarget.split('/'));
      const data = fs.readFileSync(p);
      if (data.length !== a.size || sha256Buf(data) !== a.sha256) {
        throw new PackageError(`模型文件未按固定哈希安装到 ${BUNDLE_DIR_NAME}/${a.bundleTarget}`);
      }
    }
    for (const a of plan.activeRuntimeAssets) {
      const p = path.join(bundleDir, ...a.bundleTarget.split('/'));
      const data = fs.readFileSync(p);
      if (data.length !== a.size || sha256Buf(data) !== a.sha256) {
        throw new PackageError(`运行时资产未按固定哈希安装到位：${BUNDLE_DIR_NAME}/${a.bundleTarget}`);
      }
    }
    const licenseDir = path.join(bundleDir, ...LICENSES_DIR_REL.split('/'));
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
    const pluginInstalled = path.join(binDir, `${PROJECT_NAME}.vst3`);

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
      '/VERYSILENT',
      '/CURRENTUSER',
      '/DIR',
      'plugclass',
      'MUSIC_U',
      '8821',
      'SmartScreen',
      '未声明开源许可证',
      'Contents\\Resources',
      'Uninstall.exe',
      '应用和功能',
      '安装的应用',
      '卸载 Netmusic VST3',
      '/S /CURRENTUSER',
      '/S /ALLUSERS',
      '/NOSHORTCUTS=1',
      'Remove-Item',
      '1223',
      'NetmusicVST',
      DEFAULT_INSTALL_DIR_ADMIN,
      DEFAULT_INSTALL_DIR_USER,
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

    // 4) Smoke-test the installed module with probe.exe (isolated data dir).
    if (!fs.existsSync(probeExe)) {
      throw new PackageError(`缺少冒烟宿主 ${probeExe}（请先运行 node scripts/build.mjs）`);
    }
    console.log('[verify] probe 冒烟测试…');
    const probe = runTool(probeExe, [pluginInstalled], {
      label: 'probe 冒烟测试',
      timeoutMs: TOOL_TIMEOUT_MS,
      env: installEnv,
    });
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
    assertTreeAt(installDir, 'probe 冒烟测试后');

    // 5) Runtime data-directory derivation on the installed layout (stray AGENTS.md in ancestors).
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
      const paths = runTool(nettestExe, ['paths', '--module-dir', binDir], {
        label: 'nettest paths',
        timeoutMs: TOOL_TIMEOUT_MS,
      });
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
      const pathsOverride = runTool(nettestExe, ['paths', '--module-dir', binDir], {
        label: 'nettest paths（NETMUSIC_DATA_DIR 覆盖）',
        timeoutMs: TOOL_TIMEOUT_MS,
        env: { ...baseEnv, NETMUSIC_DATA_DIR: overrideDir },
      });
      const kvOverride = parseKeyValues(pathsOverride.stdout || '');
      if (pathsOverride.status !== 0 || normalizeDir(kvOverride.dataDir) !== normalizeDir(overrideDir)) {
        throw new PackageError('NETMUSIC_DATA_DIR 覆盖在安装路径下未生效');
      }
    } finally {
      for (const f of strayAgentFiles) fs.rmSync(f, { force: true });
    }

    // 6) Model resolution + real ONNX inference from the bundle's Contents\Resources directory.
    const modelNames = plan.activeModelAssets.map((a) => a.name);
    if (modelNames.length === 0) throw new PackageError('安装布局缺少模型资产，无法验证 bundle 内模型加载');
    const expectedModelDir = path.join(bundleDir, 'Contents', 'Resources');
    console.log('[verify] 模型解析与真实推理…');
    for (const name of modelNames) {
      const mp = runTool(nettestExe, ['modelpath', '--module-dir', binDir, name], {
        label: 'nettest modelpath',
        timeoutMs: TOOL_TIMEOUT_MS,
      });
      const mkv = parseKeyValues(mp.stdout || '');
      const want = path.join(expectedModelDir, name);
      if (mp.status !== 0 || mkv.found !== 'true' || normalizeDir(mkv.path) !== normalizeDir(want)) {
        throw new PackageError(
          `模型路径解析失败（应解析到插件 bundle 内的 ${want}）：\n  实际 found=${mkv.found || '(空)'} path=${mkv.path || '(空)'}\n${mp.stderr || ''}`,
        );
      }
    }
    const emptyModelDir = path.join(verifyRoot, 'empty-models');
    fs.mkdirSync(emptyModelDir, { recursive: true });
    const mpExclusive = runTool(nettestExe, ['modelpath', '--module-dir', binDir, modelNames[0]], {
      label: 'nettest modelpath（NETMUSIC_MODELS_DIR 独占）',
      timeoutMs: TOOL_TIMEOUT_MS,
      env: { ...baseEnv, NETMUSIC_MODELS_DIR: emptyModelDir },
    });
    const mkvExclusive = parseKeyValues(mpExclusive.stdout || '');
    if (mpExclusive.status !== 0 || mkvExclusive.found !== 'false') {
      throw new PackageError(
        `NETMUSIC_MODELS_DIR 设置后应独占生效（不再回退 bundle 内的 Contents\\Resources）：\n${mpExclusive.stdout || ''}${mpExclusive.stderr || ''}`,
      );
    }
    // The model test host must sit next to onnxruntime.dll so the runtime loads from the module dir.
    modelTestExe = path.join(binDir, 'nettest-modeltest.exe');
    fs.copyFileSync(nettestExe, modelTestExe);
    const lowerModelNames = new Set(modelNames.map((n) => n.toLowerCase()));
    const hasBothRealModels = lowerModelNames.has('beat_this_small0.onnx') && lowerModelNames.has('drone-v2.onnx');
    const modelInstallArgs = ['modelinstalltest', '--expect-model-dir', expectedModelDir];
    if (hasBothRealModels) {
      const analyzeDir = path.join(verifyRoot, 'model-wav');
      fs.mkdirSync(analyzeDir, { recursive: true });
      modelInstallArgs.push('--analyze-dir', analyzeDir);
    }
    modelInstallArgs.push(...modelNames);
    const mi = runTool(modelTestExe, modelInstallArgs, {
      label: 'modelinstalltest',
      timeoutMs: MODEL_TEST_TIMEOUT_MS,
      env: { ...installEnv },
    });
    if (mi.status !== 0 || !(mi.stdout || '').includes('modelinstalltest=ok')) {
      throw new PackageError(`modelinstalltest 失败（exit ${mi.status}）：\n${mi.stdout || ''}${mi.stderr || ''}`);
    }
    fs.rmSync(modelTestExe, { force: true });
    modelTestExe = null;
    assertTreeAt(installDir, '模型路径与推理验证后');

    // 7) Overwrite install: a second silent run over the same directory keeps user files, removes
    //    obsolete historical payload (preinstall cleanup snippet) and reinstalls cleanly.
    console.log('[verify] 覆盖安装（保留用户文件 + 预清理废弃历史文件）…');
    const userBefore = path.join(installDir, 'user-before-reinstall.txt');
    fs.writeFileSync(userBefore, 'user file that a reinstall must keep\n', 'utf8');
    const plantedObsolete = [];
    for (const obsolete of OBSOLETE_BUNDLE_FILES) {
      const p = path.join(bundleDir, ...obsolete.split('/'));
      fs.mkdirSync(path.dirname(p), { recursive: true });
      fs.writeFileSync(p, 'obsolete historical payload planted before reinstall\n', 'utf8');
      plantedObsolete.push(p);
    }
    const reinstallLog = path.join(verifyRoot, 'reinstall.log');
    runCmdLine(setupPath, installArgs(installDir, reinstallLog), {
      label: '覆盖安装',
      logFile: reinstallLog,
      timeoutMs: INSTALL_TIMEOUT_MS,
    });
    assertTreeAt(installDir, '覆盖安装后', ['user-before-reinstall.txt']);
    for (const p of plantedObsolete) {
      if (fs.existsSync(p)) {
        throw new PackageError(`覆盖安装未清理已废弃的历史文件：${p}`);
      }
    }
    if (fs.readFileSync(userBefore, 'utf8') !== 'user file that a reinstall must keep\n') {
      throw new PackageError('覆盖安装改写了安装目录中的用户文件');
    }

    // 8) Uninstall safety (NSIS Uninstall.exe): removes installed files, keeps user files, drops
    //    the sandbox key. The NSIS uninstaller may hand off to a copy of itself, so wait with a
    //    bounded poll until Uninstall.exe, the uninstall key and every payload file are gone.
    console.log('[verify] 卸载安全性（Uninstall.exe 自拷贝用有界轮询等待）…');
    const userKeep = path.join(installDir, 'user-keep.txt');
    const userExtra = path.join(resourcesDir, 'user-extra.txt');
    fs.writeFileSync(userKeep, 'user file that uninstall must keep\n', 'utf8');
    fs.writeFileSync(userExtra, 'user bundle extra file that uninstall must keep\n', 'utf8');
    const uninsLog = path.join(verifyRoot, 'uninstall.log');
    runUninstall(installDir, currentSubKey, uninsLog, '静默卸载');
    for (const f of [userKeep, userExtra, userBefore]) {
      if (!fs.existsSync(f)) throw new PackageError(`卸载错误删除了用户额外文件：${f}`);
    }
    fs.rmSync(userKeep, { force: true });
    fs.rmSync(userExtra, { force: true });
    fs.rmSync(userBefore, { force: true });
    fs.rmSync(installDir, { recursive: true, force: true });

    // 9) FL Studio search-path sandbox: seed a clean List (builtin VST3 slot 0, builtin VST2 slot
    //    1, idle custom slot 2) and verify idle-slot reuse, untouched custom=0 slots and exact
    //    rollback of slot 2 on uninstall.
    console.log('[verify] FL 搜索路径沙箱种子与卸载回滚…');
    regDeleteTree(`HKCU\\${flTestRoot}`);
    regAdd(flListKey, 'Count', 'REG_DWORD', '2');
    const seedSlots = [
      { idx: '0', custom: '0', path: 'C:\\Program Files\\Common Files\\VST3\\', plugclass: '7', selected: '1' },
      { idx: '1', custom: '0', path: 'C:\\Program Files\\Common Files\\Steinberg\\VST2\\', plugclass: '0', selected: '1' },
      { idx: '2', custom: '1', path: '', plugclass: '0', selected: '0' },
    ];
    for (const s of seedSlots) {
      const k = `${flListKey}\\${s.idx}`;
      regAdd(k, 'custom', 'REG_DWORD', s.custom);
      regAdd(k, 'path', 'REG_SZ', s.path);
      regAdd(k, 'plugclass', 'REG_DWORD', s.plugclass);
      regAdd(k, 'selected', 'REG_DWORD', s.selected);
    }
    const slotPath = (idx) => `${regFullPath(flListKey)}\\${idx}`;
    const getSlot = (tree, idx) => tree.get(slotPath(idx)) || null;
    const assertSlotValues = (tree, idx, want, phase) => {
      const got = getSlot(tree, idx);
      if (!got) throw new PackageError(`${phase}：FL List 缺少槽位子键 ${idx}（不得删除数字子键）`);
      const gotNames = Object.keys(got).sort();
      const wantNames = Object.keys(want).sort();
      if (JSON.stringify(gotNames) !== JSON.stringify(wantNames)) {
        throw new PackageError(
          `${phase}：FL 槽位 ${idx} 的值集合与预期不一致：预期 ${wantNames.join(', ')}，实际 ${gotNames.join(', ')}`,
        );
      }
      for (const [name, exp] of Object.entries(want)) {
        const g = got[name];
        if (g.type !== exp.type || g.data.toLowerCase() !== String(exp.data).toLowerCase()) {
          throw new PackageError(
            `${phase}：FL 槽位 ${idx} 的 ${name} 与预期不一致：预期 ${exp.type}=${exp.data}，实际 ${g.type}=${g.data}`,
          );
        }
      }
    };
    const flSeedTree = parseRegTree(regQueryText(`HKCU\\${flBaseKey}`).text);
    for (const idx of ['0', '1', '2']) {
      if (!getSlot(flSeedTree, idx)) throw new PackageError(`FL 沙箱种子槽位 ${idx} 写入后不存在`);
    }
    const flCountBefore = (flSeedTree.get(regFullPath(flListKey)) || {}).Count || null;
    if (!flCountBefore || flCountBefore.type !== 'REG_DWORD' || regDword(flCountBefore) !== 2) {
      throw new PackageError('FL 沙箱种子 Count 未按预期写入（DWORD 2）');
    }
    const flParent = path.join(verifyRoot, 'FL 种子 安装目录');
    const flInstallDir = path.join(flParent, 'Netmusic');
    const flInstallLog = path.join(verifyRoot, 'fl-install.log');
    runCmdLine(setupPath, installArgs(flInstallDir, flInstallLog), {
      label: 'FL 种子安装',
      logFile: flInstallLog,
      timeoutMs: INSTALL_TIMEOUT_MS,
    });
    assertTreeAt(flInstallDir, 'FL 种子安装后');
    const flAfterInstall = parseRegTree(regQueryText(`HKCU\\${flBaseKey}`).text);
    assertSlotValues(flAfterInstall, '0', getSlot(flSeedTree, '0'), 'FL 种子安装后（内建槽 0 不得改动）');
    assertSlotValues(flAfterInstall, '1', getSlot(flSeedTree, '1'), 'FL 种子安装后（内建槽 1 不得改动）');
    assertSlotValues(
      flAfterInstall,
      '2',
      {
        custom: { type: 'REG_DWORD', data: '0x1' },
        path: { type: 'REG_SZ', data: `${flInstallDir}\\` },
        plugclass: { type: 'REG_DWORD', data: '0x7' },
        selected: { type: 'REG_DWORD', data: '0x1' },
      },
      'FL 种子安装后（复用空闲槽 2）',
    );
    const flSlot2Path = (getSlot(flAfterInstall, '2') || {}).path;
    if (!flSlot2Path || !flSlot2Path.data.endsWith('\\')) {
      throw new PackageError(`FL 槽位 2 的 path 必须以尾反斜杠写入：${flSlot2Path ? flSlot2Path.data : '(缺失)'}`);
    }
    const flCountAfterInstall = (flAfterInstall.get(regFullPath(flListKey)) || {}).Count || null;
    if (!flCountAfterInstall || flCountAfterInstall.data !== flCountBefore.data) {
      throw new PackageError(
        `FL 复用空闲槽时不应改写 Count：安装前 ${flCountBefore.data}，安装后 ${flCountAfterInstall ? flCountAfterInstall.data : '(缺失)'}`,
      );
    }
    const flUninsLog = path.join(verifyRoot, 'fl-uninstall.log');
    runUninstall(flInstallDir, currentSubKey, flUninsLog, 'FL 种子安装卸载');
    const flAfterUninstall = parseRegTree(regQueryText(`HKCU\\${flBaseKey}`).text);
    assertSlotValues(flAfterUninstall, '0', getSlot(flSeedTree, '0'), 'FL 种子卸载后（内建槽 0 不得改动）');
    assertSlotValues(flAfterUninstall, '1', getSlot(flSeedTree, '1'), 'FL 种子卸载后（内建槽 1 不得改动）');
    assertSlotValues(
      flAfterUninstall,
      '2',
      {
        custom: { type: 'REG_DWORD', data: '0x1' },
        path: { type: 'REG_SZ', data: '' },
        plugclass: { type: 'REG_DWORD', data: '0x0' },
        selected: { type: 'REG_DWORD', data: '0x0' },
      },
      'FL 种子卸载后（槽位 2 精确恢复为空闲槽）',
    );
    for (const idx of ['0', '1', '2']) {
      if (!getSlot(flAfterUninstall, idx)) throw new PackageError(`FL 种子卸载后子键 ${idx} 被删除（不得删除数字子键）`);
    }
    const flCountAfterUninstall = (flAfterUninstall.get(regFullPath(flListKey)) || {}).Count || null;
    if (!flCountAfterUninstall || flCountAfterUninstall.data !== flCountBefore.data) {
      throw new PackageError('FL 种子卸载后 Count 与安装前不一致');
    }
    fs.rmSync(flInstallDir, { recursive: true, force: true });

    // 10) /NOFLPATH=1 contrast: the FL sandbox key must stay byte-identical through install and
    //     uninstall.
    console.log('[verify] /NOFLPATH=1 对照（FL 沙箱键全程不变）…');
    const flBeforeNofl = regQueryText(`HKCU\\${flBaseKey}`);
    const noflDir = path.join(verifyRoot, 'NOFLPATH 安装目录', 'Netmusic');
    const noflLog = path.join(verifyRoot, 'nofl-install.log');
    runCmdLine(setupPath, installArgs(noflDir, noflLog, { noFlPath: true }), {
      label: '/NOFLPATH=1 安装',
      logFile: noflLog,
      timeoutMs: INSTALL_TIMEOUT_MS,
    });
    assertTreeAt(noflDir, '/NOFLPATH=1 安装后');
    const flAfterNoflInstall = regQueryText(`HKCU\\${flBaseKey}`);
    if (flAfterNoflInstall.status !== flBeforeNofl.status || flAfterNoflInstall.text !== flBeforeNofl.text) {
      throw new PackageError('/NOFLPATH=1 安装改动了 FL 搜索路径沙箱键');
    }
    const noflUninsLog = path.join(verifyRoot, 'nofl-uninstall.log');
    runUninstall(noflDir, currentSubKey, noflUninsLog, '/NOFLPATH=1 安装卸载');
    const flAfterNoflUninstall = regQueryText(`HKCU\\${flBaseKey}`);
    if (flAfterNoflUninstall.status !== flBeforeNofl.status || flAfterNoflUninstall.text !== flBeforeNofl.text) {
      throw new PackageError('/NOFLPATH=1 安装卸载改动了 FL 搜索路径沙箱键');
    }
    fs.rmSync(noflDir, { recursive: true, force: true });

    // 11) Sandbox migration (directory A -> directory B): install with prevSubKey into A, then
    //     install with currentSubKey + /PREVSUBKEY=prevSubKey + /DIR=B; the old A payload and the
    //     old uninstall key must be cleaned up and the new key must point to B.
    console.log('[verify] 沙箱迁移（目录 A → 目录 B）…');
    const dirA = path.join(verifyRoot, '迁移 源目录', 'Netmusic');
    const dirB = path.join(verifyRoot, '迁移 目标目录', 'Netmusic');
    const logA = path.join(verifyRoot, 'migrate-a.log');
    const logB = path.join(verifyRoot, 'migrate-b.log');
    runCmdLine(setupPath, installArgs(dirA, logA, { uninstallSubKey: prevSubKey, prevSubKeyArg: prevSubKey }), {
      label: '迁移安装（目录 A）',
      logFile: logA,
      timeoutMs: INSTALL_TIMEOUT_MS,
    });
    assertTreeAt(dirA, '迁移源目录 A 安装后');
    const prevKeyValues = regQueryValuesDetailed(sandboxPrevUninstallKey);
    if (!prevKeyValues) {
      throw new PackageError(`迁移安装 A 后未写入沙箱卸载键 ${sandboxPrevUninstallKey}`);
    }
    if (normalizeDir((prevKeyValues.InstallLocation || {}).data || '') !== normalizeDir(dirA)) {
      throw new PackageError(`迁移安装 A 的 InstallLocation 未指向目录 A：${(prevKeyValues.InstallLocation || {}).data || '(空)'}`);
    }
    if (regQueryValuesDetailed(sandboxUninstallKey)) {
      throw new PackageError('迁移安装 A 不应写入当前沙箱卸载键（应写入 /UNINSTALLSUBKEY 指定的 prevSubKey）');
    }
    runCmdLine(setupPath, installArgs(dirB, logB, { uninstallSubKey: currentSubKey, prevSubKeyArg: prevSubKey }), {
      label: '迁移安装（目录 B）',
      logFile: logB,
      timeoutMs: INSTALL_TIMEOUT_MS,
    });
    assertTreeAt(dirB, '迁移目标目录 B 安装后');
    if (fs.existsSync(path.join(dirA, BUNDLE_DIR_NAME, 'Contents', 'x86_64-win', `${PROJECT_NAME}.vst3`))) {
      throw new PackageError('迁移到目录 B 后目录 A 的旧主插件二进制仍未被清理');
    }
    if (fs.existsSync(path.join(dirA, 'Uninstall.exe'))) {
      throw new PackageError('迁移到目录 B 后目录 A 的旧 Uninstall.exe 仍未被清理');
    }
    if (regQueryValuesDetailed(sandboxPrevUninstallKey)) {
      throw new PackageError(`迁移到目录 B 后旧卸载键 ${sandboxPrevUninstallKey} 仍存在`);
    }
    const migratedKeyValues = regQueryValuesDetailed(sandboxUninstallKey);
    if (!migratedKeyValues) {
      throw new PackageError(`迁移到目录 B 后未写入新卸载键 ${sandboxUninstallKey}`);
    }
    if (normalizeDir((migratedKeyValues.InstallLocation || {}).data || '') !== normalizeDir(dirB)) {
      throw new PackageError(`迁移后 InstallLocation 未指向目录 B：${(migratedKeyValues.InstallLocation || {}).data || '(空)'}`);
    }
    const migUninsLog = path.join(verifyRoot, 'migrate-uninstall.log');
    runUninstall(dirB, currentSubKey, migUninsLog, '迁移安装卸载（目录 B）');
    fs.rmSync(dirA, { recursive: true, force: true });
    fs.rmSync(dirB, { recursive: true, force: true });

    // 12) Uninstall through the registry QuietUninstallString itself (must be directly runnable).
    console.log('[verify] 按注册表 QuietUninstallString 卸载…');
    const qDir = path.join(verifyRoot, '静默卸载 安装目录', 'Netmusic');
    const qLog = path.join(verifyRoot, 'quiet-install.log');
    runCmdLine(setupPath, installArgs(qDir, qLog), {
      label: 'QuietUninstallString 用例安装',
      logFile: qLog,
      timeoutMs: INSTALL_TIMEOUT_MS,
    });
    assertTreeAt(qDir, 'QuietUninstallString 用例安装后');
    const qKeyValues = regQueryValuesDetailed(sandboxUninstallKey);
    if (!qKeyValues) throw new PackageError('QuietUninstallString 用例安装后缺少沙箱卸载键');
    const quietString = (qKeyValues.QuietUninstallString || {}).data || '';
    if (!quietString.trim()) throw new PackageError('卸载注册项缺少 QuietUninstallString');
    const quietStringLower = quietString.toLowerCase();
    const quietStringTokens = quietString.split(/\s+/).map((t) => t.toUpperCase());
    if (!quietStringTokens.some((t) => t === '/S' || t === '/SILENT' || t === '/VERYSILENT')) {
      throw new PackageError(`QuietUninstallString 缺少静默参数（/S 或 /VERYSILENT），契约不符：\n  实际 ${quietString}`);
    }
    if (!quietStringLower.includes(`/uninstallsubkey=${currentSubKey.toLowerCase()}`)) {
      throw new PackageError(
        `QuietUninstallString 缺少沙箱卸载子键参数 /UNINSTALLSUBKEY=${currentSubKey}，拒绝执行以免误删真实卸载键：\n  实际 ${quietString}`,
      );
    }
    if (!normalizeDir(quietString).includes(normalizeDir(path.join(qDir, 'Uninstall.exe')))) {
      throw new PackageError(`QuietUninstallString 未指向 ${path.join(qDir, 'Uninstall.exe')}：\n  实际 ${quietString}`);
    }
    if (quietString.includes('%')) {
      throw new PackageError(`QuietUninstallString 含 % 字符，拒绝经 cmd 执行：\n  实际 ${quietString}`);
    }
    const qUser = path.join(qDir, 'user-keep-quiet.txt');
    fs.writeFileSync(qUser, 'user file that quiet uninstall must keep\n', 'utf8');
    {
      const res = spawnSync(process.env.ComSpec || 'cmd.exe', ['/d', '/s', '/c', `"${quietString}"`], {
        encoding: 'utf8',
        env: installEnv,
        windowsHide: true,
        timeout: UNINSTALL_TIMEOUT_MS,
        maxBuffer: 32 * 1024 * 1024,
        windowsVerbatimArguments: true,
      });
      if (res.error) throw new PackageError(`无法按 QuietUninstallString 执行卸载：${res.error.message}`);
      if (res.signal) throw new PackageError(`按 QuietUninstallString 执行卸载被信号 ${res.signal} 终止`);
      if (res.status !== 0) {
        throw new PackageError(
          `按 QuietUninstallString 执行卸载失败（exit ${res.status}）：\n${tailText(`${res.stdout || ''}${res.stderr || ''}`, 2000)}`,
        );
      }
    }
    waitForUninstall(qDir, currentSubKey, '按 QuietUninstallString 卸载');
    if (!fs.existsSync(qUser)) throw new PackageError('按 QuietUninstallString 卸载错误删除了用户额外文件');
    fs.rmSync(qUser, { force: true });
    fs.rmSync(qDir, { recursive: true, force: true });

    // 12b) Start Menu uninstall shortcut lifecycle (sandbox /STARTMENUDIR only): install creates
    //      <smRoot>\Netmusic\卸载 Netmusic VST3.lnk pointing at <installDir>\Uninstall.exe with
    //      /CURRENTUSER and records NetmusicSmPath / NetmusicSmDir in the uninstall key; the
    //      uninstaller removes the .lnk and the empty Netmusic folder.
    console.log('[verify] 开始菜单卸载快捷方式（创建 → 解析 → 卸载清理）…');
    const smLnkName = '卸载 Netmusic VST3.lnk';
    const smNetmusicDir = path.join(smRoot, 'Netmusic');
    const smLnk = path.join(smNetmusicDir, smLnkName);
    const smInstallDir = path.join(verifyRoot, '快捷方式 安装目录', 'Netmusic');
    const smInstallLog = path.join(verifyRoot, 'sm-install.log');
    runCmdLine(setupPath, installArgs(smInstallDir, smInstallLog), {
      label: '开始菜单快捷方式用例安装',
      logFile: smInstallLog,
      timeoutMs: INSTALL_TIMEOUT_MS,
    });
    assertTreeAt(smInstallDir, '开始菜单快捷方式用例安装后');
    if (!fs.existsSync(smLnk)) {
      throw new PackageError(`沙箱安装未创建开始菜单卸载快捷方式：${smLnk}`);
    }
    const smKeyValues = regQueryValuesDetailed(sandboxUninstallKey);
    if (!smKeyValues) throw new PackageError('开始菜单快捷方式用例安装后缺少沙箱卸载键');
    const smPathVal = (smKeyValues.NetmusicSmPath || {}).data || '';
    const smDirVal = (smKeyValues.NetmusicSmDir || {}).data || '';
    if (normalizeDir(smPathVal) !== normalizeDir(smLnk)) {
      throw new PackageError(`卸载键 NetmusicSmPath 与开始菜单快捷方式不一致：\n  实际 ${smPathVal}\n  预期 ${smLnk}`);
    }
    if (normalizeDir(smDirVal) !== normalizeDir(smNetmusicDir)) {
      throw new PackageError(`卸载键 NetmusicSmDir 与快捷方式目录不一致：实际 ${smDirVal}，预期 ${smNetmusicDir}`);
    }
    const lnkPs = path.join(verifyRoot, 'read-lnk.ps1');
    const lnkOut = path.join(verifyRoot, 'read-lnk.txt');
    fs.writeFileSync(
      lnkPs,
      [
        'param([string]$p, [string]$out)',
        '$s = (New-Object -ComObject WScript.Shell).CreateShortcut($p)',
        '$text = "TARGET=" + $s.TargetPath + "`nARGS=" + $s.Arguments + "`n"',
        '[System.IO.File]::WriteAllText($out, $text, (New-Object System.Text.UTF8Encoding($false)))',
      ].join('\n'),
      'utf8',
    );
    const readLnk = (lnkPath) => {
      fs.rmSync(lnkOut, { force: true });
      const res = runTool(
        'powershell.exe',
        ['-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', lnkPs, lnkPath, lnkOut],
        { label: '读取 .lnk 快捷方式', timeoutMs: TOOL_TIMEOUT_MS },
      );
      if (res.status !== 0 || !fs.existsSync(lnkOut)) {
        throw new PackageError(`读取快捷方式失败（exit ${res.status}）：${res.stdout || ''}${res.stderr || ''}`);
      }
      return parseKeyValues(fs.readFileSync(lnkOut, 'utf8'));
    };
    const smLnkInfo = readLnk(smLnk);
    if (normalizeDir(smLnkInfo.TARGET || '') !== normalizeDir(path.join(smInstallDir, 'Uninstall.exe'))) {
      throw new PackageError(`开始菜单快捷方式目标不是安装目录的 Uninstall.exe：实际 ${smLnkInfo.TARGET || '(空)'}`);
    }
    if ((smLnkInfo.ARGS || '').trim().toUpperCase() !== '/CURRENTUSER') {
      throw new PackageError(`开始菜单快捷方式参数应为 /CURRENTUSER：实际 ${smLnkInfo.ARGS || '(空)'}`);
    }
    const smUninsLog = path.join(verifyRoot, 'sm-uninstall.log');
    runUninstall(smInstallDir, currentSubKey, smUninsLog, '开始菜单快捷方式用例卸载');
    if (fs.existsSync(smLnk)) throw new PackageError(`卸载后开始菜单卸载快捷方式仍存在：${smLnk}`);
    if (fs.existsSync(smNetmusicDir)) throw new PackageError(`卸载后空的 Netmusic 开始菜单子目录仍存在：${smNetmusicDir}`);
    fs.rmSync(smInstallDir, { recursive: true, force: true });

    // 12c) /NOSHORTCUTS=1: no Start Menu entry is created and no NetmusicSmPath is recorded.
    console.log('[verify] /NOSHORTCUTS=1（不创建开始菜单快捷方式）…');
    const smNoShortDir = path.join(verifyRoot, 'sm-noshortcuts');
    const nsInstallDir = path.join(verifyRoot, '无快捷方式 安装目录', 'Netmusic');
    const nsLog = path.join(verifyRoot, 'noshortcuts-install.log');
    runCmdLine(setupPath, installArgs(nsInstallDir, nsLog, { smDir: smNoShortDir, noShortcuts: true }), {
      label: '/NOSHORTCUTS=1 安装',
      logFile: nsLog,
      timeoutMs: INSTALL_TIMEOUT_MS,
    });
    assertTreeAt(nsInstallDir, '/NOSHORTCUTS=1 安装后');
    if (
      fs.existsSync(path.join(smNoShortDir, 'Netmusic')) ||
      (fs.existsSync(smNoShortDir) && collectFiles(smNoShortDir).some((f) => /\.lnk$/i.test(f)))
    ) {
      throw new PackageError(`/NOSHORTCUTS=1 仍在沙箱开始菜单目录创建了快捷方式：${smNoShortDir}`);
    }
    const nsKeyValues = regQueryValuesDetailed(sandboxUninstallKey);
    if (!nsKeyValues) throw new PackageError('/NOSHORTCUTS=1 安装后缺少沙箱卸载键');
    if (((nsKeyValues.NetmusicSmPath || {}).data || '') !== '') {
      throw new PackageError(`/NOSHORTCUTS=1 不应写入 NetmusicSmPath：${nsKeyValues.NetmusicSmPath.data}`);
    }
    const nsUninsLog = path.join(verifyRoot, 'noshortcuts-uninstall.log');
    runUninstall(nsInstallDir, currentSubKey, nsUninsLog, '/NOSHORTCUTS=1 卸载');
    fs.rmSync(nsInstallDir, { recursive: true, force: true });

    // 12d) Default uninstall keeps the runtime data directory (sandbox fake data dir): payload
    //      and key are removed while the data dir and every planted file survive untouched.
    console.log('[verify] 默认卸载保留数据目录（沙箱假数据目录）…');
    const keepDataDir = path.join(verifyRoot, 'fake-data-keep');
    const keepFiles = [
      'config.json',
      'config.json.corrupt-1700000000000',
      'cache/keep.bin',
      'logs/plugin.log',
      'updates/pkg.bin',
      'user-note.txt',
    ];
    for (const rel of keepFiles) {
      const p = path.join(keepDataDir, ...rel.split('/'));
      fs.mkdirSync(path.dirname(p), { recursive: true });
      fs.writeFileSync(p, `keep marker ${rel}\n`, 'utf8');
    }
    const kdInstallDir = path.join(verifyRoot, '保留数据 安装目录', 'Netmusic');
    const kdLog = path.join(verifyRoot, 'keepdata-install.log');
    runCmdLine(setupPath, installArgs(kdInstallDir, kdLog, { dataDir: keepDataDir }), {
      label: '数据保留用例安装',
      logFile: kdLog,
      timeoutMs: INSTALL_TIMEOUT_MS,
    });
    assertTreeAt(kdInstallDir, '数据保留用例安装后');
    const kdKeyValues = regQueryValuesDetailed(sandboxUninstallKey);
    if (!kdKeyValues) throw new PackageError('数据保留用例安装后缺少沙箱卸载键');
    if (normalizeDir((kdKeyValues.NetmusicDataDir || {}).data || '') !== normalizeDir(keepDataDir)) {
      throw new PackageError(`沙箱卸载键 NetmusicDataDir 未指向 /DATADIR：${(kdKeyValues.NetmusicDataDir || {}).data || '(空)'}`);
    }
    const kdUserFile = path.join(kdInstallDir, 'user-keep-in-install.txt');
    fs.writeFileSync(kdUserFile, 'user file inside install dir must survive\n', 'utf8');
    const kdUninsLog = path.join(verifyRoot, 'keepdata-uninstall.log');
    runUninstall(kdInstallDir, currentSubKey, kdUninsLog, '数据保留用例默认卸载');
    for (const rel of keepFiles) {
      const p = path.join(keepDataDir, ...rel.split('/'));
      if (!fs.existsSync(p) || fs.readFileSync(p, 'utf8') !== `keep marker ${rel}\n`) {
        throw new PackageError(`默认卸载改动了沙箱数据目录文件：${rel}`);
      }
    }
    if (!fs.existsSync(kdUserFile)) throw new PackageError('默认卸载删除了安装目录中的用户文件');
    fs.rmSync(kdUserFile, { force: true });
    fs.rmSync(kdInstallDir, { recursive: true, force: true });
    fs.rmSync(keepDataDir, { recursive: true, force: true });

    // 12e) Optional cleanup (/CLEANUSERDATA=1, sandbox only): removes only config.json (and
    //      corrupt backups), cache, logs and updates; user files in the data dir survive.
    console.log('[verify] 可选清理数据目录（/CLEANUSERDATA=1 沙箱）…');
    const cleanDataDir = path.join(verifyRoot, 'fake-data-clean');
    const cleanTargets = ['config.json', 'config.json.corrupt-1700000000001', 'cache/a.bin', 'logs/l.log', 'updates/u.exe'];
    for (const rel of cleanTargets) {
      const p = path.join(cleanDataDir, ...rel.split('/'));
      fs.mkdirSync(path.dirname(p), { recursive: true });
      fs.writeFileSync(p, `clean marker ${rel}\n`, 'utf8');
    }
    const cleanKeep = path.join(cleanDataDir, 'keep-extra.txt');
    fs.writeFileSync(cleanKeep, 'user extra file in data dir must survive\n', 'utf8');
    const cdInstallDir = path.join(verifyRoot, '清理数据 安装目录', 'Netmusic');
    const cdLog = path.join(verifyRoot, 'cleandata-install.log');
    runCmdLine(setupPath, installArgs(cdInstallDir, cdLog, { dataDir: cleanDataDir }), {
      label: '数据清理用例安装',
      logFile: cdLog,
      timeoutMs: INSTALL_TIMEOUT_MS,
    });
    assertTreeAt(cdInstallDir, '数据清理用例安装后');
    const cdUninsLog = path.join(verifyRoot, 'cleandata-uninstall.log');
    runUninstall(cdInstallDir, currentSubKey, cdUninsLog, '数据清理用例卸载', { cleanUserData: true });
    for (const rel of cleanTargets) {
      const p = path.join(cleanDataDir, ...rel.split('/'));
      if (fs.existsSync(p)) throw new PackageError(`/CLEANUSERDATA=1 未清理数据目录项：${rel}`);
    }
    for (const sub of ['cache', 'logs', 'updates']) {
      if (fs.existsSync(path.join(cleanDataDir, sub))) {
        throw new PackageError(`/CLEANUSERDATA=1 未删除数据目录子目录：${sub}`);
      }
    }
    if (!fs.existsSync(cleanKeep)) throw new PackageError('/CLEANUSERDATA=1 删除了数据目录中的用户自有文件（应保留）');
    fs.rmSync(cdInstallDir, { recursive: true, force: true });
    fs.rmSync(cleanDataDir, { recursive: true, force: true });

    // 12f) Elevation decision + parameter builder unit tests on the real installed
    //      Uninstall.exe via the sandbox-only dry-run switch (/UELEVDRY + /UESIM): no UAC, no
    //      elevation, no registry or file side effects.
    console.log('[verify] 卸载提权判定与参数拼装（/UELEVDRY 沙箱干跑，无 UAC）…');
    const elevDir = path.join(verifyRoot, '提权干跑 安装目录', 'Netmusic');
    const elevLog = path.join(verifyRoot, 'elev-install.log');
    runCmdLine(setupPath, installArgs(elevDir, elevLog), {
      label: '提权干跑用例安装',
      logFile: elevLog,
      timeoutMs: INSTALL_TIMEOUT_MS,
    });
    assertTreeAt(elevDir, '提权干跑用例安装后');
    const elevUn = path.join(elevDir, 'Uninstall.exe');
    const dryRunKey = `Nm28DryRun${suffix.replace(/[^A-Za-z0-9]/g, '')}`;
    const dryRunPrev = `Nm28DryPrev${suffix.replace(/[^A-Za-z0-9]/g, '')}`;
    const decodeDry = (buf) => {
      if (buf.length >= 2 && buf[0] === 0xff && buf[1] === 0xfe) return buf.subarray(2).toString('utf16le');
      if (buf.includes(0)) return buf.toString('utf16le');
      return buf.toString('utf8');
    };
    const runElevDry = (label, argLine, expect) => {
      const outFile = path.join(verifyRoot, `elev-dry-${expect.name}.txt`);
      fs.rmSync(outFile, { force: true });
      const res = spawnCmdLine(elevUn, `${argLine} /UELEVDRY=${quoteCmdValue(outFile, '干跑输出文件')}`, {
        timeoutMs: TOOL_TIMEOUT_MS,
      });
      if (res.error) throw new PackageError(`${label}：无法运行 Uninstall.exe：${res.error.message}`);
      if (res.signal) throw new PackageError(`${label}：Uninstall.exe 被信号 ${res.signal} 终止`);
      if (res.status !== 0) {
        throw new PackageError(`${label}：自拷贝启动器退出码 ${res.status}（预期 0，真实结果由干跑文件给出）`);
      }
      if (!waitUntil(() => fs.existsSync(outFile) && fs.statSync(outFile).size > 0, 20000, 150)) {
        throw new PackageError(`${label}：未生成干跑输出文件 ${outFile}`);
      }
      const text = decodeDry(fs.readFileSync(outFile));
      const kv = parseKeyValues(text);
      fs.rmSync(outFile, { force: true });
      if (kv.should !== expect.should) {
        throw new PackageError(`${label}：should 应为 ${expect.should}，实际 ${kv.should || '(空)'}\n${text}`);
      }
      if (kv.mode !== expect.mode) {
        throw new PackageError(`${label}：mode 应为 ${expect.mode}，实际 ${kv.mode || '(空)'}\n${text}`);
      }
      const params = kv.params || '';
      for (const want of expect.includes || []) {
        if (!params.includes(want)) throw new PackageError(`${label}：params 缺少 ${want}：${params}`);
      }
      for (const banned of expect.excludes || []) {
        if (params.includes(banned)) throw new PackageError(`${label}：params 不应包含 ${banned}：${params}`);
      }
      return params;
    };
    const sbxParams = runElevDry(
      '干跑：模拟非沙箱 AllUsers/HKLM 未提权',
      `/S /UESIM=hklm /UNINSTALLSUBKEY=${dryRunKey} /PREVSUBKEY=${dryRunPrev} /FLREGKEY=${quoteCmdValue(flBaseKey, '沙箱 FL 注册表根键')}`,
      {
        name: 'hklm',
        should: '1',
        mode: 'ALLUSERS',
        includes: [
          '/S ',
          '/ALLUSERS',
          '/ELEVATEDCHILD',
          `/UNINSTALLSUBKEY=${dryRunKey}`,
          `/PREVSUBKEY=${dryRunPrev}`,
          `/FLREGKEY=${flBaseKey}`,
        ],
        excludes: ['Netmusic.VST3.G1oow'],
      },
    );
    if (!/\/EXITCODEFILE="[^"]+\.txt"/.test(sbxParams)) {
      throw new PackageError(`干跑：静默提权参数缺少带引号的 /EXITCODEFILE="...txt"：${sbxParams}`);
    }
    if ((sbxParams.match(/"/g) || []).length % 2 !== 0) {
      throw new PackageError(`干跑：静默提权参数引号不成对：${sbxParams}`);
    }
    runElevDry('干跑：CurrentUser 可写免提权', `/S /UESIM= /UNINSTALLSUBKEY=${dryRunKey}`, {
      name: 'cu',
      should: '0',
      mode: 'CURRENTUSER',
      includes: ['/CURRENTUSER', '/ELEVATEDCHILD'],
      excludes: ['/ALLUSERS'],
    });
    runElevDry('干跑：已提权不再提权', `/S /UESIM=admin,hklm /UNINSTALLSUBKEY=${dryRunKey}`, {
      name: 'admin',
      should: '0',
      mode: 'ALLUSERS',
      includes: ['/ALLUSERS'],
    });
    runElevDry('干跑：/ELEVATEDCHILD 子进程不再提权（防 UAC 循环）', `/S /UESIM=hklm,child /UNINSTALLSUBKEY=${dryRunKey}`, {
      name: 'child',
      should: '0',
      mode: 'ALLUSERS',
      includes: ['/ALLUSERS'],
    });
    runElevDry('干跑：沙箱永不提权', `/S /UESIM=sandbox,hklm /UNINSTALLSUBKEY=${dryRunKey}`, {
      name: 'sandbox',
      should: '0',
      mode: 'ALLUSERS',
      includes: [`/UNINSTALLSUBKEY=${dryRunKey}`],
    });
    runElevDry('干跑：系统目录不可写时提权', `/S /UESIM=dirro /UNINSTALLSUBKEY=${dryRunKey}`, {
      name: 'dirro',
      should: '1',
      mode: 'CURRENTUSER',
      includes: ['/CURRENTUSER', '/ELEVATEDCHILD', '/S '],
    });
    runElevDry('干跑：GUI 移交不带静默参数与退出码文件', `/UESIM=hklm /UNINSTALLSUBKEY=${dryRunKey}`, {
      name: 'gui',
      should: '1',
      mode: 'ALLUSERS',
      includes: ['/ALLUSERS', '/ELEVATEDCHILD'],
      excludes: ['/EXITCODEFILE', ' /S '],
    });

    // 12g) Sandbox-only parameters are refused outside sandbox mode with exit code 87 and zero
    //      side effects (ValidateParams runs before any file or registry operation).
    console.log('[verify] 非沙箱拒绝沙箱专用参数（退出码 87）…');
    const guardDir = path.join(verifyRoot, '参数拒绝 临时目录');
    const guardSm = path.join(verifyRoot, 'guard-sm');
    const guardData = path.join(verifyRoot, 'guard-data');
    const guardDry = path.join(verifyRoot, 'guard-dry.txt');
    const guardUnDry = path.join(verifyRoot, 'guard-un-dry.txt');
    for (const extra of [
      `/STARTMENUDIR=${quoteCmdValue(guardSm, '拒绝用例开始菜单目录')}`,
      `/DATADIR=${quoteCmdValue(guardData, '拒绝用例数据目录')}`,
      '/CLEANUSERDATA=1',
      `/UELEVDRY=${quoteCmdValue(guardDry, '拒绝用例干跑文件')}`,
    ]) {
      const res = spawnCmdLine(
        setupPath,
        `/S /CURRENTUSER /NOSHORTCUTS=1 /NOFLPATH=1 /DIR=${quoteCmdValue(guardDir, '拒绝用例目录')} ${extra}`,
        { timeoutMs: INSTALL_TIMEOUT_MS },
      );
      if (res.error) throw new PackageError(`安装器非沙箱参数拒绝用例无法运行：${res.error.message}`);
      if (res.signal) throw new PackageError(`安装器非沙箱参数拒绝用例被信号 ${res.signal} 终止`);
      if (res.status !== 87) {
        // Defensive cleanup only when the guard is broken (never expected to run).
        regDeleteTree(REAL_UNINSTALL_KEY_NSIS_HKCU);
        fs.rmSync(guardDir, { recursive: true, force: true });
        throw new PackageError(`安装器在非沙箱模式下未以 87 拒绝 ${extra}（exit ${res.status}）`);
      }
      for (const p of [guardDir, guardSm, guardData, guardDry]) {
        if (fs.existsSync(p)) throw new PackageError(`安装器拒绝 ${extra} 时不应产生副作用：${p}`);
      }
    }
    // Uninstaller: the launcher returns before the self-copied copy finishes, so the copy is
    // asked to mirror its exit code into a file (/ELEVATEDCHILD + /EXITCODEFILE are allowed
    // outside sandbox; the forbidden parameter must abort before any elevation or deletion).
    for (const [label, extra, sideEffect] of [
      ['/STARTMENUDIR', `/STARTMENUDIR=${quoteCmdValue(guardSm, '拒绝用例开始菜单目录')}`, guardSm],
      ['/UELEVDRY', `/UELEVDRY=${quoteCmdValue(guardUnDry, '拒绝用例干跑文件')}`, guardUnDry],
    ]) {
      const rcFile = path.join(verifyRoot, `guard-rc-${label.replace(/\W/g, '')}.txt`);
      fs.rmSync(rcFile, { force: true });
      const res = spawnCmdLine(
        elevUn,
        `/S /CURRENTUSER /DIR=${quoteCmdValue(guardDir, '拒绝用例目录')} ${extra} /ELEVATEDCHILD /EXITCODEFILE=${quoteCmdValue(rcFile, '退出码文件')}`,
        { timeoutMs: TOOL_TIMEOUT_MS },
      );
      if (res.error) throw new PackageError(`卸载器非沙箱参数拒绝用例无法运行：${res.error.message}`);
      if (res.signal) throw new PackageError(`卸载器非沙箱参数拒绝用例被信号 ${res.signal} 终止`);
      if (res.status !== 0) {
        throw new PackageError(`卸载器非沙箱参数拒绝用例自拷贝启动器退出码 ${res.status}（预期 0，真实退出码由退出码文件给出）`);
      }
      if (!waitUntil(() => fs.existsSync(rcFile) && fs.readFileSync(rcFile, 'utf8').trim() !== '', 20000, 150)) {
        throw new PackageError(`卸载器在非沙箱模式下未以 87 拒绝 ${label}（未写出退出码文件）`);
      }
      const rc = fs.readFileSync(rcFile, 'utf8').trim();
      fs.rmSync(rcFile, { force: true });
      if (rc !== '87') throw new PackageError(`卸载器在非沙箱模式下未以 87 拒绝 ${label}（退出码 ${rc}）`);
      for (const p of [guardDir, sideEffect]) {
        if (fs.existsSync(p)) throw new PackageError(`卸载器拒绝 ${label} 时不应产生副作用：${p}`);
      }
    }
    const elevUninsLog = path.join(verifyRoot, 'elev-uninstall.log');
    runUninstall(elevDir, currentSubKey, elevUninsLog, '提权干跑用例卸载');
    fs.rmSync(elevDir, { recursive: true, force: true });

    // 13) Tampered installer copies must EVERY ONE be rejected with zero residue: the NSIS CRC
    //     check has to fail for each payload offset. A tampered copy that installs successfully
    //     (or a test process that could not even start / was killed by the timeout) fails
    //     verification.
    console.log('[verify] 篡改拒绝（NSIS CRCCheck）…');
    const tamperOffsets = TAMPER_OFFSET_RATIOS.map((ratio) =>
      Math.min(setupBuf.length - 1, Math.max(2, Math.floor(setupBuf.length * ratio))),
    );
    const tamperLog = path.join(verifyRoot, 'tampered-install.log');
    for (let i = 0; i < tamperOffsets.length; i++) {
      const offset = tamperOffsets[i];
      const tamperExe = path.join(verifyRoot, `tamper-${i}.exe`);
      const tamperDir = path.join(verifyRoot, `tamper-out-${i}`);
      // Clean state before every iteration: stale target dir, log and sandbox uninstall key.
      fs.rmSync(tamperDir, { recursive: true, force: true });
      fs.rmSync(tamperLog, { force: true });
      regDeleteTree(sandboxUninstallKey);
      if (regKeyExists(sandboxUninstallKey)) {
        throw new PackageError(`篡改测试前无法清理沙箱卸载键：${sandboxUninstallKey}`);
      }
      const tamperedBuf = Buffer.from(setupBuf);
      tamperedBuf[offset] ^= 0xff;
      fs.writeFileSync(tamperExe, tamperedBuf);
      const tamp = spawnCmdLine(tamperExe, installArgs(tamperDir, tamperLog), {
        timeoutMs: TAMPER_TIMEOUT_MS,
      });
      if (tamp.error) {
        throw new PackageError(
          `无法运行篡改副本（offset=${offset}）：${tamp.error.message}\n` +
            '这是测试进程启动失败，不是篡改被正确拦截',
        );
      }
      if (tamp.signal) {
        throw new PackageError(
          `篡改副本（offset=${offset}）被信号 ${tamp.signal} 终止（可能超时 ${TAMPER_TIMEOUT_MS}ms），不能视为被正确拦截`,
        );
      }
      if (tamp.status === 0) {
        // A tampered copy installed successfully: the integrity gate is broken. Clean up what it
        // created, then fail immediately.
        regDeleteTree(sandboxUninstallKey);
        fs.rmSync(tamperDir, { recursive: true, force: true });
        fs.rmSync(tamperLog, { force: true });
        fs.rmSync(tamperExe, { force: true });
        throw new PackageError(
          `篡改完整性门禁失效：在偏移 ${offset}（${(TAMPER_OFFSET_RATIOS[i] * 100).toFixed(0)}%）翻转 1 字节的篡改副本仍然安装成功（exit 0），已清理其产物`,
        );
      }
      const tamperLeft = fs.existsSync(tamperDir) ? collectFiles(tamperDir) : [];
      const keyLeft = regKeyExists(sandboxUninstallKey);
      regDeleteTree(sandboxUninstallKey);
      fs.rmSync(tamperExe, { force: true });
      fs.rmSync(tamperDir, { recursive: true, force: true });
      fs.rmSync(tamperLog, { force: true });
      if (tamperLeft.length > 0) {
        throw new PackageError(`被篡改的安装器留下了半截文件（offset=${offset}）：${tamperLeft.join(', ')}`);
      }
      if (keyLeft) {
        throw new PackageError(`被篡改的安装器写入了沙箱卸载注册项（offset=${offset}）：${sandboxUninstallKey}`);
      }
      console.log(
        `[verify] 篡改偏移 ${offset}（${(TAMPER_OFFSET_RATIOS[i] * 100).toFixed(0)}%）被拒绝（exit ${tamp.status}，零安装文件残留）`,
      );
    }
    console.log(`[verify] 篡改拒绝通过（${tamperOffsets.length} 个数据区偏移副本均被拒绝且零残留）`);
  } catch (err) {
    mainErr = err;
  } finally {
    if (modelTestExe) {
      try {
        fs.rmSync(modelTestExe, { force: true });
      } catch {
        /* best effort */
      }
    }
    // Only delete the exact sandbox keys of this run; never the real keys.
    const cleanupFailures = [];
    const delSandboxKey = (key, label) => {
      try {
        regExec(['delete', key, '/f', '/reg:64']);
        if (regKeyExists(key)) cleanupFailures.push(`删除${label}失败（键仍存在）：${key}`);
      } catch (err) {
        cleanupFailures.push(`删除${label}失败：${key}（${err.message}）`);
      }
    };
    delSandboxKey(sandboxUninstallKey, '沙箱卸载键');
    delSandboxKey(sandboxPrevUninstallKey, '沙箱迁移卸载键');
    delSandboxKey(`HKCU\\${flTestRoot}`, '沙箱 FL 测试树');
    if (snapshotBefore) {
      let snapshotAfter = null;
      try {
        snapshotAfter = takeRealEnvSnapshot();
      } catch (err) {
        cleanupFailures.push(`重新读取真实环境快照失败：${err.message}`);
      }
      if (snapshotAfter) {
        const changed = snapshotBefore
          .filter((item, i) => item.value !== snapshotAfter[i].value)
          .map((item) => item.label);
        if (changed.length > 0) {
          cleanupFailures.push(`真实环境被 verifyPackage 意外改动（快照比对不一致）：${changed.join('、')}`);
        }
      }
    }
    if (cleanupFailures.length > 0) {
      // Keep verifyRoot on disk for investigation; never hide a real-environment change.
      const cleanupMsg =
        `verifyPackage 退出清理/安全校验失败：\n  - ${cleanupFailures.join('\n  - ')}\n（verifyRoot 未删除：${verifyRoot}）`;
      if (mainErr) throw new PackageError(`${mainErr.message}\n\n${cleanupMsg}`);
      throw new PackageError(cleanupMsg);
    }
    for (let attempt = 0; attempt < 6; attempt++) {
      try {
        fs.rmSync(verifyRoot, { recursive: true, force: true });
      } catch {
        /* best effort */
      }
      if (!fs.existsSync(verifyRoot)) break;
      sleepSync(500);
    }
    if (mainErr) throw mainErr;
  }
}

function runBuild(repoRoot) {
  const res = spawnSync(process.execPath, [path.join(repoRoot, 'scripts', 'build.mjs')], {
    cwd: repoRoot,
    stdio: 'inherit',
  });
  if (res.status !== 0) throw new PackageError(`构建失败（node scripts/build.mjs exit ${res.status}）`);
}

//--- CLI ---------------------------------------------------------------------------------------------
const CLI_FLAGS_WITH_VALUE = new Set(['--mode', '--repo-root', '--manifest', '--out-dir', '--stage-dir']);
const CLI_BOOLEAN_FLAGS = new Set(['--skip-build', '--release-notes', '--self-test']);
const CLI_REMOVED_FLAGS = {
  '--stub-exe': '--stub-exe 已移除：安装器改为由 NSIS 3 编译（scripts/installer/netmusic.nsi + .toolchain/nsis/makensis.exe）',
  '--skip-setup-build': '--skip-setup-build 已移除：旧的 build/setup-stub.exe 自研安装器已被 NSIS 安装器取代，安装器每次都会重新编译',
};

export function parseCliArgs(argv) {
  const args = {
    mode: 'public',
    repoRoot: null,
    manifest: null,
    outDir: null,
    stageDir: null,
    skipBuild: false,
    releaseNotes: false,
    selfTest: false,
  };
  const list = Array.isArray(argv) ? argv : [];
  for (let i = 0; i < list.length; i++) {
    const arg = String(list[i]);
    if (Object.prototype.hasOwnProperty.call(CLI_REMOVED_FLAGS, arg)) {
      throw new PackageError(`${CLI_REMOVED_FLAGS[arg]}，请从命令行移除该参数。`);
    }
    if (CLI_BOOLEAN_FLAGS.has(arg)) {
      if (arg === '--skip-build') args.skipBuild = true;
      else if (arg === '--release-notes') args.releaseNotes = true;
      else args.selfTest = true;
      continue;
    }
    if (CLI_FLAGS_WITH_VALUE.has(arg)) {
      const value = list[i + 1];
      if (value === undefined || String(value) === '' || String(value).startsWith('--')) {
        throw new PackageError(`命令行参数 ${arg} 缺少参数值（用法见 scripts/package-release.mjs 顶部注释）。`);
      }
      i++;
      const v = String(value);
      if (arg === '--mode') {
        if (!MODES.includes(v)) {
          throw new PackageError(`未知的打包模式 ${JSON.stringify(v)}（可用：${MODES.join(' / ')}）`);
        }
        args.mode = v;
      } else if (arg === '--repo-root') args.repoRoot = v;
      else if (arg === '--manifest') args.manifest = v;
      else if (arg === '--out-dir') args.outDir = v;
      else if (arg === '--stage-dir') args.stageDir = v;
      continue;
    }
    throw new PackageError(
      `未知的命令行参数：${arg}（可用：--mode --skip-build --repo-root --manifest --out-dir --stage-dir --release-notes --self-test）`,
    );
  }
  return args;
}

async function main() {
  const args = parseCliArgs(process.argv.slice(2));
  if (args.selfTest) return runSelfTest();
  const repoRoot = path.resolve(args.repoRoot ?? defaultRepo);
  const mode = args.mode;
  const manifestFile = args.manifest;
  const version = loadVersion(repoRoot);
  const outDir = path.resolve(args.outDir ?? path.join(repoRoot, 'dist', 'release'));
  const stageDir = path.resolve(args.stageDir ?? path.join(repoRoot, 'build', 'release-staging'));

  if (args.releaseNotes) {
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
    if (!args.skipBuild) runBuild(repoRoot);

    // The old self-built installer stub is obsolete: the NSIS installer replaces it entirely.
    const legacyStub = path.join(repoRoot, 'build', 'setup-stub.exe');
    if (fs.existsSync(legacyStub)) {
      fs.rmSync(legacyStub, { force: true });
      console.log('[package] 已清理遗留的自研安装器 stub：build/setup-stub.exe');
    }

    const layout = assembleStaging(plan, repoRoot, stageDir, setupName);
    outputs = buildSetupWithNsis({ plan, setupName, stageDir, outDir, repoRoot, layout });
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
      '[package] verified: NSIS build + .sha256, silent install to a custom Chinese/space dir, ' +
        'sandbox uninstall registry entry, installed tree hashes, bundle Contents\\Resources models + real inference, ' +
        'probe on installed module, installed data-dir rules, overwrite install, FL search-path sandbox seed/rollback, ' +
        'sandbox migration, QuietUninstallString uninstall, Start Menu uninstall shortcut lifecycle, ' +
        'default-keeps / optional-clean user data, uninstaller elevation dry-run, sandbox-param 87 guards, ' +
        'tamper rejection, uninstall safety, real-env snapshot unchanged (8 items)',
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


//--- self-test ---------------------------------------------------------------------------------------
function runSelfTest() {
  let checks = 0;
  const ok = (cond, msg) => {
    if (!cond) throw new Error(`self-test assertion failed: ${msg}`);
    checks++;
    console.log(`ok - ${msg}`);
  };
  const expectPkgError = (fn, msg, needle = '') => {
    let message = null;
    try {
      fn();
    } catch (err) {
      if (!(err instanceof PackageError)) throw err;
      message = err.message;
    }
    ok(message !== null && message.includes(needle), msg);
    return message || '';
  };
  const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'netmusic-pkg-selftest-'));
  try {
    const parsed = loadVersion(defaultRepo);
    const version = parsed.version;
    ok(/^\d+\.\d+\.\d+$/.test(parsed.version), 'VERSION parses as major.minor.patch');
    ok(releaseBaseName(parsed, 'public') === `${PROJECT_NAME}-${parsed.version}-win-x64`, 'public release base name');
    ok(
      releaseBaseName(parsed, 'non-commercial-research') ===
        `${PROJECT_NAME}-${parsed.version}-win-x64-non-commercial-research`,
      'non-commercial release base name carries the restriction suffix',
    );

    // synthetic manifests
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
    const unreferencedLicense = {
      bundleName: 'vst3sdk-LICENSE.txt',
      toolchainPath: 'licenses/vst3sdk-LICENSE.txt',
      sha256: sha256Buf(Buffer.from('sdk license')),
      licenseLabel: 'VST3 SDK MIT',
      nonCommercialOnly: false,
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
    const manifestPublic = {
      runtimeAssets: [allowedAsset],
      modelAssets: [],
      licenseFiles: [allowedLicense, unreferencedLicense],
    };
    const manifestRestricted = {
      runtimeAssets: [allowedAsset],
      modelAssets: [restrictedAsset],
      licenseFiles: [allowedLicense, restrictedLicense, unreferencedLicense],
    };
    const manifestForbidden = {
      runtimeAssets: [allowedAsset],
      modelAssets: [restrictedAsset, forbiddenAsset],
      licenseFiles: [allowedLicense, restrictedLicense],
    };

    expectPkgError(
      () => planPackage({ manifest: manifestRestricted, mode: 'public', version }),
      'public plan refuses a manifest with non-commercial research weights (Chinese reason)',
      '公开 Release 打包已拒绝',
    );
    expectPkgError(
      () => planPackage({ manifest: manifestForbidden, mode: 'non-commercial-research', version }),
      'forbidden weights are rejected in every mode',
      '禁止再分发',
    );
    ok(
      (() => {
        try {
          planPackage({ manifest: manifestRestricted, mode: 'public', version });
        } catch (err) {
          return err.message.includes('fake-restricted.onnx');
        }
        return false;
      })(),
      'public refusal names the restricted asset',
    );
    expectPkgError(
      () => planPackage({ manifest: manifestPublic, mode: 'non-commercial-research', version }),
      'research mode requires a research-only asset',
      '没有仅限非商业研究的资产',
    );

    const publicPlan = planPackage({ manifest: manifestPublic, mode: 'public', version });
    const researchPlan = planPackage({ manifest: manifestRestricted, mode: 'non-commercial-research', version });
    ok(
      publicPlan.assets.length === 1 &&
        publicPlan.licenses.some((l) => l.bundleName === 'common-LICENSE.txt') &&
        !publicPlan.licenses.some((l) => l.bundleName === 'restricted-LICENSE.txt'),
      'public plan includes only allowed assets and non-restricted licenses',
    );
    ok(
      publicPlan.licenses.some((l) => l.bundleName === 'vst3sdk-LICENSE.txt'),
      'selectLicenses keeps licenses no asset references (VST3 SDK MIT)',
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
    ok(
      selectLicenses(manifestRestricted, [allowedAsset], 'public')
        .map((l) => l.bundleName)
        .sort()
        .join(',') === 'common-LICENSE.txt,vst3sdk-LICENSE.txt',
      'selectLicenses drops a license referenced only by an excluded asset and its nonCommercialOnly file',
    );
    ok(
      selectLicenses(manifestRestricted, [allowedAsset, restrictedAsset], 'non-commercial-research').some(
        (l) => l.bundleName === 'restricted-LICENSE.txt',
      ),
      'selectLicenses ships nonCommercialOnly licenses in non-commercial-research mode',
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

    // install layout: models inside the self-contained bundle
    const researchLayout = planInstallLayout(researchPlan);
    const layoutPaths = researchLayout.paths;
    ok(
      layoutPaths.includes('Netmusic.vst3/Contents/Resources/fake-restricted.onnx') &&
        layoutPaths.includes(`Netmusic.vst3/${restrictedAsset.bundleTarget}`),
      'planInstallLayout maps model assets into Netmusic.vst3/Contents/Resources (matching bundleTarget)',
    );
    ok(
      !layoutPaths.some((p) => p.startsWith('model/')) && !layoutPaths.some((p) => p === 'model/fake-restricted.onnx'),
      'planInstallLayout produces no top-level model/ entry',
    );
    ok(
      layoutPaths.includes('Netmusic.vst3/Contents/x86_64-win/Netmusic.vst3') &&
        layoutPaths.includes('Netmusic.vst3/Contents/x86_64-win/onnxruntime.dll'),
      'planInstallLayout keeps plugin and runtime assets together under Contents/x86_64-win',
    );
    ok(
      layoutPaths.includes(`Netmusic.vst3/${LICENSES_DIR_REL}/common-LICENSE.txt`) &&
        layoutPaths.includes(`Netmusic.vst3/${LICENSES_DIR_REL}/restricted-LICENSE.txt`) &&
        layoutPaths.includes(`Netmusic.vst3/${LICENSES_DIR_REL}/vst3sdk-LICENSE.txt`) &&
        layoutPaths.includes('INSTALL.md'),
      'planInstallLayout places licenses under Contents/Resources/licenses and adds INSTALL.md',
    );
    ok(
      !layoutPaths.includes('.netmusic-install.json') && !layoutPaths.includes('uninstall.exe'),
      'planInstallLayout has neither the old install manifest nor the old self-built uninstall.exe',
    );
    ok(
      layoutPaths.length === 7 &&
        JSON.stringify(layoutPaths) === JSON.stringify([...layoutPaths].sort()) &&
        new Set(layoutPaths.map((p) => p.toLowerCase())).size === layoutPaths.length,
      'planInstallLayout returns a sorted, de-duplicated 7-entry layout',
    );
    ok(
      researchLayout.entries.find((e) => e.relPath === 'Netmusic.vst3/Contents/Resources/fake-restricted.onnx').kind ===
        'model' &&
        researchLayout.entries.find((e) => e.relPath === 'Netmusic.vst3/Contents/Resources/fake-restricted.onnx')
          .asset === restrictedAsset &&
        researchLayout.entries.find((e) => e.relPath === 'INSTALL.md').kind === 'install-md',
      'planInstallLayout entries carry kind and asset/license references',
    );

    expectPkgError(
      () =>
        planInstallLayout(
          planPackage({
            manifest: {
              runtimeAssets: [allowedAsset],
              modelAssets: [{ ...restrictedAsset, name: '../evil.onnx' }],
              licenseFiles: [allowedLicense, restrictedLicense],
            },
            mode: 'non-commercial-research',
            version,
          }),
        ),
      'planInstallLayout rejects malicious model names (../evil.onnx)',
      '模型文件名非法',
    );
    expectPkgError(
      () =>
        planInstallLayout(
          planPackage({
            manifest: {
              runtimeAssets: [allowedAsset],
              modelAssets: [
                { ...restrictedAsset, name: 'case.onnx', bundleTarget: 'Contents/Resources/case.onnx' },
                { ...restrictedAsset, id: 'model-r2', name: 'CASE.onnx', bundleTarget: 'Contents/Resources/CASE.onnx' },
              ],
              licenseFiles: [allowedLicense, restrictedLicense],
            },
            mode: 'non-commercial-research',
            version,
          }),
        ),
      'planInstallLayout rejects case-insensitively duplicated model names',
      '忽略大小写重复',
    );
    expectPkgError(
      () =>
        planInstallLayout(
          planPackage({
            manifest: {
              runtimeAssets: [allowedAsset],
              modelAssets: [{ ...restrictedAsset, bundleTarget: 'model/fake-restricted.onnx' }],
              licenseFiles: [allowedLicense, restrictedLicense],
            },
            mode: 'non-commercial-research',
            version,
          }),
        ),
      'planInstallLayout rejects a model bundleTarget outside Contents/Resources',
      'bundleTarget 必须是',
    );
    expectPkgError(
      () =>
        planInstallLayout(
          planPackage({
            manifest: {
              runtimeAssets: [allowedAsset],
              modelAssets: [
                { ...restrictedAsset, name: 'huge.onnx', bundleTarget: 'Contents/Resources/huge.onnx', size: 300 * 1024 * 1024 },
              ],
              licenseFiles: [allowedLicense, restrictedLicense],
            },
            mode: 'non-commercial-research',
            version,
          }),
        ),
      'planInstallLayout rejects a model larger than the 256 MiB per-entry cap',
      '大小无效或超出上限',
    );
    expectPkgError(
      () =>
        planInstallLayout(
          planPackage({
            manifest: {
              runtimeAssets: [allowedAsset],
              modelAssets: [
                { ...restrictedAsset, name: 'a.onnx', bundleTarget: 'Contents/Resources/a.onnx', size: 200 * 1024 * 1024 },
                { ...restrictedAsset, id: 'm2', name: 'b.onnx', bundleTarget: 'Contents/Resources/b.onnx', size: 200 * 1024 * 1024 },
                { ...restrictedAsset, id: 'm3', name: 'c.onnx', bundleTarget: 'Contents/Resources/c.onnx', size: 200 * 1024 * 1024 },
              ],
              licenseFiles: [allowedLicense, restrictedLicense],
            },
            mode: 'non-commercial-research',
            version,
          }),
        ),
      'planInstallLayout rejects a payload larger than the 512 MiB total cap',
      '安装文件总大小超出上限',
    );

    // path safety
    ok(
      (() => {
        try {
          assertSafeEntryName('../evil.onnx');
          return false;
        } catch (err) {
          return err instanceof PackageError;
        }
      })(),
      'assertSafeEntryName rejects traversal entries',
    );
    ok(
      Boolean(forbiddenPathReason('Netmusic.vst3/config.json')) &&
        Boolean(forbiddenPathReason('Netmusic.vst3/a.analysis.txt')) &&
        Boolean(forbiddenPathReason('Netmusic.vst3/logs/plugin.log')) &&
        Boolean(forbiddenPathReason('probe.exe')) &&
        Boolean(forbiddenPathReason('model/cache/x')) &&
        !forbiddenPathReason('Netmusic.vst3/Contents/Resources/drone-v2.onnx') &&
        !forbiddenPathReason('INSTALL.md'),
      'forbidden path scanner catches config/cache/logs/sidecar/test-exe entries but not model files',
    );
    ok(
      Boolean(forbiddenPathReason('model/beat.onnx')) &&
        Boolean(forbiddenPathReason('Netmusic.vst3/model/drone-v2.onnx')) &&
        Boolean(forbiddenPathReason('.netmusic-install.json')) &&
        Boolean(forbiddenPathReason('Netmusic.vst3/.netmusic-install.json')) &&
        Boolean(forbiddenPathReason('uninstall.exe')) &&
        Boolean(forbiddenPathReason('Netmusic.vst3/uninstall.exe')),
      'forbidden path scanner rejects every model/ directory segment plus the old install manifest and self-built uninstall.exe names',
    );
    ok(
      [...planInstallLayout(publicPlan).paths, ...layoutPaths].every((p) => !forbiddenPathReason(p)),
      'no valid install layout entry (public or research) matches a forbidden path pattern',
    );

    // install / release-notes templates (NSIS 3 branded wizard)
    const installResearch = renderInstall(researchPlan, researchSetupName);
    ok(
      installResearch.includes('仅限非商业研究用途') &&
        installResearch.includes('未声明开源许可证') &&
        installResearch.includes(`Netmusic ${version}`) &&
        installResearch.includes(researchSetupName) &&
        !/\{\{[A-Za-z0-9_]+\}\}/.test(installResearch),
      'research install notes carry the banner, setup name and no leftover placeholders',
    );
    ok(
      installResearch.toLowerCase().includes('setup.exe') &&
        installResearch.includes('/VERYSILENT') &&
        installResearch.includes('/CURRENTUSER') &&
        installResearch.includes('/ALLUSERS') &&
        installResearch.includes('/DIR="D:\\VST3"') &&
        installResearch.includes('/S /CURRENTUSER /DIR="D:\\VST3 自定义"') &&
        installResearch.includes('/D=') &&
        installResearch.includes('plugclass') &&
        installResearch.includes('MUSIC_U') &&
        installResearch.includes('8821') &&
        installResearch.includes('SmartScreen'),
      'install notes document the NSIS silent switches (/S, /VERYSILENT, /DIR=, /D=), plugclass, cookie handling and SmartScreen',
    );
    ok(
      installResearch.includes(`| 为所有用户安装（需 UAC） | \`${DEFAULT_INSTALL_DIR_ADMIN}\` |`) &&
        installResearch.includes(`| 仅当前用户安装（免管理员，推荐） | \`${DEFAULT_INSTALL_DIR_USER}\` |`) &&
        installResearch.includes('NSIS'),
      'install notes table pins both default install directories (<standard VST3 dir>\\Netmusic) and the NSIS wizard',
    );
    ok(
      DEFAULT_INSTALL_DIR_LEAF === 'Netmusic' &&
        [DEFAULT_INSTALL_DIR_ADMIN, DEFAULT_INSTALL_DIR_USER].every((p) => p.split('\\').pop() === 'Netmusic') &&
        installResearch.includes(`\`${DEFAULT_INSTALL_DIR_ADMIN}\``) &&
        installResearch.includes(`\`${DEFAULT_INSTALL_DIR_USER}\``) &&
        !installResearch.includes('| `C:\\Program Files\\Common Files\\VST3` |') &&
        !installResearch.includes('| `%LOCALAPPDATA%\\Programs\\Common\\VST3` |'),
      'both default install directories end with the Netmusic leaf segment (the bare standard VST3 dir is no longer a default install dir)',
    );
    ok(
      installResearch.includes('Contents\\Resources') &&
        installResearch.includes('Netmusic.vst3/Contents/Resources/fake-restricted.onnx') &&
        !installResearch.includes('model\\`') &&
        !installResearch.includes('.netmusic-install.json') &&
        !installResearch.includes('uninstall.exe'),
      'install notes place models inside the bundle and drop the old model\\ / self-built uninstaller',
    );
    ok(
      installResearch.includes('Uninstall.exe') &&
        installResearch.includes('应用和功能') &&
        installResearch.includes('不会删除') &&
        installResearch.includes('%LOCALAPPDATA%\\NetmusicVST') &&
        !installResearch.includes('unins000') &&
        !installResearch.includes('Inno Setup') &&
        !installResearch.includes('ISCC') &&
        !installResearch.includes('.iss'),
      'install notes document the NSIS Uninstall.exe, Apps & features entry and the runtime data dir (no Inno residue)',
    );
    ok(
      installResearch.includes('NSIS') &&
        installResearch.includes('CRCCheck on') &&
        installResearch.includes('updates\\') &&
        installResearch.includes('04  版本与更新') &&
        installResearch.includes('WAIT_PID') &&
        installResearch.includes('/NOFLPATH=1') &&
        installResearch.includes('custom=0') &&
        installResearch.includes('plugclass=7') &&
        installResearch.includes('旧版 Inno 安装'),
      'install notes document NSIS CRC, in-plugin auto-update (updates\\, /WAIT_PID), FL search-path registration (/NOFLPATH=1, plugclass=7, custom=0) and old Inno migration',
    );
    const installPublic = renderInstall(publicPlan, publicSetupName);
    ok(
      !installPublic.includes('仅限非商业研究用途') && !/\{\{[A-Za-z0-9_]+\}\}/.test(installPublic),
      'public install notes have no research banner and no leftover placeholders',
    );

    const notesResearch = renderReleaseNotes(researchPlan, researchSetupName);
    ok(
      notesResearch.includes('仅限非商业研究用途') &&
        notesResearch.includes('fake-restricted.onnx') &&
        notesResearch.includes(researchSetupName) &&
        notesResearch.includes('Contents\\Resources') &&
        !notesResearch.includes('.zip') &&
        !/\{\{[A-Za-z0-9_]+\}\}/.test(notesResearch),
      'research release notes carry restriction banner, asset name, Contents\\Resources and no zip residue',
    );
    ok(
      notesResearch.includes('NSIS') &&
        notesResearch.includes(DEFAULT_INSTALL_DIR_ADMIN) &&
        notesResearch.includes(DEFAULT_INSTALL_DIR_USER) &&
        notesResearch.includes('Uninstall.exe') &&
        notesResearch.includes('plugclass') &&
        !notesResearch.includes('unins000') &&
        !notesResearch.includes('Inno Setup'),
      'release notes describe the NSIS installer, both default install dirs (leaf = Netmusic), FL plugclass and Uninstall.exe',
    );
    const notesPublic = renderReleaseNotes(publicPlan, publicSetupName);
    ok(
      !notesPublic.includes('仅限非商业研究用途') &&
        notesPublic.includes(publicSetupName) &&
        !notesPublic.includes('.zip') &&
        !/\{\{[A-Za-z0-9_]+\}\}/.test(notesPublic),
      'public release notes have no research banner and no leftover placeholders',
    );

    // info-before text embedded in the installer
    const infoResearch = renderInfoBefore(researchPlan, researchSetupName);
    ok(
      infoResearch.startsWith('⚠️ 仅限非商业研究用途') && infoResearch.includes('fake-restricted.onnx'),
      'research installer info-before text starts with the non-commercial banner and asset names',
    );
    ok(
      infoResearch.includes('Netmusic.vst3\\Contents\\Resources') &&
        infoResearch.includes('%LOCALAPPDATA%\\NetmusicVST') &&
        infoResearch.includes('SmartScreen') &&
        infoResearch.includes('FL Studio'),
      'installer info-before text documents the bundle layout, data dir, SmartScreen and FL Studio',
    );
    ok(
      infoResearch.includes(DEFAULT_INSTALL_DIR_ADMIN) &&
        infoResearch.includes(DEFAULT_INSTALL_DIR_USER) &&
        infoResearch.includes('FL Studio'),
      'installer info-before text names both default install directories (leaf segment = Netmusic)',
    );
    ok(
      infoResearch.includes('NSIS') &&
        infoResearch.includes('/NOFLPATH=1') &&
        !infoResearch.includes('Inno Setup') &&
        !infoResearch.includes('unins000'),
      'installer info-before text describes the NSIS wizard and FL search-path opt-out (no Inno residue)',
    );
    const infoPublic = renderInfoBefore(publicPlan, publicSetupName);
    ok(
      !infoPublic.includes('仅限非商业研究') &&
        infoPublic.includes('Netmusic.vst3\\Contents\\Resources') &&
        infoPublic.includes(setupNameFor(publicPlan)),
      'public installer info-before text has no restriction banner',
    );
    ok(
      escapeNsisInfoBeforeText(infoPublic).length <= 980 && escapeNsisInfoBeforeText(infoResearch).length <= 980,
      'renderInfoBefore escaped text stays under the 980-char NSIS string-buffer safety cap',
    );

    // NSIS script rendering (pure, no makensis): synthetic 15-placeholder template in memory
    const fakeStage = path.join(tmp, 'stage dir');
    const fakeOut = path.join(tmp, 'out dir');
    const syntheticTemplate = [
      '!define APP_ID "{{APP_ID}}"',
      '!define APP_NAME "{{APP_NAME}}"',
      '!define APP_VERSION "{{APP_VERSION}}"',
      'VIProductVersion "{{VERSION_QUAD}}"',
      '!define APP_PUBLISHER "{{APP_PUBLISHER}}"',
      '!define APP_PUBLISHER_URL "{{APP_PUBLISHER_URL}}"',
      '!define APP_COMMENTS "{{APP_COMMENTS}}"',
      '!define UNINSTALL_DISPLAY_NAME "{{UNINSTALL_DISPLAY_NAME}}"',
      '!define SETUP_NAME "{{SETUP_NAME}}"',
      'OutFile "{{OUT_FILE}}"',
      '!define ASSETS_DIR "{{ASSETS_DIR}}"',
      'StrCpy $InfoBeforeText "{{INFO_BEFORE_TEXT}}"',
      'Section',
      '{{NSIS_INSTALL_FILES}}',
      '{{NSIS_UNINSTALL_DELETE_LINES}}',
      '{{NSIS_PREINSTALL_CLEANUP}}',
      'SectionEnd',
    ].join('\n');
    const renderSynthetic = (overrides = {}) =>
      renderNsisScript(
        {
          plan: researchPlan,
          setupName: researchSetupName,
          stageDir: fakeStage,
          outDir: fakeOut,
          ...overrides,
        },
        syntheticTemplate,
      );
    const nsi = renderSynthetic();
    ok(
      nsi.includes(`!define APP_ID "${APP_ID}"`) && APP_ID === 'Netmusic.VST3.G1oow',
      'NSIS script pins the fixed APP_ID (stable uninstall registry key)',
    );
    ok(
      nsi.includes(`!define APP_NAME "${APP_NAME}"`) &&
        APP_NAME === 'Netmusic VST3' &&
        nsi.includes(`!define APP_VERSION "${version}"`) &&
        nsi.includes(`VIProductVersion "${version}.0"`) &&
        nsi.includes(`!define APP_PUBLISHER "${VENDOR}"`) &&
        nsi.includes('!define APP_PUBLISHER_URL "https://github.com/G1oow/Netmusic"') &&
        nsi.includes('!define APP_COMMENTS "Netmusic VST3：网易云音乐链接解析与本地节拍分析插件"') &&
        nsi.includes(`!define UNINSTALL_DISPLAY_NAME "${UNINSTALL_DISPLAY_NAME}"`) &&
        UNINSTALL_DISPLAY_NAME === 'Netmusic VST3 插件' &&
        nsi.includes(`!define SETUP_NAME "${researchSetupName}"`),
      'NSIS script fills every scalar placeholder (APP_NAME/VERSION/VERSION_QUAD/publisher/comments/uninstall display name/setup name)',
    );
    ok(
      nsi.includes(`OutFile "${path.join(fakeOut, researchSetupName)}"`) &&
        nsi.includes(`!define ASSETS_DIR "${path.join(scriptDir, 'installer', 'assets')}"`),
      'NSIS script writes the absolute OUT_FILE and ASSETS_DIR paths',
    );
    const infoLine = nsi.split('\n').find((l) => l.startsWith('StrCpy $InfoBeforeText ')) || '';
    ok(
      infoLine.startsWith('StrCpy $InfoBeforeText "') &&
        infoLine.endsWith('"') &&
        infoLine.includes('$\\r$\\n') &&
        !infoLine.includes('\r') &&
        infoLine.length > 60,
      'NSIS script embeds INFO_BEFORE_TEXT as one escaped StrCpy line with $\\r$\\n breaks',
    );
    ok(
      researchLayout.entries.every((e) => {
        const src = path.join(fakeStage, ...e.relPath.split('/'));
        const idx = e.relPath.lastIndexOf('/');
        const destDir = idx < 0 ? '$INSTDIR' : `$INSTDIR\\${e.relPath.slice(0, idx).replaceAll('/', '\\')}`;
        return nsi.includes(`SetOutPath "${destDir}"\nFile "${src}"`);
      }),
      'NSIS install snippet emits SetOutPath + File (absolute source) for every layout entry',
    );
    ok(
      !nsi.includes('File /r') &&
        nsi.includes(`File "${path.join(fakeStage, 'INSTALL.md')}"`) &&
        !/File "[^"]*Uninstall\.exe"/i.test(nsi) &&
        nsi.includes('SetOutPath "$INSTDIR"\n'),
      'NSIS install snippet copies INSTALL.md, never uses File /r and never copies Uninstall.exe',
    );
    ok(
      researchLayout.entries.every((e) => nsi.includes(`Delete "$INSTDIR\\${e.relPath.replaceAll('/', '\\')}"`)) &&
        !researchLayout.entries.some((e) => /uninstall\.exe/i.test(e.relPath)) &&
        !/Delete "[^"]*Uninstall\.exe"/i.test(nsi),
      'NSIS uninstall snippet deletes every layout entry under $INSTDIR and never Uninstall.exe',
    );
    ok(
      OBSOLETE_BUNDLE_FILES.length === 7 &&
        OBSOLETE_BUNDLE_FILES.every((rel) => rel.startsWith('Contents/')) &&
        OBSOLETE_BUNDLE_FILES.every((rel) => nsi.includes(`Delete "$INSTDIR\\Netmusic.vst3\\${rel.replaceAll('/', '\\')}"`)) &&
        nsi.includes('Delete "$INSTDIR\\Netmusic.vst3\\Contents\\Resources\\skey.onnx"') &&
        nsi.includes('Delete "$INSTDIR\\Netmusic.vst3\\Contents\\Resources\\licenses\\skey-weights-NOTICE.txt"') &&
        nsi.includes('Delete "$INSTDIR\\Netmusic.vst3\\Contents\\Resources\\keynet.onnx"') &&
        nsi.includes(
          'Delete "$INSTDIR\\Netmusic.vst3\\Contents\\Resources\\licenses\\musical-key-cnn-LICENSE.txt"',
        ) &&
        nsi.includes(
          'Delete "$INSTDIR\\Netmusic.vst3\\Contents\\Resources\\licenses\\musical-key-cnn-rs-SOURCE.md"',
        ),
      'NSIS preinstall cleanup deletes the obsolete S-KEY / keynet payload under $INSTDIR\\Netmusic.vst3\\Contents',
    );
    ok(!/\{\{[^}]*\}\}/.test(nsi) && !nsi.includes('{{'), 'rendered NSIS script has no leftover placeholders');

    // escaping: NSIS double-quoted string rules
    ok(escapeNsisString('plain text') === 'plain text', 'escapeNsisString keeps plain text unchanged');
    ok(escapeNsisString('a$b') === 'a$$b', 'escapeNsisString doubles the dollar sign (NSIS variable/escape prefix)');
    ok(escapeNsisString('say "hi"') === 'say $\\"hi$\\"', 'escapeNsisString turns a double quote into $\\"');
    ok(escapeNsisString('"') === '$\\"', 'escapeNsisString escapes a lone quote as $\\" (never $$$\\")');
    ok(
      escapeNsisString('$"') === '$$$\\"' && escapeNsisString('$"') !== '$$$$\\"',
      'escapeNsisString escapes adjacent $" in a single pass ($$ plus $\\", no double escaping)',
    );
    ok(
      escapeNsisString('C:\\Program Files\\Netmusic') === 'C:\\Program Files\\Netmusic',
      'escapeNsisString keeps backslashes (not an escape character in NSIS)',
    );
    expectPkgError(() => escapeNsisString('a\nb'), 'escapeNsisString rejects LF', '不能包含换行');
    expectPkgError(() => escapeNsisString('a\rb'), 'escapeNsisString rejects CR', '不能包含换行');
    expectPkgError(() => escapeNsisString('a\0b'), 'escapeNsisString rejects NUL', '不能包含换行');
    expectPkgError(() => escapeNsisString('{app}'), 'escapeNsisString rejects braces', '花括号');

    ok(
      escapeNsisInfoBeforeText('line1\r\nline2\nline3') === 'line1$\\r$\\nline2$\\r$\\nline3',
      'escapeNsisInfoBeforeText normalises CRLF/LF and maps newlines to $\\r$\\n',
    );
    ok(
      escapeNsisInfoBeforeText('"') === '$\\"',
      'escapeNsisInfoBeforeText escapes a lone quote as $\\" (no $$$\\" double escaping)',
    );
    ok(
      escapeNsisInfoBeforeText('$"') === '$$$\\"' && escapeNsisInfoBeforeText('$"') !== '$$$$\\"',
      'escapeNsisInfoBeforeText escapes adjacent $" in a single pass (no $$$$ double escaping)',
    );
    ok(
      escapeNsisInfoBeforeText('价格 $100 "含税"') === '价格 $$100 $\\"含税$\\"',
      'escapeNsisInfoBeforeText escapes $ and " in mixed text',
    );
    ok(
      escapeNsisInfoBeforeText('a\r\nb') === escapeNsisInfoBeforeText('a\nb'),
      'escapeNsisInfoBeforeText produces identical output for CRLF and LF input',
    );
    expectPkgError(() => escapeNsisInfoBeforeText('a\rb'), 'escapeNsisInfoBeforeText rejects a lone CR', '孤立');
    expectPkgError(() => escapeNsisInfoBeforeText('a\0b'), 'escapeNsisInfoBeforeText rejects NUL', 'NUL');

    // snippet generators (pure)
    ok(
      renderNsisInstallFiles(
        { entries: [{ relPath: 'INSTALL.md' }, { relPath: 'Netmusic.vst3/Contents/Resources/a.onnx' }] },
        'C:\\stage dir',
      ) ===
        'SetOutPath "$INSTDIR"\n' +
          'SetOutPath "$INSTDIR"\n' +
          'File "C:\\stage dir\\INSTALL.md"\n' +
          'SetOutPath "$INSTDIR\\Netmusic.vst3\\Contents\\Resources"\n' +
          'File "C:\\stage dir\\Netmusic.vst3\\Contents\\Resources\\a.onnx"',
      'renderNsisInstallFiles emits the reset SetOutPath, per-entry SetOutPath and absolute File lines',
    );
    ok(
      renderNsisUninstallDeleteLines({
        entries: [{ relPath: 'INSTALL.md' }, { relPath: 'Netmusic.vst3/Contents/Resources/a.onnx' }],
      }) === 'Delete "$INSTDIR\\INSTALL.md"\nDelete "$INSTDIR\\Netmusic.vst3\\Contents\\Resources\\a.onnx"',
      'renderNsisUninstallDeleteLines deletes every layout entry under $INSTDIR',
    );
    ok(
      renderNsisPreinstallCleanup() ===
        'Delete "$INSTDIR\\Netmusic.vst3\\Contents\\Resources\\skey.onnx"\n' +
          'Delete "$INSTDIR\\Netmusic.vst3\\Contents\\Resources\\licenses\\skey-weights-NOTICE.txt"\n' +
          'Delete "$INSTDIR\\Netmusic.vst3\\Contents\\Resources\\keynet.onnx"\n' +
          'Delete "$INSTDIR\\Netmusic.vst3\\Contents\\Resources\\licenses\\musical-key-cnn-LICENSE.txt"\n' +
          'Delete "$INSTDIR\\Netmusic.vst3\\Contents\\Resources\\licenses\\musical-key-cnn-rs-LICENSE.txt"\n' +
          'Delete "$INSTDIR\\Netmusic.vst3\\Contents\\Resources\\licenses\\musical-key-cnn-rs-LICENSE-ROSA.txt"\n' +
          'Delete "$INSTDIR\\Netmusic.vst3\\Contents\\Resources\\licenses\\musical-key-cnn-rs-SOURCE.md"',
      'renderNsisPreinstallCleanup maps every OBSOLETE_BUNDLE_FILES entry (S-KEY, keynet and MusicalKeyCNN licenses) under $INSTDIR\\Netmusic.vst3',
    );
    expectPkgError(
      () => renderNsisInstallFiles({ entries: [{ relPath: 'Netmusic.vst3/a$b.txt' }] }, 'C:\\stage'),
      'renderNsisInstallFiles rejects a $ in a layout entry path',
      '非法字符',
    );
    expectPkgError(
      () => renderNsisInstallFiles({ entries: [{ relPath: 'Netmusic.vst3/a"b.txt' }] }, 'C:\\stage'),
      'renderNsisInstallFiles rejects a double quote in a layout entry path',
      '非法字符',
    );
    expectPkgError(
      () => renderNsisInstallFiles({ entries: [{ relPath: 'Netmusic.vst3/a.txt' }] }, 'C:\\st$age'),
      'renderNsisInstallFiles rejects a $ in the stage path',
      '非法字符',
    );
    expectPkgError(
      () => renderNsisInstallFiles({ entries: [{ relPath: '../evil.txt' }] }, 'C:\\stage'),
      'renderNsisInstallFiles rejects traversal layout entries',
      '非法',
    );
    expectPkgError(
      () => renderNsisUninstallDeleteLines({ entries: [{ relPath: 'Netmusic.vst3/a$b.txt' }] }),
      'renderNsisUninstallDeleteLines rejects a $ in a layout entry path',
      '非法字符',
    );
    expectPkgError(
      () => renderNsisPreinstallCleanup(['Contents/a$b.txt']),
      'renderNsisPreinstallCleanup rejects a $ in an obsolete path',
      '非法字符',
    );
    expectPkgError(
      () => renderNsisPreinstallCleanup(['Contents/a"b.txt']),
      'renderNsisPreinstallCleanup rejects a double quote in an obsolete path',
      '非法字符',
    );
    expectPkgError(
      () => renderNsisPreinstallCleanup(['Contents/../evil.onnx']),
      'renderNsisPreinstallCleanup rejects traversal obsolete paths',
      '非法',
    );
    expectPkgError(
      () => renderNsisPreinstallCleanup(['model/evil.onnx']),
      'renderNsisPreinstallCleanup requires the Contents/ prefix',
      'Contents/',
    );
    expectPkgError(
      () => renderNsisPreinstallCleanup(['Contents/a\nb']),
      'renderNsisPreinstallCleanup rejects newlines in obsolete paths',
      '非法字符',
    );

    // renderNsisScript rejections (pure, no makensis)
    expectPkgError(
      () => renderSynthetic({ plan: { ...researchPlan, version: '0.2.0\n[Run]' } }),
      'renderNsisScript rejects a version string carrying a newline',
      '版本号',
    );
    expectPkgError(
      () => renderSynthetic({ stageDir: 'C:\\x\nRun: evil' }),
      'renderNsisScript rejects a newline inside an interpolated path',
      '非法字符',
    );
    expectPkgError(
      () => renderSynthetic({ outDir: 'C:\\{tmp}\\out' }),
      'renderNsisScript rejects braces in interpolated scalar paths (NSIS constants)',
      '花括号',
    );
    expectPkgError(
      () => renderSynthetic({ stageDir: 'C:\\a$b\\stage' }),
      'renderNsisScript rejects a dollar sign in an interpolated stage path',
      '非法字符',
    );
    expectPkgError(
      () => renderSynthetic({ stageDir: 'C:\\a "quoted" dir' }),
      'renderNsisScript rejects a double quote in an interpolated stage path',
      '非法字符',
    );
    expectPkgError(
      () => renderSynthetic({ setupName: 'bad name.exe' }),
      'renderNsisScript rejects an illegal setup file name',
      '安装器输出文件名非法',
    );
    expectPkgError(
      () =>
        renderNsisScript(
          { plan: researchPlan, setupName: researchSetupName, stageDir: fakeStage, outDir: fakeOut },
          syntheticTemplate.replace('{{NSIS_PREINSTALL_CLEANUP}}', ''),
        ),
      'renderNsisScript rejects a template missing one of the 15 placeholders',
      '缺少占位符',
    );
    expectPkgError(
      () =>
        renderNsisScript(
          { plan: researchPlan, setupName: researchSetupName, stageDir: fakeStage, outDir: fakeOut },
          `${syntheticTemplate}\n; {{BOGUS}}`,
        ),
      'renderNsisScript rejects an unknown placeholder in the template',
      '未知占位符',
    );
    expectPkgError(
      () =>
        renderNsisScript(
          { plan: researchPlan, setupName: researchSetupName, stageDir: fakeStage, outDir: fakeOut },
          `${syntheticTemplate}\n; {{ unterminated`,
        ),
      'renderNsisScript rejects an unterminated {{ placeholder',
      '残留',
    );

    // readLogText: installer logs (UTF-16LE BOM / UTF-8 BOM / plain UTF-8), pure in-memory Buffers
    ok(
      readLogText(Buffer.concat([Buffer.from([0xff, 0xfe]), Buffer.from('安装日志 OK\r\n', 'utf16le')])) ===
        '安装日志 OK\r\n',
      'readLogText decodes UTF-16LE with BOM and strips the BOM',
    );
    ok(
      readLogText(Buffer.concat([Buffer.from([0xef, 0xbb, 0xbf]), Buffer.from('安装日志 OK\n', 'utf8')])) ===
        '安装日志 OK\n',
      'readLogText decodes UTF-8 with BOM and strips the BOM',
    );
    ok(
      readLogText(Buffer.from('plain utf8 日志\n', 'utf8')) === 'plain utf8 日志\n',
      'readLogText decodes plain UTF-8',
    );
    ok(readLogText(path.join(tmp, 'missing-log-file.txt')) === '', 'readLogText returns empty text for a missing file');

    // real NSIS template contract: scripts/installer/netmusic.nsi must declare exactly the 15
    // placeholders that renderNsisScript fills (and nothing else with `{{`).
    const realTemplatePath = path.join(scriptDir, 'installer', 'netmusic.nsi');
    ok(fs.existsSync(realTemplatePath), `scripts/installer/netmusic.nsi exists (${realTemplatePath})`);
    const realTemplate = fs.readFileSync(realTemplatePath, 'utf8');
    const realTokenSet = new Set([...realTemplate.matchAll(/\{\{([^{}]*)\}\}/g)].map((m) => m[1]));
    const expectedTemplateKeys = [...NSIS_TEMPLATE_KEYS].sort();
    ok(
      NSIS_TEMPLATE_KEYS.length === 15 &&
        realTokenSet.size === 15 &&
        JSON.stringify([...realTokenSet].sort()) === JSON.stringify(expectedTemplateKeys),
      'scripts/installer/netmusic.nsi declares exactly the 15 NSIS template placeholders',
    );
    ok(
      !realTemplate.replace(/\{\{[A-Za-z0-9_]+\}\}/g, '').includes('{{'),
      'scripts/installer/netmusic.nsi has no stray {{ outside the 15 placeholders',
    );
    ok(
      JSON.stringify(
        Object.keys(
          buildNsisTemplateVars({ plan: researchPlan, setupName: researchSetupName, stageDir: fakeStage, outDir: fakeOut }),
        ).sort(),
      ) === JSON.stringify(expectedTemplateKeys),
      'renderNsisScript fills exactly the same 15 keys the template declares',
    );

    // CLI argument parsing
    const parsedArgs = parseCliArgs([
      '--mode',
      'non-commercial-research',
      '--skip-build',
      '--repo-root',
      'D:\\repo',
      '--manifest',
      'm.json',
      '--out-dir',
      'D:\\out',
      '--stage-dir',
      'D:\\stage',
      '--release-notes',
    ]);
    ok(
      parsedArgs.mode === 'non-commercial-research' &&
        parsedArgs.skipBuild === true &&
        parsedArgs.releaseNotes === true &&
        parsedArgs.selfTest === false &&
        parsedArgs.repoRoot === 'D:\\repo' &&
        parsedArgs.manifest === 'm.json' &&
        parsedArgs.outDir === 'D:\\out' &&
        parsedArgs.stageDir === 'D:\\stage',
      'parseCliArgs parses every supported flag',
    );
    const defaultArgs = parseCliArgs([]);
    ok(
      defaultArgs.mode === 'public' &&
        defaultArgs.skipBuild === false &&
        defaultArgs.releaseNotes === false &&
        defaultArgs.selfTest === false &&
        defaultArgs.repoRoot === null &&
        defaultArgs.outDir === null &&
        defaultArgs.stageDir === null,
      'parseCliArgs defaults to a public packaging run',
    );
    ok(parseCliArgs(['--self-test']).selfTest === true, 'parseCliArgs recognises --self-test');
    expectPkgError(() => parseCliArgs(['--stub-exe', 'build\\setup-stub.exe']), 'parseCliArgs rejects the removed --stub-exe flag', '--stub-exe 已移除');
    expectPkgError(() => parseCliArgs(['--skip-setup-build']), 'parseCliArgs rejects the removed --skip-setup-build flag', '--skip-setup-build 已移除');
    expectPkgError(() => parseCliArgs(['--bogus']), 'parseCliArgs rejects unknown flags', '未知的命令行参数');
    expectPkgError(() => parseCliArgs(['--mode']), 'parseCliArgs rejects a missing flag value', '缺少参数值');
    expectPkgError(() => parseCliArgs(['--out-dir', '--mode', 'public']), 'parseCliArgs rejects a flag value that is another flag', '缺少参数值');
    expectPkgError(() => parseCliArgs(['--mode', 'bogus']), 'parseCliArgs rejects an unknown mode', '未知的打包模式');
    expectPkgError(() => parseCliArgs(['--pack']), 'parseCliArgs rejects the retired --pack flag', '未知的命令行参数');
    expectPkgError(() => parseCliArgs(['--verify']), 'parseCliArgs rejects the retired --verify flag', '未知的命令行参数');

    // check-release-tag script
    const goodTag = spawnSync(process.execPath, [path.join(scriptDir, 'check-release-tag.mjs'), `v${version}`], {
      encoding: 'utf8',
    });
    ok(goodTag.status === 0, 'check-release-tag accepts v<VERSION>');
    const badTag = spawnSync(process.execPath, [path.join(scriptDir, 'check-release-tag.mjs'), 'v9.9.9'], {
      encoding: 'utf8',
    });
    ok(badTag.status !== 0 && badTag.stderr.includes('不一致'), 'check-release-tag rejects a mismatched tag with a Chinese error');

    // CLI end-to-end (offline): the license gate refuses before any build or NSIS compile, the
    // staging directory is cleared, and no output directory is created.
    const tmpRepo = path.join(tmp, 'repo');
    fs.mkdirSync(tmpRepo, { recursive: true });
    fs.copyFileSync(path.join(defaultRepo, 'VERSION'), path.join(tmpRepo, 'VERSION'));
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
        notesOut.includes('Contents\\Resources') &&
        !notesOut.includes('.zip') &&
        !/\{\{[A-Za-z0-9_]+\}\}/.test(notesOut),
      '--release-notes emits setup.exe notes with restriction banner, bundle model path and no zip residue',
    );

    // --- pre-rendered vinyl rotation frames (assets/rail-vinyl-f0..15.bmp) ---
    const bmpBase = fs.readFileSync(path.join(NSIS_ASSETS_DIR, 'rail-vinyl.bmp'));
    const frameBufs = [];
    for (let i = 0; i < 16; i++) {
      frameBufs.push(fs.readFileSync(path.join(NSIS_ASSETS_DIR, `rail-vinyl-f${i}.bmp`)));
    }
    const bmpHeaderOk = (b) =>
      b.length === 54 + 432 * 144 &&
      b.toString('ascii', 0, 2) === 'BM' &&
      b.readUInt32LE(10) === 54 &&
      b.readUInt32LE(14) === 40 &&
      b.readInt32LE(18) === 144 &&
      b.readInt32LE(22) === 144 &&
      b.readUInt16LE(28) === 24 &&
      b.readUInt32LE(30) === 0;
    ok(bmpHeaderOk(bmpBase) && frameBufs.every(bmpHeaderOk), 'rail-vinyl frames are 144x144 24-bit BI_RGB bitmaps');
    ok(frameBufs[0].equals(bmpBase), 'rail-vinyl-f0 is byte-identical to rail-vinyl.bmp');
    const frameHashes = frameBufs.map((b) => crypto.createHash('sha256').update(b).digest('hex'));
    ok(new Set(frameHashes).size === 16, 'all 16 rail-vinyl frames have distinct sha256 hashes');
    const diffCount = (a, b) => {
      let n = 0;
      for (let o = 54; o + 2 < a.length; o += 3) {
        if (Math.abs(a[o] - b[o]) > 8 || Math.abs(a[o + 1] - b[o + 1]) > 8 || Math.abs(a[o + 2] - b[o + 2]) > 8) n++;
      }
      return n;
    };
    const adjDiffs = frameBufs.map((b, i) => diffCount(b, frameBufs[(i + 1) % 16]));
    ok(
      adjDiffs.every((d) => d >= 60 && d <= 1200),
      `adjacent rail-vinyl frames differ by ${Math.min(...adjDiffs)}..${Math.max(...adjDiffs)} px (visible turn, no whole-image churn)`,
    );
    const cornerOk = (b) => {
      for (const [x, y] of [[0, 0], [143, 0], [0, 143], [143, 143]]) {
        const row = 143 - y; // BMP rows are stored bottom-up
        const o = 54 + row * 432 + x * 3;
        if (b[o] !== 0x14 || b[o + 1] !== 0x12 || b[o + 2] !== 0x12) return false;
      }
      return true;
    };
    ok(frameBufs.every(cornerOk), 'rail-vinyl frame corners stay #121214 (the rotated disc never shows black corners)');
    const nsiText = fs.readFileSync(NSIS_TEMPLATE, 'utf8');
    ok(
      Array.from({ length: 16 }, (_, i) => nsiText.includes('File "${T_ASSETS_DIR}\\rail-vinyl-f' + i + '.bmp"')).every(Boolean) &&
        nsiText.includes('$PLUGINSDIR\\rail-vinyl-f$R0.bmp'),
      'netmusic.nsi unpacks and loads all 16 rail-vinyl frames',
    );

    // --- Issue #28: uninstall permissions, Start Menu entry, optional data cleanup ---
    const nsiLf = nsiText.replace(/\r\n/g, '\n');
    const nsiFnBody = (name) => {
      const m = new RegExp(`Function ${name.replace('.', '\\.')}\\b[\\s\\S]*?FunctionEnd`).exec(nsiLf);
      return m ? m[0] : '';
    };
    const elevateBody = nsiFnBody('un.DoElevateAndQuit');
    const evalBody = nsiFnBody('un.EvalElevate');
    const buildParamsBody = nsiFnBody('un.BuildElevateParams');
    ok(
      nsiText.includes('Function un.BuildElevateParams') &&
        nsiText.includes('Function un.EvalElevate') &&
        nsiText.includes('Function un.ComputeElevateFlags') &&
        nsiText.includes('Function un.WriteExitCodeFile') &&
        buildParamsBody.includes('/ELEVATEDCHILD') &&
        buildParamsBody.includes('/S /EXITCODEFILE=$\\"$R3$\\"') &&
        elevateBody.includes('ShellExecuteW') &&
        elevateBody.includes('event=un-elev') &&
        nsiText.includes('/UELEVDRY') &&
        nsiText.includes('/UESIM'),
      'netmusic.nsi implements uninstaller elevation (EvalElevate / BuildElevateParams / exit-code file / dry-run switch)',
    );
    ok(
      (nsiText.match(/ShellExecuteW/g) || []).length === 3 &&
        nsiFnBody('ElevateSilentParent').includes('ShellExecuteW') &&
        elevateBody.includes('ShellExecuteW') &&
        /\$\{If\} \$Sandbox == 0\n\s*\$\{AndIf\} \$UnShouldElev == 1\n\s*Call un\.DoElevateAndQuit/.test(nsiLf),
      'ShellExecuteW elevation is limited to the installer parent and un.DoElevateAndQuit, and the uninstaller call is guarded by $Sandbox == 0',
    );
    ok(
      /\$\{If\} \$EvSandbox == 1\n\s*Return/.test(evalBody) &&
        /\$\{If\} \$EvChild == 1\n\s*Return/.test(evalBody) &&
        /\$\{If\} \$EvIsElevated == 1\n\s*Return/.test(evalBody) &&
        /\$\{If\} \$EvUseHklm == 1\n\s*StrCpy \$R2 1/.test(evalBody) &&
        /\$\{If\} \$EvDirWritable == 0\n\s*StrCpy \$R2 1/.test(evalBody),
      'un.EvalElevate never elevates sandbox / elevated-child / already-elevated runs and elevates on HKLM or non-writable system dir',
    );
    ok(
      buildParamsBody.includes('/UNINSTALLSUBKEY=$CurrentName') &&
        buildParamsBody.includes('/PREVSUBKEY=$PrevSubKeyArg') &&
        buildParamsBody.includes('/FLREGKEY=$FlRegKeyArg') &&
        buildParamsBody.includes('/WAIT_PID=$WaitPid') &&
        buildParamsBody.includes('/LOG=$\\"$LogPath$\\"') &&
        !buildParamsBody.includes('Netmusic.VST3.G1oow'),
      'un.BuildElevateParams passes sandbox keys through unchanged, never rewrites them to the production key and quotes /LOG',
    );
    ok(
      elevateBody.includes('Sleep 300') &&
        elevateBody.includes('IntOp $R6 $R6 + 1') &&
        elevateBody.includes('${If} $R6 > 2000') &&
        elevateBody.includes('SetErrorLevel $R8') &&
        elevateBody.includes('SetErrorLevel 1223') &&
        /\$\{EndIf\}\n  SetErrorLevel 0\n  Quit/.test(elevateBody),
      'silent elevation mirrors the child exit code via a bounded poll (300ms x 2000), UAC cancel -> 1223 and GUI handoff -> 0',
    );
    const writeKeyBody = nsiFnBody('WriteUninstallKey');
    const uninstallStringLines = writeKeyBody
      .split('\n')
      .filter((l) => l.includes('UninstallString') || l.includes('QuietString'))
      .join('\n');
    ok(
      !/\/STARTMENUDIR|\/DATADIR|\/CLEANUSERDATA|\/UELEVDRY|\/UESIM/.test(writeKeyBody) &&
        /\$\{If\} \$Sandbox == 1\n\s*StrCpy \$UninstallString '\$UninstallString \/UNINSTALLSUBKEY=\$CurrentName'/.test(writeKeyBody) &&
        uninstallStringLines.includes('"$INSTDIR\\Uninstall.exe" $R0') &&
        uninstallStringLines.includes('"$INSTDIR\\Uninstall.exe" /S $R0'),
      'WriteUninstallKey keeps UninstallString/QuietUninstallString free of sandbox test parameters (only /UNINSTALLSUBKEY under $Sandbox == 1)',
    );
    ok(
      writeKeyBody.includes('NetmusicSmPath') &&
        writeKeyBody.includes('NetmusicSmDir') &&
        writeKeyBody.includes('NetmusicDataDir') &&
        nsiFnBody('CreateUninstallShortcut').includes('CreateShortCut "$SmPath" "$INSTDIR\\Uninstall.exe" "$R0"') &&
        nsiText.includes('\\卸载 Netmusic VST3.lnk'),
      'installer creates the Start Menu uninstall shortcut and records NetmusicSmPath / NetmusicSmDir / NetmusicDataDir metadata',
    );
    const cleanSmBody = nsiFnBody('un.CleanShortcut');
    ok(
      cleanSmBody.includes('\\卸载 Netmusic VST3.lnk') &&
        cleanSmBody.includes('reason=suffix') &&
        cleanSmBody.includes('RMDir "$R6"') &&
        !cleanSmBody.includes('RMDir /r') &&
        cleanSmBody.includes('\\Netmusic') &&
        nsiFnBody('un.DoUninstall').includes('Call un.CleanShortcut'),
      'un.CleanShortcut deletes only the fixed-suffix shortcut and removes the empty Netmusic folder non-recursively',
    );
    ok(
      nsiText.includes('StrCpy $CleanUserData 0') &&
        (nsiFnBody('un.DoUninstall').match(/Call un\.CleanUserDataDir/g) || []).length === 1 &&
        /\$\{If\} \$CleanUserData == 1\n\s*StrCpy \$0 84\n\s*StrCpy \$1 "清理个人设置与本地缓存…"\n\s*Call un\.UiSetUnProgress\n\s*Call un\.CleanUserDataDir\n\s*\$\{EndIf\}/.test(
          nsiFnBody('un.DoUninstall'),
        ),
      'optional data cleanup is off by default ($CleanUserData 0) and only invoked under the $CleanUserData == 1 gate',
    );
    const cleanDataBody = nsiFnBody('un.CleanUserDataDir');
    const cleanRmR = cleanDataBody.split('\n').filter((l) => /RMDir\s+\/r/i.test(l));
    ok(
      cleanRmR.length === 3 &&
        cleanRmR.every((l) => /\$DataDirClean\\(cache|logs|updates)"/.test(l)) &&
        !/RMDir\s+\/r\s+"?\$DataDirClean"?\s*$/m.test(cleanDataBody) &&
        cleanDataBody.includes('Delete "$DataDirClean\\config.json"') &&
        cleanDataBody.includes('RMDir "$DataDirClean"') &&
        cleanDataBody.includes('reason=real-data-dir'),
      'un.CleanUserDataDir removes only config.json / cache / logs / updates with a non-recursive root RMDir and guards the real data dir',
    );
    ok(
      !nsiLf.split('\n').some((l) => /RMDir[^\n]*NetmusicVST/i.test(l)) &&
        !/RMDir\s+\/r\s+"?\$INSTDIR"?/i.test(nsiText),
      'no template line combines RMDir with the literal NetmusicVST data dir and $INSTDIR is never removed recursively',
    );
    ok(
      !/\bMessageBox\b/.test(nsiText) && !/taskkill/i.test(nsiText) && !/Stop-Process/i.test(nsiText),
      'netmusic.nsi never uses MessageBox, taskkill or Stop-Process (in-page labels only, FL Studio is never force-killed)',
    );
    const lockBody = nsiFnBody('un.CheckPluginLocked');
    ok(
      lockBody.includes('CreateFileW') &&
        lockBody.includes('i 0x80000000, i 0, p 0, i 3') &&
        nsiFnBody('un.OnU1Confirm').includes('Call un.TryStartUninstall') &&
        nsiFnBody('un.OnU1Recheck').includes('Call un.CheckPluginLocked') &&
        nsiFnBody('un.TryStartUninstall').includes('event=uninstall-blocked reason=file-locked') &&
        nsiFnBody('un.DoUninstall').includes('StrCpy $FinalExitCode 5'),
      'uninstaller U1 blocks on a locked plugin DLL (exclusive CreateFileW probe), re-checks on demand and reports honest exit code 5',
    );
    ok(
      installResearch.includes('卸载 Netmusic VST3') &&
        installResearch.includes('/S /CURRENTUSER') &&
        installResearch.includes('/S /ALLUSERS') &&
        installResearch.includes('/NOSHORTCUTS=1') &&
        installResearch.includes('Remove-Item') &&
        installResearch.includes('1223') &&
        installResearch.includes('安装的应用') &&
        installResearch.includes('应用和功能'),
      'INSTALL.md documents the three uninstall entry points, per-mode silent commands, UAC exit code 1223, /NOSHORTCUTS=1 and manual Remove-Item cleanup',
    );
    ok(
      notesResearch.includes('卸载 Netmusic VST3') &&
        notesResearch.includes('/S /CURRENTUSER') &&
        notesResearch.includes('/S /ALLUSERS') &&
        notesResearch.includes('Remove-Item') &&
        notesPublic.includes('卸载 Netmusic VST3') &&
        notesPublic.includes('/S /CURRENTUSER'),
      'release notes document the Start Menu uninstall entry, per-mode silent uninstall commands and manual data-dir cleanup',
    );
    console.log(`PACKAGE SELF-TEST OK (${checks} assertions)`);
  } finally {
    fs.rmSync(tmp, { recursive: true, force: true });
  }
}

//--- entry -------------------------------------------------------------------------------------------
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
