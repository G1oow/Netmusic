#!/usr/bin/env node
// Packages a distributable Netmusic VST3 release installer (*-setup.exe) from the single asset
// manifest (scripts/bundle-assets.mjs) and the repo version source (VERSION) with Inno Setup 6:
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
// - Compiles the generated Inno script (scripts/installer/netmusic.iss -> .toolchain/inno/ISCC.exe)
//   into <outDir>/<setupName>, writes <setup>.sha256, then verifies the installer: silent install
//   into a temporary directory whose path contains Chinese and spaces, installed tree (hashes,
//   bundle model placement + real ONNX inference, probe smoke test, data-dir derivation, uninstall
//   registry entry), overwrite install, tamper rejection and uninstall safety.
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
import { loadVersion, PROJECT_NAME, VENDOR, releaseBaseName } from './version.mjs';

const scriptDir = path.dirname(fileURLToPath(import.meta.url));
const defaultRepo = path.resolve(scriptDir, '..');
const INNO_TEMPLATE = path.join(scriptDir, 'installer', 'netmusic.iss');

export class PackageError extends Error {}

const MODES = ['public', 'non-commercial-research'];

// Install layout limits (per entry / total payload).
const MAX_ENTRY_SIZE = 256 * 1024 * 1024;
const MAX_TOTAL_SIZE = 512 * 1024 * 1024;

// Inno Setup installer identity. The AppId is fixed so upgrades overwrite the same installation
// and Windows "Apps & features" keeps a single entry.
const INNO_APP_ID = `${PROJECT_NAME}.VST3.${VENDOR}`;
const INNO_APP_NAME = `${PROJECT_NAME} VST3`;
const INNO_UNINSTALL_DISPLAY_NAME = `${PROJECT_NAME} VST3 插件`;
const INNO_UNINSTALL_KEY = `${INNO_APP_ID}_is1`;
const HKCU_UNINSTALL_ROOT = 'HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall';
const HKCU_UNINSTALL_KEY = `${HKCU_UNINSTALL_ROOT}\\${INNO_UNINSTALL_KEY}`;
// Files the Inno Setup uninstaller writes into {app} on its own (never part of the payload).
const INNO_UNINSTALLER_FILES = ['unins000.exe', 'unins000.dat', 'unins000.msg'];
const MODEL_BUNDLE_TARGET_PREFIX = 'Contents/Resources/';

// Default install directory (Inno `{app}`) of a fresh install: a `Netmusic` subfolder of the
// standard VST3 directory, so the last path segment is the product name (issue #22) while the
// parent stays in FL Studio's default VST3 scan directory. An explicit `/DIR=<dir>` is used
// verbatim as `{app}` instead — no extra `Netmusic` segment is appended.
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
// Maps a package plan onto the installed layout under <InstallDir> (the Inno `{app}` directory,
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
  // unins000.exe is generated by Inno Setup at install time (it is not part of the payload).
  return renderTree('<安装目录>', [...layout.paths, 'unins000.exe']);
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

// Text shown by the Inno Setup "information before installation" page (embedded in the installer;
// never part of the installed payload).
export function renderInfoBefore(plan, setupName) {
  const lines = [];
  if (plan.mode === 'non-commercial-research') {
    const list = (plan.restrictedAssets || []).map((a) => a.name).join('、') || '(未列出)';
    lines.push('⚠️ 仅限非商业研究用途（NON-COMMERCIAL RESEARCH ONLY）');
    lines.push(`本安装包包含仅限非商业研究的模型/权重：${list}。`);
    lines.push('不得用于商业用途，也不得作为公开常规发行版分发；仅限非商业研究、学习与个人评估使用。');
    lines.push('');
  }
  lines.push(`${PROJECT_NAME} ${plan.version} 安装前说明`);
  lines.push('');
  lines.push(`- 安装程序：${setupName}（Inno Setup 中文安装向导）。`);
  lines.push('- 安装模式：图形界面启动时可选择「为所有用户安装（管理员）」或「仅当前用户安装（无需管理员）」，');
  lines.push(`  默认目录分别是标准 VST3 目录下的 ${DEFAULT_INSTALL_DIR_ADMIN} 与 ${DEFAULT_INSTALL_DIR_USER}；`);
  lines.push('  安装目录即「直接包含 Netmusic.vst3 文件夹的那个目录」，向导中可浏览或输入自定义目录；');
  lines.push('  /DIR=<目录> 指定的目录原样作为安装目录使用，不再追加 Netmusic 子目录。');
  lines.push('- 安装内容：整个 Netmusic.vst3 插件 bundle 与 INSTALL.md。');
  lines.push('  插件二进制与 onnxruntime.dll 位于 Netmusic.vst3\\Contents\\x86_64-win\\；');
  lines.push('  本地分析模型（.onnx）与第三方许可位于 Netmusic.vst3\\Contents\\Resources\\（含 licenses\\）。');
  lines.push('  不再有外置的 model 目录，bundle 自包含，请不要只拷走 Netmusic.vst3 单文件。');
  lines.push('- 运行时数据（config.json、cache、logs）固定写入 %LOCALAPPDATA%\\NetmusicVST，安装目录保持纯净。');
  lines.push('- 建议先关闭 FL Studio 再安装；安装完成后卸载项会出现在 Windows「设置 → 应用 → 安装的应用」。');
  lines.push(`- 若安装到默认管理员目录 ${DEFAULT_INSTALL_DIR_ADMIN}（位于 FL Studio 默认扫描的标准 VST3 目录内），重新扫描通常即可找到插件；`);
  lines.push('  安装到其它目录时需在 FL Plugin Manager 添加该目录作为 VST3 搜索路径（详见安装后的 INSTALL.md）。');
  lines.push('- 本安装程序与插件 Netmusic.vst3 均未做代码签名，Windows SmartScreen 可能提示「未知发布者」；');
  lines.push('  请核对同目录 .sha256 校验值并仅从官方发布页下载。');
  if (plan.mode === 'non-commercial-research') {
    lines.push('- 本包为仅限非商业研究用途的构建（non-commercial-research）。');
  }
  lines.push('');
  return `${lines.join('\r\n')}`;
}

//--- Inno Setup script ------------------------------------------------------------------------------
// Escapes a value that is inserted into an Inno Setup double-quoted string. A literal `"` becomes
// `""`; CR/LF/NUL (script injection) and braces (Inno constants) are rejected outright.
export function escapeInnoString(value, what = '值') {
  const s = String(value ?? '');
  if (/[\r\n\0]/.test(s)) {
    throw new PackageError(`Inno 脚本插值${what}不能包含换行或 NUL 字符：${JSON.stringify(s)}`);
  }
  if (/[{}]/.test(s)) {
    throw new PackageError(`Inno 脚本插值${what}不能包含花括号（会被 Inno 当作常量展开）：${JSON.stringify(s)}`);
  }
  return s.replaceAll('"', '""');
}

function innoQuoted(value, what) {
  return `"${escapeInnoString(value, what)}"`;
}

// Destination directory under {app}: braces are ours ({app}) and the relative parent was already
// validated by innoDestDir, so only the surrounding quotes are added here.
function innoDestDirQuoted(destDir) {
  if (/[\r\n\0"]/.test(destDir)) {
    throw new PackageError(`Inno 目标目录含非法字符：${JSON.stringify(destDir)}`);
  }
  return `"${destDir}"`;
}

// Destination directory under {app} for one install-layout entry (Windows separators).
function innoDestDir(relPath) {
  const idx = relPath.lastIndexOf('/');
  if (idx < 0) return '{app}';
  const parent = relPath.slice(0, idx);
  if (/[\r\n\0{}"]/.test(parent)) {
    throw new PackageError(`安装布局条目路径含非法字符：${JSON.stringify(relPath)}`);
  }
  return `{app}\\${parent.replaceAll('/', '\\')}`;
}

// Pure function: builds the Inno Setup script text from the template and the staged layout.
export function renderInnoScript({ plan, setupName, stageDir, outDir, infoBeforeFile, layout = null }) {
  if (!plan || typeof plan.version !== 'string' || !/^\d+\.\d+\.\d+$/.test(plan.version)) {
    throw new PackageError(`版本号必须形如 major.minor.patch：${JSON.stringify(plan && plan.version)}`);
  }
  const outputBaseFilename = String(setupName ?? '').replace(/\.exe$/i, '');
  if (!/^[A-Za-z0-9._-]+$/.test(outputBaseFilename)) {
    throw new PackageError(`安装器输出文件名非法：${JSON.stringify(setupName)}`);
  }
  const resolvedLayout = layout || planInstallLayout(plan);
  const filesSection = resolvedLayout.entries
    .map((e) => {
      const src = path.join(stageDir, ...e.relPath.split('/'));
      return (
        `Source: ${innoQuoted(src, '的文件源路径')}; ` +
        `DestDir: ${innoDestDirQuoted(innoDestDir(e.relPath))}; ` +
        'Flags: ignoreversion'
      );
    })
    .join('\n');
  const vars = {
    APP_ID: escapeInnoString(INNO_APP_ID, ' AppId'),
    APP_NAME: escapeInnoString(INNO_APP_NAME, ' AppName'),
    APP_VERSION: escapeInnoString(plan.version, ' 版本号'),
    VERSION_QUAD: escapeInnoString(`${plan.version}.0`, ' 版本号'),
    APP_PUBLISHER: escapeInnoString(VENDOR, ' AppPublisher'),
    APP_PUBLISHER_URL: escapeInnoString('https://github.com/G1oow/Netmusic', ' AppPublisherURL'),
    APP_COMMENTS: escapeInnoString(`${PROJECT_NAME} VST3：网易云音乐链接解析与本地节拍分析插件`, ' AppComments'),
    SETUP_NAME: escapeInnoString(setupName, ' 安装器文件名'),
    OUTPUT_DIR: escapeInnoString(outDir, ' OutputDir'),
    OUTPUT_BASE_FILENAME: escapeInnoString(outputBaseFilename, ' OutputBaseFilename'),
    INFO_BEFORE_FILE: escapeInnoString(infoBeforeFile, ' InfoBeforeFile'),
    UNINSTALL_DISPLAY_NAME: escapeInnoString(INNO_UNINSTALL_DISPLAY_NAME, ' UninstallDisplayName'),
    FILES_SECTION: filesSection,
  };
  const template = fs.readFileSync(INNO_TEMPLATE, 'utf8');
  const out = substitute(template, vars);
  const leftover = /\{\{[A-Za-z0-9_]+\}\}/.exec(out);
  if (leftover) throw new PackageError(`Inno 脚本模板存在未替换的占位符：${leftover[0]}`);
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

function requireInnoCompiler(repoRoot) {
  const toolchainDir = toolchainDirFor(repoRoot);
  const isccExe = path.join(toolchainDir, 'inno', 'ISCC.exe');
  const languageFile = path.join(toolchainDir, 'inno', 'Languages', 'ChineseSimplified.isl');
  if (!fs.existsSync(isccExe) || !fs.existsSync(languageFile)) {
    throw new PackageError(
      `缺少 Inno Setup 编译器或简体中文语言文件：\n  ${isccExe}\n  ${languageFile}\n` +
        '请先运行 node scripts/bootstrap-toolchain.mjs 安装工具链（inno 组件）。',
    );
  }
  return { toolchainDir, isccExe, languageFile };
}

// Compiles the staged layout into <outDir>/<setupName> with Inno Setup and writes the .sha256 file.
function buildSetupWithInno({ plan, setupName, stageDir, outDir, repoRoot, layout }) {
  const { isccExe } = requireInnoCompiler(repoRoot);
  const setupPath = path.join(outDir, setupName);
  const shaPath = `${setupPath}.sha256`;
  const tempDir = fs.mkdtempSync(path.join(os.tmpdir(), 'netmusic-inno-'));
  try {
    const infoBeforeFile = path.join(tempDir, 'info-before.txt');
    fs.writeFileSync(infoBeforeFile, `\uFEFF${renderInfoBefore(plan, setupName)}`, 'utf8');
    const issPath = path.join(tempDir, 'Netmusic.iss');
    const issText = renderInnoScript({ plan, setupName, stageDir, outDir, infoBeforeFile, layout });
    fs.writeFileSync(issPath, `\uFEFF${issText}`, 'utf8');
    fs.mkdirSync(outDir, { recursive: true });
    console.log('[package] ISCC 编译中…');
    const res = spawnSync(isccExe, [issPath], {
      cwd: tempDir,
      encoding: 'utf8',
      maxBuffer: 32 * 1024 * 1024,
    });
    if (res.error) throw new PackageError(`无法运行 Inno Setup 编译器 ${isccExe}：${res.error.message}`);
    const outText = `${res.stdout || ''}${res.stderr || ''}`;
    if (res.status !== 0) {
      throw new PackageError(`Inno Setup 编译失败（exit ${res.status}）：\n${tailText(outText, 4000)}`);
    }
    if (!fs.existsSync(setupPath)) {
      throw new PackageError(`Inno Setup 未产出安装器 ${setupPath}：\n${tailText(outText, 2000)}`);
    }
    const setupBuf = fs.readFileSync(setupPath);
    if (setupBuf.length < 1024 || setupBuf.subarray(0, 2).toString('latin1') !== 'MZ') {
      throw new PackageError(`Inno Setup 产出的安装器不是有效的 PE 可执行文件：${setupPath}`);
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

function regExec(args) {
  return spawnSync('reg.exe', args, { encoding: 'utf8', maxBuffer: 16 * 1024 * 1024 });
}

function regKeyExists(key) {
  const res = regExec(['query', key]);
  return res.status === 0;
}

function regQueryValues(key) {
  const res = regExec(['query', key]);
  if (res.status !== 0) return null;
  const values = {};
  for (const line of String(res.stdout || '').replaceAll('\r', '').split('\n')) {
    const m = /^\s+(\S.*?)\s+(REG_[A-Z_]+)(?:\s+(.*))?$/.exec(line);
    if (m) values[m[1].trim()] = (m[3] || '').trim();
  }
  return values;
}

// Uninstall keys under HKCU whose values (UninstallString / InstallLocation / ...) point into
// rootDir. Used to remove test residue without ever touching a real installation elsewhere.
function uninstallKeysReferencing(rootDir) {
  const res = regExec(['query', HKCU_UNINSTALL_ROOT, '/s']);
  if (res.status !== 0) return [];
  const needle = normalizeDir(rootDir);
  const keys = [];
  let current = null;
  let block = '';
  const flush = () => {
    if (current && normalizeDir(block).includes(needle)) keys.push(current);
  };
  for (const raw of String(res.stdout || '').replaceAll('\r', '').split('\n')) {
    if (/^HKEY_/i.test(raw)) {
      flush();
      current = raw.trim();
      block = '';
    } else if (current) {
      block += `${raw}\n`;
    }
  }
  flush();
  return keys;
}

// Delete every HKCU uninstall key whose values point inside rootDir. Returns failure descriptions
// instead of throwing so both verify cleanup and the tamper loop can decide how to report them.
function deleteUninstallKeysReferencing(rootDir) {
  const failures = [];
  for (const key of uninstallKeysReferencing(rootDir)) {
    const del = regExec(['delete', key, '/f']);
    if (del.error || del.status !== 0) {
      const detail = del.error ? del.error.message : (del.stderr || del.stdout || '').trim() || `exit ${del.status}`;
      failures.push(`${key}（${detail}）`);
    }
  }
  return failures;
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
function verifyPackage({ plan, setupPath, shaPath, setupName, repoRoot, probeExe, nettestExe }) {
  // 1) .sha256 text and PE header of the compiled Inno Setup installer.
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
  const regBackupPath = path.join(verifyRoot, `uninstall-backup-${process.pid}.reg`);
  let regBackupMade = false;
  let modelTestExe = null;
  let mainErr = null;
  try {
    // 2) Protect a real user installation: back up an existing HKCU uninstall key first, restore in
    //    finally, and only delete residue keys that point inside verifyRoot.
    if (regKeyExists(HKCU_UNINSTALL_KEY)) {
      const exp = regExec(['export', HKCU_UNINSTALL_KEY, regBackupPath, '/y']);
      if (exp.status !== 0) {
        throw new PackageError(
          `无法备份已存在的卸载注册项 ${HKCU_UNINSTALL_KEY}：\n${exp.stdout || ''}${exp.stderr || ''}`,
        );
      }
      regBackupMade = true;
      console.log('[verify] 已备份现有卸载注册项');
    }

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

    const runSetup = (exe, args, logFile, label) => {
      const res = spawnSync(exe, [...args, '/LOG=' + logFile], {
        encoding: 'utf8',
        env: installEnv,
        maxBuffer: 32 * 1024 * 1024,
      });
      if (res.error) throw new PackageError(`无法运行${label} ${exe}：${res.error.message}`);
      if (res.status !== 0) {
        const logTail = fs.existsSync(logFile) ? tailText(fs.readFileSync(logFile, 'utf8'), 4000) : '(无安装日志)';
        const outTail = tailText(`${res.stdout || ''}${res.stderr || ''}`, 2000);
        throw new PackageError(
          `${label}失败（exit ${res.status}）：\n${outTail}\n--- Inno 日志尾部 ---\n${logTail}`,
        );
      }
      return res;
    };

    // 3) Silent install into a custom directory whose path contains Chinese and spaces.
    console.log('[verify] 静默安装到自定义目录…');
    const installLog = path.join(verifyRoot, 'install.log');
    runSetup(
      setupPath,
      ['/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/SP-', '/CURRENTUSER', '/DIR=' + installDir],
      installLog,
      '静默安装到自定义目录',
    );

    const uninstallKeyValues = regQueryValues(HKCU_UNINSTALL_KEY);
    if (!uninstallKeyValues) {
      throw new PackageError(`静默安装后未写入卸载注册项 ${HKCU_UNINSTALL_KEY}（Windows「应用和功能」集成缺失）`);
    }
    const expectedUninstaller = path.join(installDir, 'unins000.exe');
    const uninstallString = uninstallKeyValues.UninstallString || '';
    if (!normalizeDir(uninstallString).includes(normalizeDir(expectedUninstaller))) {
      throw new PackageError(
        `卸载注册项的 UninstallString 未指向安装目录下的 unins000.exe：\n  实际 ${uninstallString}\n  预期包含 ${expectedUninstaller}`,
      );
    }
    if (
      uninstallKeyValues.InstallLocation &&
      normalizeDir(uninstallKeyValues.InstallLocation) !== normalizeDir(installDir)
    ) {
      throw new PackageError(
        `卸载注册项的 InstallLocation 与安装目录不一致：\n  实际 ${uninstallKeyValues.InstallLocation}\n  预期 ${installDir}`,
      );
    }

    const isTopLevel = (rel) => !rel.includes('/');
    const collectInstalled = () =>
      collectFiles(installDir).filter(
        (rel) => !(isTopLevel(rel) && INNO_UNINSTALLER_FILES.includes(rel.toLowerCase())),
      );
    const assertTree = (phase, extraAllowed = []) => {
      const files = collectInstalled();
      const expectAll = [...expectedPaths, ...extraAllowed].sort();
      if (JSON.stringify(files) !== JSON.stringify(expectAll)) {
        throw new PackageError(
          `${phase}：安装目录文件清单与预期不一致：\n  预期 ${expectAll.join(', ')}\n  实际 ${files.join(', ')}`,
        );
      }
      for (const rel of expectedPaths) {
        const data = fs.readFileSync(path.join(installDir, ...rel.split('/')));
        const exp = expected.get(rel);
        if (data.length !== exp.size || sha256Buf(data) !== exp.sha256) {
          throw new PackageError(`${phase}：已安装文件与源不一致：${rel}`);
        }
      }
    };
    const checkInstalledTree = (phase) => assertTree(phase);
    checkInstalledTree('静默安装后');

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
    if (fs.existsSync(path.join(installDir, 'uninstall.exe'))) {
      throw new PackageError('安装目录不应包含旧版自研 uninstall.exe（卸载由 Inno 的 unins000.exe 完成）');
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
      'unins000.exe',
      '应用和功能',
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

    // 6) Model resolution + real ONNX inference from the bundle's Contents\Resources directory.
    const modelNames = plan.activeModelAssets.map((a) => a.name);
    if (modelNames.length === 0) throw new PackageError('安装布局缺少模型资产，无法验证 bundle 内模型加载');
    const expectedModelDir = path.join(bundleDir, 'Contents', 'Resources');
    console.log('[verify] 模型解析与真实推理…');
    for (const name of modelNames) {
      const mp = spawnSync(nettestExe, ['modelpath', '--module-dir', binDir, name], {
        encoding: 'utf8',
        env: baseEnv,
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
    const mpExclusive = spawnSync(nettestExe, ['modelpath', '--module-dir', binDir, modelNames[0]], {
      encoding: 'utf8',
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

    // 7) Overwrite install: a second silent run into the same directory keeps user files intact.
    console.log('[verify] 覆盖安装…');
    const userBefore = path.join(installDir, 'user-before-reinstall.txt');
    fs.writeFileSync(userBefore, 'user file that a reinstall must keep\n', 'utf8');
    const reinstallLog = path.join(verifyRoot, 'reinstall.log');
    runSetup(
      setupPath,
      ['/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/SP-', '/CURRENTUSER', '/DIR=' + installDir],
      reinstallLog,
      '覆盖安装',
    );
    assertTree('覆盖安装后', ['user-before-reinstall.txt']);
    if (fs.readFileSync(userBefore, 'utf8') !== 'user file that a reinstall must keep\n') {
      throw new PackageError('覆盖安装改写了安装目录中的用户文件');
    }

    // 8) Tampered installer copies must EVERY ONE be rejected with zero residue: Inno Setup's own
    //    integrity check has to fail for each deterministic offset. A tampered copy that installs
    //    successfully (or a test process that could not even start) fails verification.
    console.log('[verify] 篡改拒绝…');
    const tamperOffsets = [
      Math.floor(setupBuf.length * 0.8),
      Math.max(0, setupBuf.length - 4096),
    ];
    const tamperedPath = path.join(verifyRoot, 'tampered-setup.exe');
    const tamperedDir = path.join(verifyRoot, '不应生成的篡改目录');
    const tamperedLog = path.join(verifyRoot, 'tampered-install.log');
    for (const offset of tamperOffsets) {
      // Clean state before every iteration: no stale tampered install dir, log or uninstall key.
      fs.rmSync(tamperedDir, { recursive: true, force: true });
      fs.rmSync(tamperedLog, { force: true });
      const tamperedBuf = Buffer.from(setupBuf);
      tamperedBuf[offset] ^= 0xff;
      fs.writeFileSync(tamperedPath, tamperedBuf);
      const tamp = spawnSync(
        tamperedPath,
        ['/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/SP-', '/CURRENTUSER', '/DIR=' + tamperedDir, '/LOG=' + tamperedLog],
        { encoding: 'utf8', env: installEnv, maxBuffer: 32 * 1024 * 1024 },
      );
      if (tamp.error) {
        throw new PackageError(
          `无法运行篡改副本（offset=${offset}）：${tamp.error.message}\n` +
            '这是测试进程启动失败，不是篡改被正确拦截',
        );
      }
      if (tamp.status === 0) {
        // A tampered copy installed successfully: the integrity gate is broken. Clean up the
        // directory, log and uninstall key it just created, then fail immediately.
        const keyFailures = deleteUninstallKeysReferencing(tamperedDir);
        fs.rmSync(tamperedDir, { recursive: true, force: true });
        fs.rmSync(tamperedLog, { force: true });
        throw new PackageError(
          `篡改完整性门禁失效：在偏移 ${offset} 翻转 1 字节的篡改副本仍然安装成功（exit 0）` +
            (keyFailures.length > 0 ? `；且清理其卸载注册项失败：${keyFailures.join('；')}` : '，已清理其安装目录与卸载注册项'),
        );
      }
      const tamperLeft = fs.existsSync(tamperedDir) ? collectFiles(tamperedDir) : [];
      if (tamperLeft.length > 0) {
        throw new PackageError(`被篡改的安装器留下了半截文件（offset=${offset}）：${tamperLeft.join(', ')}`);
      }
      const keyFailures = deleteUninstallKeysReferencing(tamperedDir);
      if (keyFailures.length > 0) {
        throw new PackageError(`清理篡改副本的卸载注册项失败（offset=${offset}）：${keyFailures.join('；')}`);
      }
      fs.rmSync(tamperedDir, { recursive: true, force: true });
      fs.rmSync(tamperedLog, { force: true });
      console.log(`[verify] 篡改偏移 ${offset} 被拒绝（exit ${tamp.status}，零安装文件残留）`);
    }
    fs.rmSync(tamperedPath, { force: true });
    fs.rmSync(tamperedDir, { recursive: true, force: true });
    fs.rmSync(tamperedLog, { force: true });
    console.log(`[verify] 篡改拒绝通过（${tamperOffsets.length} 个偏移副本均被拒绝且零残留）`);

    // 9) Uninstall safety (Inno unins000.exe): removes installed files, keeps user files, drops the key.
    console.log('[verify] 卸载安全性…');
    const userKeep = path.join(installDir, 'user-keep.txt');
    const userExtra = path.join(resourcesDir, 'user-extra.txt');
    fs.writeFileSync(userKeep, 'user file that uninstall must keep\n', 'utf8');
    fs.writeFileSync(userExtra, 'user bundle extra file that uninstall must keep\n', 'utf8');
    const uninstaller = path.join(installDir, 'unins000.exe');
    if (!fs.existsSync(uninstaller)) throw new PackageError('安装目录缺少 Inno 卸载程序 unins000.exe');
    const uninsLog = path.join(verifyRoot, 'uninstall.log');
    const un = spawnSync(uninstaller, ['/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/LOG=' + uninsLog], {
      encoding: 'utf8',
      env: installEnv,
      maxBuffer: 32 * 1024 * 1024,
    });
    if (un.error) throw new PackageError(`无法运行卸载程序 ${uninstaller}：${un.error.message}`);
    if (un.status !== 0) {
      const logTail = fs.existsSync(uninsLog) ? tailText(fs.readFileSync(uninsLog, 'utf8'), 4000) : '(无卸载日志)';
      throw new PackageError(`静默卸载失败（exit ${un.status}）：\n--- Inno 日志尾部 ---\n${logTail}`);
    }
    if (!waitUntil(() => !fs.existsSync(uninstaller), 30000, 200)) {
      throw new PackageError('unins000.exe 静默卸载后 30 秒内未完成退出');
    }
    if (!waitUntil(() => !regKeyExists(HKCU_UNINSTALL_KEY), 10000, 250)) {
      throw new PackageError(`卸载后卸载注册项 ${HKCU_UNINSTALL_KEY} 未被移除`);
    }
    for (const rel of layout.paths) {
      if (fs.existsSync(path.join(installDir, ...rel.split('/')))) {
        throw new PackageError(`卸载后仍残留已安装文件：${rel}`);
      }
    }
    for (const f of [userKeep, userExtra, userBefore]) {
      if (!fs.existsSync(f)) throw new PackageError(`卸载错误删除了用户额外文件：${f}`);
    }
    fs.rmSync(userKeep, { force: true });
    fs.rmSync(userExtra, { force: true });
    fs.rmSync(userBefore, { force: true });
    fs.rmSync(installDir, { recursive: true, force: true });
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
    // Order matters: delete only keys that point inside verifyRoot first, then restore the backup of
    // a pre-existing real uninstall key.
    const keyFailures = deleteUninstallKeysReferencing(verifyRoot);
    const restoreFailures = [];
    if (regBackupMade) {
      let imported = false;
      let lastDetail = '';
      for (let attempt = 0; attempt < 2 && !imported; attempt++) {
        const imp = regExec(['import', regBackupPath]);
        if (!imp.error && imp.status === 0) {
          imported = true;
        } else {
          lastDetail = imp.error
            ? imp.error.message
            : (imp.stderr || imp.stdout || '').trim() || `exit ${imp.status}`;
        }
        if (!imported && attempt === 0) sleepSync(500);
      }
      if (!imported) restoreFailures.push(`恢复卸载项备份失败（${lastDetail}）`);
    }
    if (keyFailures.length > 0 || restoreFailures.length > 0) {
      // Keep verifyRoot (and the .reg backup inside it) on disk so the original key can still be
      // restored by hand; never delete the only backup.
      const failures = [
        ...(keyFailures.length > 0 ? [`删除测试卸载注册项失败：${keyFailures.join('；')}`] : []),
        ...restoreFailures,
      ];
      const hint = regBackupMade
        ? `\n原卸载项备份保留在 ${regBackupPath}，请手工恢复：reg.exe import "${regBackupPath}"`
        : '';
      const cleanupMsg = `verifyPackage 退出清理失败：\n  - ${failures.join('\n  - ')}${hint}\n（verifyRoot 未删除：${verifyRoot}）`;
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
  '--stub-exe': '--stub-exe 已移除：安装器改为由 Inno Setup 编译（scripts/installer/netmusic.iss + .toolchain/inno/ISCC.exe）',
  '--skip-setup-build': '--skip-setup-build 已移除：旧的 build/setup-stub.exe 自研安装器已被 Inno Setup 取代，安装器每次都会重新编译',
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

    // The old self-built installer stub is obsolete: Inno Setup replaces it entirely.
    const legacyStub = path.join(repoRoot, 'build', 'setup-stub.exe');
    if (fs.existsSync(legacyStub)) {
      fs.rmSync(legacyStub, { force: true });
      console.log('[package] 已清理遗留的自研安装器 stub：build/setup-stub.exe');
    }

    const layout = assembleStaging(plan, repoRoot, stageDir, setupName);
    outputs = buildSetupWithInno({ plan, setupName, stageDir, outDir, repoRoot, layout });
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
      '[package] verified: Inno Setup build + .sha256, silent install to a custom Chinese/space dir, ' +
        'uninstall registry entry, installed tree hashes, bundle Contents\\Resources models + real inference, ' +
        'probe on installed module, installed data-dir rules, overwrite install, tamper rejection, uninstall safety',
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

    // install / release-notes templates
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
        installResearch.includes('plugclass') &&
        installResearch.includes('MUSIC_U') &&
        installResearch.includes('8821') &&
        installResearch.includes('SmartScreen'),
      'install notes document the Inno silent switches, plugclass, cookie handling and SmartScreen',
    );
    ok(
      installResearch.includes(`| 为所有用户安装（管理员，默认） | \`${DEFAULT_INSTALL_DIR_ADMIN}\` |`) &&
        installResearch.includes(`| 仅当前用户安装（无需管理员权限） | \`${DEFAULT_INSTALL_DIR_USER}\` |`) &&
        installResearch.includes('Inno Setup'),
      'install notes table pins both default install directories (<standard VST3 dir>\\Netmusic) and the Inno Setup wizard',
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
      installResearch.includes('unins000.exe') &&
        installResearch.includes('应用和功能') &&
        installResearch.includes('不') &&
        installResearch.includes('%LOCALAPPDATA%\\NetmusicVST'),
      'install notes document the Inno uninstaller, Apps & features entry and the runtime data dir',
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
      notesResearch.includes('Inno Setup') &&
        notesResearch.includes(DEFAULT_INSTALL_DIR_ADMIN) &&
        notesResearch.includes(DEFAULT_INSTALL_DIR_USER) &&
        notesResearch.includes('unins000.exe'),
      'release notes describe the Inno Setup installer, both default install dirs (leaf = Netmusic) and uninstaller',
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
    const infoPublic = renderInfoBefore(publicPlan, publicSetupName);
    ok(
      !infoPublic.includes('仅限非商业研究') &&
        infoPublic.includes('Netmusic.vst3\\Contents\\Resources') &&
        infoPublic.includes(setupNameFor(publicPlan)),
      'public installer info-before text has no restriction banner',
    );

    // Inno Setup script rendering (pure, no ISCC)
    const fakeStage = path.join(tmp, 'stage dir');
    const fakeOut = path.join(tmp, 'out dir');
    const fakeInfo = path.join(tmp, 'info-before.txt');
    const iss = renderInnoScript({
      plan: researchPlan,
      setupName: researchSetupName,
      stageDir: fakeStage,
      outDir: fakeOut,
      infoBeforeFile: fakeInfo,
    });
    ok(
      iss.includes(`AppId=${INNO_APP_ID}`) && iss.includes('AppId=Netmusic.VST3.G1oow'),
      'Inno script pins the fixed AppId (stable uninstall registry key)',
    );
    ok(
      iss.includes('PrivilegesRequired=admin') &&
        iss.includes('PrivilegesRequiredOverridesAllowed=dialog') &&
        iss.includes('UsePreviousPrivileges=no') &&
        iss.includes('UsePreviousAppDir=yes'),
      'Inno script declares admin default privileges with dialog/commandline overrides',
    );
    ok(
      iss.includes('DefaultDirName={code:GetDefaultDirName}') &&
        iss.includes('ArchitecturesAllowed=x64compatible') &&
        iss.includes('ArchitecturesInstallIn64BitMode=x64compatible') &&
        iss.includes('RestartApplications=no') &&
        iss.includes('CloseApplications=yes'),
      'Inno script uses the code-driven default dir, x64compatible and no-restart settings',
    );
    ok(
      iss.includes('MessagesFile: "compiler:Languages\\ChineseSimplified.isl"') && iss.includes('chinesesimplified'),
      'Inno script enables the Simplified Chinese language file only',
    );
    ok(
      iss.includes(`OutputBaseFilename=${researchSetupName.replace(/\.exe$/, '')}`) &&
        iss.includes(`OutputDir="${fakeOut}"`) &&
        iss.includes(`InfoBeforeFile="${fakeInfo}"`) &&
        iss.includes(`VersionInfoVersion=${version}.0`),
      'Inno script writes the output dir/base filename, info-before file and version info',
    );
    ok(
      iss.includes('Compression=lzma2') &&
        iss.includes('SolidCompression=yes') &&
        iss.includes(`AppVersion=${version}`) &&
        iss.includes(`AppPublisher=${VENDOR}`),
      'Inno script sets lzma2 solid compression, AppVersion and the vendored AppPublisher',
    );
    ok(
      researchLayout.entries.every((e) => {
        const src = path.join(fakeStage, ...e.relPath.split('/'));
        const parent = e.relPath.includes('/') ? e.relPath.slice(0, e.relPath.lastIndexOf('/')).replaceAll('/', '\\') : '';
        const dest = parent ? `{app}\\${parent}` : '{app}';
        return iss.includes(`Source: "${src}"`) && iss.includes(`DestDir: "${dest}"`);
      }),
      'Inno script maps every layout entry to a Source/DestDir pair under {app}',
    );
    ok(
      iss.includes(
        `Source: "${path.join(fakeStage, 'Netmusic.vst3', 'Contents', 'Resources', 'fake-restricted.onnx')}"; DestDir: "{app}\\Netmusic.vst3\\Contents\\Resources"`,
      ) && iss.includes('DestDir: "{app}"; Flags: ignoreversion'),
      'Inno script installs models into {app}\\Netmusic.vst3\\Contents\\Resources and INSTALL.md into {app}',
    );
    ok(
      iss.includes("Result := ExpandConstant('{commoncf}\\VST3\\Netmusic')") &&
        iss.includes("Result := ExpandConstant('{usercf}\\VST3\\Netmusic')"),
      'Inno [Code] GetDefaultDirName returns {commoncf}\\VST3\\Netmusic for admin and {usercf}\\VST3\\Netmusic otherwise',
    );
    ok(
      /\[Code\][\s\S]*GetDefaultDirName[\s\S]*IsAdminInstallMode[\s\S]*ExpandConstant\('\{commoncf\}\\VST3\\Netmusic'\)[\s\S]*else[\s\S]*ExpandConstant\('\{usercf\}\\VST3\\Netmusic'\);/.test(
        iss,
      ),
      'Inno [Code] keeps the admin/else branches with the exact VST3\\Netmusic defaults',
    );
    const defaultDirConsts = [...iss.matchAll(/ExpandConstant\('(\{[a-z]+\}[^']*)'\)/g)].map((m) => m[1]);
    ok(
      defaultDirConsts.length === 2 &&
        defaultDirConsts.every((p) => p.split('\\').pop() === 'Netmusic') &&
        defaultDirConsts.includes('{commoncf}\\VST3\\Netmusic') &&
        defaultDirConsts.includes('{usercf}\\VST3\\Netmusic'),
      'every default install directory ends with the Netmusic leaf segment',
    );
    const destDirs = [...iss.matchAll(/DestDir: "([^"]*)"/g)].map((m) => m[1]);
    ok(
      destDirs.length === researchLayout.entries.length &&
        destDirs.every((d) => d === '{app}' || d.startsWith('{app}\\Netmusic.vst3\\')),
      'every DestDir is {app} or under {app}\\Netmusic.vst3, so an explicit /DIR= is used verbatim (no extra Netmusic subdirectory)',
    );
    ok(!/\{\{[A-Za-z0-9_]+\}\}/.test(iss), 'rendered Inno script has no leftover placeholders');

    // escaping: a quote in a path becomes "" and spaces survive
    const issQuoted = renderInnoScript({
      plan: researchPlan,
      setupName: researchSetupName,
      stageDir: 'C:\\a "quoted" dir',
      outDir: 'C:\\out dir',
      infoBeforeFile: 'C:\\info dir\\info-before.txt',
    });
    ok(
      issQuoted.includes('Source: "C:\\a ""quoted"" dir\\Netmusic.vst3\\Contents\\x86_64-win\\Netmusic.vst3"'),
      'Inno script escapes double quotes in interpolated paths as ""',
    );
    ok(
      issQuoted.includes('OutputDir="C:\\out dir"') && issQuoted.includes('InfoBeforeFile="C:\\info dir\\info-before.txt"'),
      'Inno script keeps spaces in quoted directive values',
    );

    expectPkgError(
      () =>
        renderInnoScript({
          plan: { ...researchPlan, version: '0.2.0\n[Run]' },
          setupName: researchSetupName,
          stageDir: fakeStage,
          outDir: fakeOut,
          infoBeforeFile: fakeInfo,
        }),
      'renderInnoScript rejects a version string carrying a newline',
      '版本号',
    );
    expectPkgError(
      () =>
        renderInnoScript({
          plan: researchPlan,
          setupName: researchSetupName,
          stageDir: 'C:\\x\nRun: evil',
          outDir: fakeOut,
          infoBeforeFile: fakeInfo,
        }),
      'renderInnoScript rejects a newline inside an interpolated path',
      '不能包含换行',
    );
    expectPkgError(
      () =>
        renderInnoScript({
          plan: researchPlan,
          setupName: researchSetupName,
          stageDir: 'C:\\{tmp}\\stage',
          outDir: fakeOut,
          infoBeforeFile: fakeInfo,
        }),
      'renderInnoScript rejects braces in interpolated paths (Inno constants)',
      '花括号',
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

    // check-release-tag script
    const goodTag = spawnSync(process.execPath, [path.join(scriptDir, 'check-release-tag.mjs'), `v${version}`], {
      encoding: 'utf8',
    });
    ok(goodTag.status === 0, 'check-release-tag accepts v<VERSION>');
    const badTag = spawnSync(process.execPath, [path.join(scriptDir, 'check-release-tag.mjs'), 'v9.9.9'], {
      encoding: 'utf8',
    });
    ok(badTag.status !== 0 && badTag.stderr.includes('不一致'), 'check-release-tag rejects a mismatched tag with a Chinese error');

    // CLI end-to-end (offline): the license gate refuses before any build or Inno compile, the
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
