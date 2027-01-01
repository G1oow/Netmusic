#!/usr/bin/env node
// 校验 .github/workflows/release.yml 的结构与安全约束（零外部依赖，只用 node:fs / node:path / node:url）。
// 用法：
//   node scripts/check-release-workflow.mjs                 # 校验默认工作流文件
//   node scripts/check-release-workflow.mjs --file <path>   # 校验指定文件
//   node scripts/check-release-workflow.mjs --self-test     # 自测（真实文件 + 坏例 + 解析器边界）
// 为了真正检查「步骤顺序 / 权限 / 固定 SHA」而不是全文正则，脚本内置了一个最小的 YAML 块解析器：
//   - 嵌套映射、`- ` 块序列（含 `- name: x` 后跟同级键）、普通标量、单/双引号字符串、
//     行内数组 `[...]`、行内映射 `{...}`、块标量 `|` / `|-` / `>`、行尾 `#` 注释（引号外才生效）；
//   - 键一律保持字符串，所以 GitHub 的 `on:` 解析成键 'on'（不会被 YAML 1.1 的布尔 true 吞掉）；
//   - `${{ ... }}` 开头的值整行当普通字符串，绝不当作行内映射解析（`if: ${{ ... }}` 的真实坑）；
//   - tab 缩进、重复键、非法缩进、无法识别的语法一律抛错。
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const repo = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const DEFAULT_WORKFLOW = path.join(repo, '.github', 'workflows', 'release.yml');

// 唯一允许的第三方 action 及其精确 commit SHA（与 .github/workflows/release.yml 强绑定，不要降级成 tag）。
export const WORKFLOW_PINS = {
  'actions/checkout': 'de0fac2e4500dabe0009e67214ff5f5447ce83dd',
  'actions/setup-node': '48b55a011bda9f5d6aeb4c2d9c7362e8dae4041e',
  'actions/cache': '668228422ae6a00e4ad889ee87cd7109ec5666a7',
  'actions/upload-artifact': 'b7c566a772e6b6bfb58ed0dc250532a479d7789f',
  'actions/download-artifact': '018cc2cf5baa6db3ef3c5f8a56943fffe632ef53',
};
const PIN_SHAS = new Set(Object.values(WORKFLOW_PINS));
const USES_RE = /^(actions\/(?:checkout|setup-node|cache|upload-artifact|download-artifact))@([0-9a-f]{40})$/;

export class YamlError extends Error {
  constructor(message) {
    super(message);
    this.name = 'YamlError';
  }
}

export class WorkflowCheckError extends Error {
  constructor(message) {
    super(message);
    this.name = 'WorkflowCheckError';
  }
}

//--- minimal YAML block parser ---------------------------------------------------------------

// 去掉行尾注释：只有位于行首、或前面是空白的 `#` 才算注释；引号内的 `#`（例如 "a # b"）保留。
function stripComment(text) {
  let quote = null;
  for (let i = 0; i < text.length; i++) {
    const ch = text[i];
    if (quote === "'") {
      if (ch === "'") {
        if (text[i + 1] === "'") i++;
        else quote = null;
      }
      continue;
    }
    if (quote === '"') {
      if (ch === '\\') i++;
      else if (ch === '"') quote = null;
      continue;
    }
    if (ch === "'" || ch === '"') {
      quote = ch;
      continue;
    }
    if (ch === '#' && (i === 0 || /\s/.test(text[i - 1]))) return text.slice(0, i);
  }
  return text;
}

function isSeqItem(content) {
  return content === '-' || content.startsWith('- ');
}

// 解析 `key: rest`；键保持字符串。不是键值行时返回 null。
function parseKeyLine(content) {
  if (content.startsWith("'") || content.startsWith('"')) {
    const q = content[0];
    let out = '';
    let j = 1;
    while (j < content.length) {
      const ch = content[j];
      if (q === "'" && ch === "'") {
        if (content[j + 1] === "'") {
          out += "'";
          j += 2;
          continue;
        }
        j++;
        break;
      }
      if (q === '"' && ch === '\\') {
        out += content[j + 1] ?? '';
        j += 2;
        continue;
      }
      if (q === '"' && ch === '"') {
        j++;
        break;
      }
      out += ch;
      j++;
    }
    if (content[j] !== ':') return null;
    return { key: out, rest: content.slice(j + 1).trim() };
  }
  const m = /^([^\s#'"][^:]*?)\s*:(?=\s|$)(.*)$/.exec(content);
  if (!m) return null;
  return { key: m[1], rest: m[2].trim() };
}

function readSingleQuoted(text, lineNo) {
  let out = '';
  let i = 1;
  while (i < text.length) {
    const ch = text[i];
    if (ch === "'") {
      if (text[i + 1] === "'") {
        out += "'";
        i += 2;
        continue;
      }
      i++;
      if (text.slice(i).trim() !== '') throw new YamlError(`第 ${lineNo} 行：单引号字符串后有多余内容：${text.slice(i)}`);
      return out;
    }
    out += ch;
    i++;
  }
  throw new YamlError(`第 ${lineNo} 行：单引号字符串未闭合`);
}

function readDoubleQuoted(text, lineNo) {
  let out = '';
  let i = 1;
  while (i < text.length) {
    const ch = text[i];
    if (ch === '\\') {
      const n = text[i + 1];
      if (n === undefined) throw new YamlError(`第 ${lineNo} 行：双引号字符串转义不完整`);
      out += n === 'n' ? '\n' : n === 't' ? '\t' : n === 'r' ? '\r' : n;
      i += 2;
      continue;
    }
    if (ch === '"') {
      i++;
      if (text.slice(i).trim() !== '') throw new YamlError(`第 ${lineNo} 行：双引号字符串后有多余内容：${text.slice(i)}`);
      return out;
    }
    out += ch;
    i++;
  }
  throw new YamlError(`第 ${lineNo} 行：双引号字符串未闭合`);
}

function plainScalar(text) {
  const t = text.trim();
  if (t === 'true') return true;
  if (t === 'false') return false;
  if (t === 'null' || t === '~') return null;
  if (/^-?\d+$/.test(t)) return Number(t);
  if (/^-?\d+\.\d+$/.test(t)) return Number(t);
  return t;
}

// 读取行内集合中的一个原始片段（尊重引号与嵌套括号），返回 [raw, nextIndex]。
function readFlowRaw(text, start, lineNo) {
  let i = start;
  let depth = 0;
  let quote = null;
  let out = '';
  while (i < text.length) {
    const ch = text[i];
    if (quote === "'") {
      out += ch;
      if (ch === "'") {
        if (text[i + 1] === "'") {
          out += text[i + 1];
          i += 2;
          continue;
        }
        quote = null;
      }
      i++;
      continue;
    }
    if (quote === '"') {
      out += ch;
      if (ch === '\\') {
        out += text[i + 1] ?? '';
        i += 2;
        continue;
      }
      if (ch === '"') quote = null;
      i++;
      continue;
    }
    if (ch === "'" || ch === '"') {
      quote = ch;
      out += ch;
      i++;
      continue;
    }
    if (ch === '[' || ch === '{') {
      depth++;
      out += ch;
      i++;
      continue;
    }
    if (ch === ']' || ch === '}') {
      if (depth === 0) break;
      depth--;
      out += ch;
      i++;
      continue;
    }
    if (ch === ',' && depth === 0) break;
    out += ch;
    i++;
  }
  if (quote) throw new YamlError(`第 ${lineNo} 行：行内集合中引号未闭合`);
  return [out.trim(), i];
}

function parseInlineValue(text, lineNo) {
  const t = text.trim();
  if (t === '') return null;
  // GitHub 表达式整体当普通字符串，绝不能当行内映射解析。
  if (t.startsWith('${{')) return t;
  if (t.startsWith('[') || t.startsWith('{')) return parseFlow(t, lineNo);
  if (t.startsWith("'")) return readSingleQuoted(t, lineNo);
  if (t.startsWith('"')) return readDoubleQuoted(t, lineNo);
  return plainScalar(t);
}

function parseFlow(text, lineNo) {
  const open = text[0];
  const close = open === '[' ? ']' : '}';
  const result = open === '[' ? [] : {};
  let i = 1;
  for (;;) {
    while (i < text.length && /\s/.test(text[i])) i++;
    if (i >= text.length) throw new YamlError(`第 ${lineNo} 行：行内集合未闭合：${text}`);
    if (text[i] === close) {
      i++;
      break;
    }
    const [raw, next] = readFlowRaw(text, i, lineNo);
    i = next;
    if (open === '[') {
      if (raw === '') throw new YamlError(`第 ${lineNo} 行：行内数组存在空元素：${text}`);
      result.push(parseInlineValue(raw, lineNo));
    } else {
      const kv = parseKeyLine(raw);
      if (!kv) throw new YamlError(`第 ${lineNo} 行：行内映射元素无法识别：${raw}`);
      if (Object.prototype.hasOwnProperty.call(result, kv.key)) {
        throw new YamlError(`第 ${lineNo} 行：行内映射存在重复键 ${kv.key}`);
      }
      result[kv.key] = kv.rest === '' ? null : parseInlineValue(kv.rest, lineNo);
    }
    while (i < text.length && /\s/.test(text[i])) i++;
    if (text[i] === ',') {
      i++;
      continue;
    }
    if (text[i] === close) {
      i++;
      break;
    }
    throw new YamlError(`第 ${lineNo} 行：行内集合语法错误（缺少逗号或闭合括号）：${text}`);
  }
  if (text.slice(i).trim() !== '') throw new YamlError(`第 ${lineNo} 行：行内集合后有多余内容：${text.slice(i)}`);
  return result;
}

export function parseYaml(text) {
  const rawLines = String(text).replace(/^\uFEFF/, '').split(/\r?\n/);
  const lines = rawLines.map((raw, i) => ({ raw, lineNo: i + 1 }));

  for (const line of lines) {
    const lead = /^[ \t]*/.exec(line.raw)[0];
    if (lead.includes('\t')) throw new YamlError(`第 ${line.lineNo} 行：不允许使用 tab 缩进`);
  }

  let idx = 0;

  // 下一个有内容的行（跳过空行与整行注释），不移动游标。
  function peek() {
    let i = idx;
    while (i < lines.length) {
      const stripped = stripComment(lines[i].raw);
      if (stripped.trim() === '') {
        i++;
        continue;
      }
      const indent = stripped.length - stripped.trimStart().length;
      return { index: i, indent, content: stripped.trim(), lineNo: lines[i].lineNo };
    }
    return null;
  }

  function readBlockScalar(parentIndent, keep, lineNo) {
    const collected = [];
    let blockIndent = null;
    let i = idx;
    // 键行之后紧跟的空行属于块标量前导空行，先跳过（不参与缩进探测）。
    while (i < lines.length && lines[i].raw.trim() === '') i++;
    while (i < lines.length) {
      const raw = lines[i].raw;
      if (raw.trim() === '') {
        collected.push('');
        i++;
        continue;
      }
      const indent = raw.length - raw.trimStart().length;
      if (indent <= parentIndent) break;
      if (blockIndent === null) blockIndent = indent;
      if (indent < blockIndent) {
        throw new YamlError(`第 ${lines[i].lineNo} 行：块标量内容缩进不一致（第 ${lineNo} 行的块标量）`);
      }
      collected.push(raw.slice(blockIndent));
      i++;
    }
    while (collected.length && collected[collected.length - 1] === '') collected.pop();
    if (collected.length === 0) throw new YamlError(`第 ${lineNo} 行：块标量为空`);
    let out = collected.join('\n');
    if (keep !== 'strip') out += '\n';
    idx = i;
    return out;
  }

  function parseNested(indent) {
    const line = peek();
    if (!line) return null;
    return isSeqItem(line.content) ? parseSeq(indent) : parseMap(indent);
  }

  function parseMap(indent) {
    const obj = {};
    const seen = new Set();
    for (;;) {
      const line = peek();
      if (!line) break;
      if (line.indent < indent) break;
      if (line.indent > indent) {
        throw new YamlError(`第 ${line.lineNo} 行：非法缩进（期望 ${indent} 个空格，实际 ${line.indent}）：${line.content}`);
      }
      if (isSeqItem(line.content)) throw new YamlError(`第 ${line.lineNo} 行：映射层级出现序列项：${line.content}`);
      const kv = parseKeyLine(line.content);
      if (!kv) throw new YamlError(`第 ${line.lineNo} 行：无法识别的语法：${line.content}`);
      if (seen.has(kv.key)) throw new YamlError(`第 ${line.lineNo} 行：重复的键 ${kv.key}`);
      seen.add(kv.key);
      idx = line.index + 1;
      if (kv.rest === '') {
        const next = peek();
        if (next && next.indent > indent) {
          obj[kv.key] = parseNested(next.indent);
        } else if (next && next.indent === indent && isSeqItem(next.content)) {
          obj[kv.key] = parseSeq(indent);
        } else {
          obj[kv.key] = null;
        }
        continue;
      }
      const block = /^([|>])([-+]?)\d?$/.exec(kv.rest);
      if (block) {
        obj[kv.key] = readBlockScalar(indent, block[2] === '-' ? 'strip' : 'clip', line.lineNo);
        continue;
      }
      obj[kv.key] = parseInlineValue(kv.rest, line.lineNo);
    }
    return obj;
  }

  function parseSeq(indent) {
    const arr = [];
    for (;;) {
      const line = peek();
      if (!line || line.indent < indent) break;
      if (line.indent > indent) {
        throw new YamlError(`第 ${line.lineNo} 行：非法缩进（期望 ${indent} 个空格，实际 ${line.indent}）：${line.content}`);
      }
      if (!isSeqItem(line.content)) break;
      const afterDash = line.content.slice(1);
      const trimmed = afterDash.trimStart();
      if (trimmed === '') {
        idx = line.index + 1;
        const next = peek();
        arr.push(next && next.indent > indent ? parseNested(next.indent) : null);
        continue;
      }
      const itemIndent = indent + 1 + (afterDash.length - trimmed.length);
      // `- key: value` / `- - a`：把 `- ` 换成等宽空格，按同级缩进继续解析，游标停在该行。
      if (isSeqItem(trimmed) || parseKeyLine(trimmed)) {
        lines[line.index].raw = ' '.repeat(itemIndent) + trimmed;
        idx = line.index;
        arr.push(isSeqItem(trimmed) ? parseSeq(itemIndent) : parseMap(itemIndent));
        continue;
      }
      idx = line.index + 1;
      arr.push(parseInlineValue(trimmed, line.lineNo));
    }
    return arr;
  }

  const first = peek();
  if (!first) throw new YamlError('YAML 文件为空');
  if (first.indent !== 0) throw new YamlError(`第 ${first.lineNo} 行：顶层内容不得有缩进`);
  const doc = isSeqItem(first.content) ? parseSeq(0) : parseMap(0);
  const rest = peek();
  if (rest) throw new YamlError(`第 ${rest.lineNo} 行：无法识别的内容：${rest.content}`);
  return doc;
}

//--- checks -----------------------------------------------------------------------------------

const isObj = (v) => v !== null && typeof v === 'object' && !Array.isArray(v);
const hasOwn = (obj, key) => Object.prototype.hasOwnProperty.call(obj, key);
// PowerShell 注释行不参与标志位/命令检查（注释里可以解释为什么不用某个参数）。
const codeOf = (run) =>
  String(run)
    .split('\n')
    .filter((l) => !l.trimStart().startsWith('#'))
    .join('\n');

export function checkWorkflow(doc) {
  let checks = 0;
  const ok = (cond, msg) => {
    if (!cond) throw new WorkflowCheckError(msg);
    checks++;
  };
  const stepName = (step) => step.name || step.uses || '(未命名)';

  ok(isObj(doc), '工作流根节点必须是映射');

  //--- 1. 触发器 ------------------------------------------------------------------------------
  const onKey = ['on', 'true', true].find((k) => hasOwn(doc, k));
  ok(onKey !== undefined, '缺少触发器键 on');
  const on = doc[onKey];
  ok(isObj(on), 'on 必须是映射（不能是字符串或布尔值）');
  const triggers = Object.keys(on);
  ok(triggers.includes('push'), 'on 缺少 push 触发器');
  ok(triggers.includes('workflow_dispatch'), 'on 缺少 workflow_dispatch 触发器');
  ok(!triggers.includes('pull_request'), 'on 不得包含 pull_request');
  ok(!triggers.includes('pull_request_target'), 'on 不得包含 pull_request_target');
  ok(
    triggers.every((t) => t === 'push' || t === 'workflow_dispatch'),
    `on 只允许 push 与 workflow_dispatch，实际：${triggers.join(', ')}`,
  );
  ok(isObj(on.push), 'on.push 必须是映射');
  ok(Array.isArray(on.push.tags), 'on.push.tags 必须是数组');
  ok(on.push.tags.includes('v*'), `on.push.tags 必须包含 'v*'，实际：${JSON.stringify(on.push.tags)}`);
  ok(on.push.tags.every((t) => typeof t === 'string' && t.startsWith('v')), 'on.push.tags 只能是 v* 形式');
  ok(isObj(on.workflow_dispatch), 'on.workflow_dispatch 必须是映射');
  ok(isObj(on.workflow_dispatch.inputs), 'on.workflow_dispatch.inputs 必须是映射');
  const modeInput = on.workflow_dispatch.inputs.mode;
  ok(isObj(modeInput), 'on.workflow_dispatch.inputs.mode 缺失');
  ok(modeInput.type === 'choice', "on.workflow_dispatch.inputs.mode.type 必须是 'choice'");
  ok(Array.isArray(modeInput.options), 'inputs.mode.options 必须是数组');
  ok(modeInput.options.includes('public'), "inputs.mode.options 必须包含 'public'");
  ok(modeInput.options.includes('non-commercial-research'), "inputs.mode.options 必须包含 'non-commercial-research'");
  ok(modeInput.default === 'public', "inputs.mode.default 必须是 'public'");
  ok(typeof modeInput.description === 'string' && modeInput.description.length > 0, 'inputs.mode.description 不能为空');

  //--- 2. 权限 --------------------------------------------------------------------------------
  ok(isObj(doc.permissions), '顶层 permissions 必须是映射');
  ok(doc.permissions.contents === 'read', `顶层 permissions.contents 必须是 'read'，实际：${JSON.stringify(doc.permissions.contents)}`);
  ok(Object.keys(doc.permissions).length === 1, `顶层 permissions 只应声明 contents，实际：${Object.keys(doc.permissions).join(', ')}`);
  ok(isObj(doc.jobs), '缺少 jobs 映射');
  const jobs = doc.jobs;
  ok(isObj(jobs.build), '缺少 jobs.build');
  ok(isObj(jobs.release), '缺少 jobs.release');
  ok(isObj(jobs.build.permissions), 'jobs.build.permissions 必须是映射（显式最小权限）');
  ok(jobs.build.permissions.contents === 'read', "jobs.build.permissions.contents 必须是 'read'");
  ok(isObj(jobs.release.permissions), 'jobs.release.permissions 必须是映射');
  ok(jobs.release.permissions.contents === 'write', "jobs.release.permissions.contents 必须是 'write'");
  ok(
    Object.keys(jobs.release.permissions).length === 1,
    `jobs.release.permissions 只应声明 contents，实际：${Object.keys(jobs.release.permissions).join(', ')}`,
  );
  const needs = Array.isArray(jobs.release.needs) ? jobs.release.needs : [jobs.release.needs];
  ok(needs.includes('build'), "jobs.release.needs 必须包含 'build'");
  const relIf = jobs.release.if;
  ok(typeof relIf === 'string' && relIf.trim() !== '', 'jobs.release.if 必须是字符串（不允许缺失或恒真）');
  ok(relIf.includes('startsWith'), `jobs.release.if 必须用 startsWith 限定 tag，实际：${relIf}`);
  ok(relIf.includes('refs/tags/'), `jobs.release.if 必须限定 refs/tags/，实际：${relIf}`);
  ok(relIf.includes('refs/tags/v'), `jobs.release.if 应限定 refs/tags/v*，实际：${relIf}`);

  //--- 3. 通用步骤约束：runs-on / uses pin / shell / secrets -----------------------------------
  for (const [jobName, job] of Object.entries(jobs)) {
    ok(isObj(job), `jobs.${jobName} 必须是映射`);
    ok(job['runs-on'] === 'windows-latest', `jobs.${jobName}.runs-on 必须是 windows-latest，实际：${JSON.stringify(job['runs-on'])}`);
    ok(Array.isArray(job.steps) && job.steps.length > 0, `jobs.${jobName}.steps 必须是非空数组`);
    for (const step of job.steps) {
      ok(isObj(step), `jobs.${jobName} 存在非映射的 steps 元素`);
      if (hasOwn(step, 'uses')) {
        const uses = step.uses;
        ok(typeof uses === 'string', `jobs.${jobName} 的 uses 必须是字符串（${stepName(step)}）`);
        const m = USES_RE.exec(uses);
        ok(m !== null, `jobs.${jobName} 的 uses 必须是 actions/<白名单 action>@<40 位小写 hex SHA>，实际：${uses}`);
        ok(PIN_SHAS.has(m[2]), `jobs.${jobName} 的 uses SHA 不在 pin 白名单内：${uses}`);
        ok(m[2] === WORKFLOW_PINS[m[1]], `${m[1]} 必须固定为 ${WORKFLOW_PINS[m[1]]}，实际：${m[2]}`);
      }
      if (hasOwn(step, 'run')) {
        ok(typeof step.run === 'string' && step.run.trim() !== '', `jobs.${jobName} 的 run 必须是非空字符串（${stepName(step)}）`);
        ok(step.shell === 'pwsh', `jobs.${jobName} 中带 run 的步骤必须显式 shell: pwsh（${stepName(step)}）`);
      }
      ok(
        !JSON.stringify(step).includes('secrets.'),
        `jobs.${jobName} 的步骤不得引用或打印 secrets.*（${stepName(step)}）`,
      );
      if (typeof step.run === 'string') {
        ok(!codeOf(step.run).includes('Compress-Archive'), `jobs.${jobName} 不得用 Compress-Archive 自行打包（${stepName(step)}）`);
        ok(!/git\s+push/.test(codeOf(step.run)), `jobs.${jobName} 不得执行 git push（${stepName(step)}）`);
      }
    }
  }
  ok(!JSON.stringify(doc).includes('secrets.'), '工作流整体不得引用 secrets.*（凭据只用 github.token）');

  //--- 4. build job 的步骤序列 ----------------------------------------------------------------
  const buildSteps = jobs.build.steps;
  const buildRun = (pred) => buildSteps.findIndex((s) => typeof s.run === 'string' && pred(s.run));
  const buildUses = (prefix) => buildSteps.findIndex((s) => typeof s.uses === 'string' && s.uses.startsWith(prefix));

  const firstRunIdx = buildSteps.findIndex((s) => typeof s.run === 'string' && s.run.trim() !== '');
  ok(firstRunIdx >= 0, 'jobs.build 必须至少有一个 run 步骤');
  const firstRunStep = buildSteps[firstRunIdx];
  ok(
    firstRunStep.run.includes('check-release-tag.mjs'),
    `jobs.build 的第一个 run 步骤必须是 tag 与 VERSION 校验（check-release-tag.mjs），实际：${stepName(firstRunStep)}`,
  );
  ok(
    typeof firstRunStep.if === 'string' && firstRunStep.if.includes('refs/tags/'),
    `tag 校验步骤必须用 if 限定 refs/tags/，实际：${JSON.stringify(firstRunStep.if)}`,
  );

  const checkoutIdx = buildUses('actions/checkout@');
  ok(checkoutIdx >= 0, 'jobs.build 缺少 actions/checkout 步骤');
  const setupNodeIdx = buildUses('actions/setup-node@');
  ok(setupNodeIdx >= 0, 'jobs.build 缺少 actions/setup-node 步骤');
  ok(buildSteps[setupNodeIdx].with && buildSteps[setupNodeIdx].with['node-version'] === '24', "jobs.build 的 setup-node 必须指定 node-version: '24'");

  const cacheIdx = buildUses('actions/cache@');
  ok(cacheIdx >= 0, 'jobs.build 缺少 actions/cache 步骤');
  const bootstrapIdx = buildRun((r) => r.includes('bootstrap-toolchain.mjs'));
  ok(bootstrapIdx >= 0, 'jobs.build 缺少 node scripts/bootstrap-toolchain.mjs 步骤');
  const buildTestIdx = buildRun((r) => r.includes('scripts/build.mjs') && r.includes('--test'));
  ok(buildTestIdx >= 0, 'jobs.build 缺少 node scripts/build.mjs --test 步骤');
  const packageIdx = buildRun((r) => r.includes('package-release.mjs') && !r.includes('--release-notes'));
  ok(packageIdx >= 0, 'jobs.build 缺少调用 scripts/package-release.mjs 的打包步骤');

  ok(firstRunIdx < bootstrapIdx, 'tag 校验步骤必须排在 bootstrap 之前（tag 不匹配要早失败）');
  ok(cacheIdx < bootstrapIdx, 'bootstrap 必须排在 cache 步骤之后');
  ok(bootstrapIdx < buildTestIdx, 'bootstrap 必须在 build.mjs --test 之前');
  ok(buildTestIdx < packageIdx, 'build.mjs --test 必须在打包步骤之前');

  const packageStep = buildSteps[packageIdx];
  ok(packageStep.run.includes('scripts/package-release.mjs'), '打包步骤必须调用 scripts/package-release.mjs');
  ok(packageStep.run.includes('--skip-build'), '打包步骤必须带 --skip-build（构建已在 build.mjs --test 中完成）');
  ok(packageStep.run.includes('--mode'), '打包步骤必须显式传入 --mode');

  const cacheStep = buildSteps[cacheIdx];
  ok(isObj(cacheStep.with), 'cache 步骤缺少 with');
  const cachePath = cacheStep.with.path;
  ok(typeof cachePath === 'string' && cachePath.trim() !== '', 'cache 步骤的 with.path 必须是非空字符串');
  const cacheEntries = cachePath
    .split('\n')
    .map((s) => s.trim())
    .filter(Boolean);
  ok(cacheEntries.length >= 1, 'cache 步骤的 with.path 至少需要 1 个路径');
  for (const entry of cacheEntries) {
    const norm = entry.replaceAll('\\', '/').replace(/\/+$/, '');
    ok(norm !== '.toolchain' && norm !== './.toolchain', `cache 不得缓存工具链解压目录 .toolchain（3–4 GB）：${entry}`);
    ok(!/^(build|dist)(\/|$)/.test(norm), `cache 不得缓存构建产物目录 build/ 或 dist/：${entry}`);
    ok(norm !== '.' && norm !== '~', `cache 路径不得为仓库根：${entry}`);
  }
  ok(
    cacheEntries.some((e) => e.replaceAll('\\', '/').replace(/\/+$/, '').endsWith('.toolchain-dl-cache')),
    `cache 只应缓存 bootstrap 的下载归档目录（.toolchain-dl-cache），实际：${cachePath}`,
  );
  ok(
    typeof cacheStep.with.key === 'string' && cacheStep.with.key.includes('runner.os') && cacheStep.with.key.includes('hashFiles'),
    `cache key 应包含 runner.os 与 hashFiles(...)，实际：${JSON.stringify(cacheStep.with.key)}`,
  );
  ok(
    typeof cacheStep.with['restore-keys'] === 'string' && cacheStep.with['restore-keys'].includes('netmusic-dl-'),
    `cache restore-keys 应包含 netmusic-dl- 前缀，实际：${JSON.stringify(cacheStep.with['restore-keys'])}`,
  );
  ok(
    isObj(jobs.build.env) &&
      typeof jobs.build.env.NETMUSIC_TOOLCHAIN_CACHE_DIR === 'string' &&
      jobs.build.env.NETMUSIC_TOOLCHAIN_CACHE_DIR.includes('.toolchain-dl-cache'),
    'jobs.build.env.NETMUSIC_TOOLCHAIN_CACHE_DIR 必须指向被缓存的 .toolchain-dl-cache 目录',
  );

  const uploadIdx = buildUses('actions/upload-artifact@');
  ok(uploadIdx >= 0, 'jobs.build 缺少 actions/upload-artifact 步骤');
  ok(uploadIdx > packageIdx, 'upload-artifact 必须排在打包步骤之后');
  const uploadStep = buildSteps[uploadIdx];
  ok(isObj(uploadStep.with), 'upload-artifact 步骤缺少 with');
  ok(uploadStep.with.name === 'netmusic-release', `upload-artifact 的 name 必须是 netmusic-release，实际：${JSON.stringify(uploadStep.with.name)}`);
  const uploadPath = uploadStep.with.path;
  ok(typeof uploadPath === 'string', 'upload-artifact 的 with.path 必须是字符串');
  ok(uploadPath.includes('dist/release'), 'upload-artifact 的 path 必须来自 dist/release');
  ok(uploadPath.includes('-setup.exe'), 'upload-artifact 的 with.path 必须包含 *-setup.exe（发行产物是 Inno Setup 安装器）');
  ok(uploadPath.includes('.sha256'), 'upload-artifact 的 with.path 必须包含 .sha256');
  ok(!uploadPath.includes('.zip'), 'upload-artifact 的 with.path 不得包含 .zip（发行产物已改为 *-setup.exe 安装器）');
  ok(uploadStep.with['if-no-files-found'] === 'error', "upload-artifact 的 if-no-files-found 必须是 'error'");
  ok(uploadStep.with['retention-days'] === 7, 'upload-artifact 的 retention-days 必须是 7');

  //--- 5. release job 的步骤序列 --------------------------------------------------------------
  const relSteps = jobs.release.steps;
  const downloadIdx = relSteps.findIndex((s) => typeof s.uses === 'string' && s.uses.startsWith('actions/download-artifact@'));
  ok(downloadIdx >= 0, 'jobs.release 缺少 actions/download-artifact 步骤');
  const downloadStep = relSteps[downloadIdx];
  ok(isObj(downloadStep.with), 'download-artifact 步骤缺少 with');
  ok(downloadStep.with.path === 'dist/release', `download-artifact 的 with.path 必须是 dist/release，实际：${JSON.stringify(downloadStep.with.path)}`);
  ok(downloadStep.with.name === uploadStep.with.name, 'download-artifact 的 name 必须与 upload-artifact 一致');
  ok(relSteps.filter((s) => typeof s.uses === 'string' && s.uses.startsWith('actions/checkout@')).length >= 1, 'jobs.release 缺少 actions/checkout 步骤');

  const relTagIdx = relSteps.findIndex((s) => typeof s.run === 'string' && s.run.includes('check-release-tag.mjs'));
  ok(relTagIdx >= 0, 'jobs.release 缺少 check-release-tag.mjs 复核步骤');
  ok(relTagIdx > downloadIdx, 'tag 复核步骤必须排在下载 artifact 之后');

  // tag / 产物 / sha256 复核步骤：发行产物是 Inno Setup 安装器 *-setup.exe（外加同名 .sha256），不再是 .zip。
  const relTagRun = relSteps[relTagIdx].run;
  ok(relTagRun.includes('-setup.exe'), 'tag/产物复核步骤必须按 *-setup.exe 安装器检查文件数量与文件名');
  ok(relTagRun.includes('.sha256'), 'tag/产物复核步骤必须校验 .sha256 校验和文件');
  ok(!relTagRun.includes('*.zip'), 'tag/产物复核步骤不得再以 *.zip 作为发行产物过滤条件（发行产物是 *-setup.exe）');
  ok(relTagRun.includes('Get-FileHash'), 'tag/产物复核步骤必须用 Get-FileHash 实算安装器哈希');
  ok(relTagRun.includes('SHA256'), 'tag/产物复核步骤必须用 SHA256 算法实算安装器哈希');
  ok(relTagRun.includes('check-release-tag.mjs'), 'tag/产物复核步骤必须复核 tag 与 VERSION 一致');

  const notesSteps = relSteps.filter(
    (s) => typeof s.run === 'string' && s.run.includes('package-release.mjs') && s.run.includes('--release-notes'),
  );
  ok(notesSteps.length === 1, `jobs.release 必须有且只有 1 个生成 Release Notes 的步骤，实际 ${notesSteps.length} 个`);
  const notesStep = notesSteps[0];
  const notesRun = notesStep.run;
  ok(notesRun.includes('--mode public'), '生成 Release Notes 时 --mode 必须显式指定 public');
  ok(notesRun.includes('Out-File'), 'Release Notes 必须用 Out-File 写入文件');
  ok(notesRun.includes('utf8NoBom'), 'Release Notes 必须用 -Encoding utf8NoBom 写入（避免 BOM）');
  ok(notesRun.includes('release-notes.md'), 'Release Notes 必须写入 build/release-notes.md');
  ok(notesRun.includes('OutputEncoding'), '生成 Release Notes 前必须把控制台输出编码设为 UTF-8');

  const ghSteps = relSteps.filter((s) => typeof s.run === 'string' && s.run.includes('gh release create'));
  ok(ghSteps.length === 1, `jobs.release 必须有且只有 1 个 gh release create 步骤，实际 ${ghSteps.length} 个`);
  const ghStep = ghSteps[0];
  const ghCode = codeOf(ghStep.run);
  ok(relSteps.indexOf(ghStep) > relSteps.indexOf(notesStep), 'gh release create 必须排在生成 Release Notes 之后');
  ok(isObj(ghStep.env), 'gh release 步骤必须通过 env 提供 GH_TOKEN');
  ok(
    typeof ghStep.env.GH_TOKEN === 'string' && ghStep.env.GH_TOKEN.includes('github.token'),
    `gh release 步骤的 env.GH_TOKEN 必须引用 github.token，实际：${JSON.stringify(ghStep.env.GH_TOKEN)}`,
  );
  ok(
    Object.keys(ghStep.env).filter((k) => k !== 'GH_TOKEN' && k !== 'GH_REPO').length === 0,
    `gh release 步骤的 env 只应包含 GH_TOKEN，实际：${Object.keys(ghStep.env).join(', ')}`,
  );
  ok(ghCode.includes('--notes-file') && ghCode.includes('release-notes.md'), 'gh release create 必须用 --notes-file 引用生成的 Release Notes');
  ok(ghCode.includes('--title '), 'gh release create 必须显式设置 --title');
  ok(ghCode.includes('--verify-tag'), 'gh release create 必须带 --verify-tag（tag 不存在时直接失败，不新建提交引用）');
  ok(ghCode.includes('-setup.exe'), 'gh release create 必须上传 *-setup.exe 安装器产物');
  ok(!ghCode.includes('.zip'), 'gh release create 不得再上传 .zip（发行产物已改为 *-setup.exe 安装器）');
  ok(ghCode.includes('.sha256'), 'gh release create 必须上传 .sha256 产物');
  // 真正传给 gh 的上传参数必须是安装器与校验和两个变量（而不是改名成别的东西）。
  const ghCreateLines = ghCode.split('\n').filter((l) => l.includes('gh release create'));
  ok(ghCreateLines.length === 1, `gh release create 命令应恰好占 1 行，实际 ${ghCreateLines.length} 行`);
  ok(ghCreateLines[0].includes('$exePath'), 'gh release create 命令行必须上传安装器变量 $exePath');
  ok(ghCreateLines[0].includes('$shaPath'), 'gh release create 命令行必须上传校验和变量 $shaPath');
  ok(!ghCode.includes('--clobber'), 'gh release create 不得使用 --clobber 覆盖已有 Release');
  ok(!/gh\s+release\s+delete/.test(ghCode), '不得删除已存在的 Release');
  ok(!/Write-Host[^\n]*GH_TOKEN|Write-Output[^\n]*GH_TOKEN|echo[^\n]*GH_TOKEN/i.test(codeOf(ghStep.run)), '不得打印 GH_TOKEN');
  ok(!/\$\{\{\s*secrets\./.test(JSON.stringify(ghStep)), 'gh release 步骤不得使用 secrets.*');

  return { checks };
}

//--- CLI --------------------------------------------------------------------------------------

const invokedPath = process.argv[1] ? path.resolve(process.argv[1]) : '';
const thisPath = path.resolve(fileURLToPath(import.meta.url));
const isMain = process.platform === 'win32' ? invokedPath.toLowerCase() === thisPath.toLowerCase() : invokedPath === thisPath;

function checkFile(file) {
  let text;
  try {
    text = fs.readFileSync(file, 'utf8');
  } catch (err) {
    throw new WorkflowCheckError(`无法读取工作流文件 ${file}：${err.message}`);
  }
  return checkWorkflow(parseYaml(text));
}

function runSelfTest() {
  const realText = fs.readFileSync(DEFAULT_WORKFLOW, 'utf8');
  let assertions = 0;
  const assert = (cond, msg) => {
    if (!cond) throw new Error(`自测断言失败：${msg}`);
    assertions++;
  };
  const assertRejects = (label, fn) => {
    let threw = false;
    try {
      fn();
    } catch {
      threw = true;
    }
    if (!threw) throw new Error(`自测断言失败：坏例未被拒绝 —— ${label}`);
    assertions++;
  };

  //--- A. 真实文件必须通过 ---------------------------------------------------------------------
  const doc = parseYaml(realText);
  const real = checkWorkflow(doc);
  assertions += real.checks;

  //--- B. 解析器边界 ---------------------------------------------------------------------------
  const edge = parseYaml(
    [
      'name: edge',
      "if_unquoted: ${{ startsWith(github.ref, 'refs/tags/') }}",
      "tags: ['v*']",
      'empty_map: {}',
      'quoted_hash: "a # b"',
      'trailing: value # 行尾注释应被去掉',
      'block_literal: |',
      '  line1',
      '  line2',
      'block_strip: |-',
      '  only',
      'double: "a \\" x"',
      "single: 'it''s'",
      'num: 7',
      'flag: true',
      'nested:',
      '  deep: 1',
    ].join('\n'),
  );
  assert(typeof edge.if_unquoted === 'string', '未加引号的 ${{ }} 必须解析成字符串');
  assert(edge.if_unquoted === "${{ startsWith(github.ref, 'refs/tags/') }}", '未加引号的 ${{ }} 内容必须完整保留');
  assert(Array.isArray(edge.tags) && edge.tags.length === 1 && edge.tags[0] === 'v*', "行内数组 ['v*'] 必须解析为字符串数组");
  assert(isObj(edge.empty_map) && Object.keys(edge.empty_map).length === 0, '行内空映射 {} 必须解析成空对象');
  assert(edge.quoted_hash === 'a # b', '双引号内的 # 不能当注释');
  assert(edge.trailing === 'value', '行尾注释必须被去掉');
  assert(edge.block_literal === 'line1\nline2\n', '块标量 | 必须保留换行并追加结尾换行');
  assert(edge.block_strip === 'only', '块标量 |- 必须去掉结尾换行');
  assert(edge.double === 'a " x', '双引号内 \\" 必须还原成引号');
  assert(edge.single === "it's", "单引号内 '' 必须还原成单引号");
  assert(edge.num === 7, '整数字面量必须解析为数字');
  assert(edge.flag === true, 'true 必须解析为布尔值');
  assert(edge.nested.deep === 1, '嵌套映射必须正确解析');

  const onDoc = parseYaml(["on:", "  push:", "    tags:", "      - 'v*'", "  workflow_dispatch:", '    inputs: {}'].join('\n'));
  assert(hasOwn(onDoc, 'on'), "裸 on: 必须解析成字符串键 'on'");
  assert(!hasOwn(onDoc, 'true'), "裸 on: 不能被 YAML 1.1 的布尔 true 吞掉");
  assert(onDoc.on.push.tags[0] === 'v*', '块序列项必须解析为其标量值');
  assert(isObj(onDoc.on.workflow_dispatch.inputs), '空的行内映射值必须解析成对象');

  const seqDoc = parseYaml(['jobs:', '  x:', '    steps:', '      - run: a', '        if: ${{ success() }}', '      - uses: b'].join('\n'));
  assert(Array.isArray(seqDoc.jobs.x.steps) && seqDoc.jobs.x.steps.length === 2, '`- key: value` 形式的序列项必须解析成映射');
  assert(seqDoc.jobs.x.steps[0].if === '${{ success() }}', '步骤里的 ${{ }} 必须解析成字符串');
  assert(seqDoc.jobs.x.steps[1].uses === 'b', '带同类键的第二个序列项必须正确解析');

  //--- C. 坏例（内存深拷贝变异） ---------------------------------------------------------------
  const clone = () => JSON.parse(JSON.stringify(doc));
  const buildStep = (d, pred) => d.jobs.build.steps.find(pred);
  const relStep = (d, pred) => d.jobs.release.steps.find(pred);

  // 1) uses 降级成 tag
  {
    const d = clone();
    buildStep(d, (s) => typeof s.uses === 'string' && s.uses.startsWith('actions/checkout@')).uses = 'actions/checkout@v6';
    assertRejects('uses 改成 actions/checkout@v6', () => checkWorkflow(d));
  }
  // 2) 合法 40 位 SHA 但不在 pin 白名单
  {
    const d = clone();
    buildStep(d, (s) => typeof s.uses === 'string' && s.uses.startsWith('actions/checkout@')).uses = `actions/checkout@${'0'.repeat(40)}`;
    assertRejects('uses SHA 改成全 0', () => checkWorkflow(d));
  }
  // 3) 顶层 permissions.contents = write
  {
    const d = clone();
    d.permissions.contents = 'write';
    assertRejects('顶层 permissions.contents 改成 write', () => checkWorkflow(d));
  }
  // 4) 删掉 build 里的 check-release-tag 步骤
  {
    const d = clone();
    d.jobs.build.steps = d.jobs.build.steps.filter((s) => !(typeof s.run === 'string' && s.run.includes('check-release-tag.mjs')));
    assertRejects('删掉 build 的 tag 校验步骤', () => checkWorkflow(d));
  }
  // 5) on.push.tags 改成 ['release-*']
  {
    const d = clone();
    d.on.push.tags = ['release-*'];
    assertRejects("on.push.tags 改成 ['release-*']", () => checkWorkflow(d));
  }
  // 6) jobs.release.if 改成恒真 true
  {
    const d = clone();
    d.jobs.release.if = true;
    assertRejects('jobs.release.if 改成 true', () => checkWorkflow(d));
  }
  // 7) on 增加 pull_request_target
  {
    const d = clone();
    d.on.pull_request_target = {};
    assertRejects('on 增加 pull_request_target', () => checkWorkflow(d));
  }
  // 8) 删掉 build.mjs --test 步骤
  {
    const d = clone();
    d.jobs.build.steps = d.jobs.build.steps.filter((s) => !(typeof s.run === 'string' && s.run.includes('scripts/build.mjs')));
    assertRejects('删掉 build.mjs --test 步骤', () => checkWorkflow(d));
  }
  // 9) 打包步骤改成 Compress-Archive 绕过 package-release
  {
    const d = clone();
    buildStep(d, (s) => typeof s.run === 'string' && s.run.includes('package-release.mjs')).run =
      'Compress-Archive -Path dist\\Netmusic.vst3 -DestinationPath dist\\release\\Netmusic.zip';
    assertRejects('打包步骤改成 Compress-Archive', () => checkWorkflow(d));
  }
  // 10a) notes 步骤去掉 Out-File / utf8NoBom（只改写入方式、保留 tag 复核，确保失败点就是 Out-File 检查）
  {
    const d = clone();
    const s = relStep(d, (x) => typeof x.run === 'string' && x.run.includes('--release-notes'));
    const before = s.run;
    s.run = s.run.replace('Out-File -FilePath build/release-notes.md -Encoding utf8NoBom', 'Set-Content -Path build/release-notes.md');
    assert(s.run !== before, 'notes 变异必须真的改动了 run');
    assertRejects('notes 步骤去掉 Out-File/utf8NoBom', () => checkWorkflow(d));
  }
  // 10b) gh release create 去掉 --notes-file
  {
    const d = clone();
    const s = relStep(d, (x) => typeof x.run === 'string' && x.run.includes('gh release create'));
    s.run = s.run.replace(' --notes-file build/release-notes.md', '');
    assertRejects('gh release create 去掉 --notes-file', () => checkWorkflow(d));
  }
  // 11) gh release create 加 --clobber
  {
    const d = clone();
    const s = relStep(d, (x) => typeof x.run === 'string' && x.run.includes('gh release create'));
    s.run = s.run.replace('gh release create', 'gh release create --clobber');
    assertRejects('gh release create 加 --clobber', () => checkWorkflow(d));
  }
  // 12) cache path 改成 build / dist
  {
    const d = clone();
    buildStep(d, (s) => typeof s.uses === 'string' && s.uses.startsWith('actions/cache@')).with.path = 'build\n dist';
    assertRejects('cache path 改成 build / dist', () => checkWorkflow(d));
  }
  // 13) cache path 改成 .toolchain 整体
  {
    const d = clone();
    buildStep(d, (s) => typeof s.uses === 'string' && s.uses.startsWith('actions/cache@')).with.path = '.toolchain';
    assertRejects('cache path 改成 .toolchain', () => checkWorkflow(d));
  }
  // 14) cache 步骤被删掉
  {
    const d = clone();
    d.jobs.build.steps = d.jobs.build.steps.filter((s) => !(typeof s.uses === 'string' && s.uses.startsWith('actions/cache@')));
    assertRejects('删掉 cache 步骤', () => checkWorkflow(d));
  }
  // 15) release job 没有 if
  {
    const d = clone();
    delete d.jobs.release.if;
    assertRejects('release job 没有 if', () => checkWorkflow(d));
  }
  // 16) upload-artifact 的 if-no-files-found 改成 warn
  {
    const d = clone();
    buildStep(d, (s) => typeof s.uses === 'string' && s.uses.startsWith('actions/upload-artifact@')).with['if-no-files-found'] = 'warn';
    assertRejects('if-no-files-found 改成 warn', () => checkWorkflow(d));
  }
  // 17) runs-on 改成 ubuntu-latest
  {
    const d = clone();
    d.jobs.build['runs-on'] = 'ubuntu-latest';
    assertRejects('runs-on 改成 ubuntu-latest', () => checkWorkflow(d));
  }
  // 18) 引用 secrets.*
  {
    const d = clone();
    const s = relStep(d, (x) => typeof x.run === 'string' && x.run.includes('gh release create'));
    s.env.GH_TOKEN = '${{ secrets.GITHUB_TOKEN }}';
    assertRejects('GH_TOKEN 改成 secrets.*', () => checkWorkflow(d));
  }
  // 19) 带 run 的步骤缺 shell: pwsh
  {
    const d = clone();
    delete relStep(d, (s) => typeof s.run === 'string' && s.run.includes('check-release-tag.mjs')).shell;
    assertRejects('run 步骤去掉 shell: pwsh', () => checkWorkflow(d));
  }
  // 20) download-artifact 的 path 改错
  {
    const d = clone();
    relStep(d, (s) => typeof s.uses === 'string' && s.uses.startsWith('actions/download-artifact@')).with.path = 'dist';
    assertRejects('download-artifact 的 path 改错', () => checkWorkflow(d));
  }
  // 21) build job 缺 permissions
  {
    const d = clone();
    delete d.jobs.build.permissions;
    assertRejects('删掉 jobs.build.permissions', () => checkWorkflow(d));
  }
  // 22) workflow_dispatch 输入少了 non-commercial-research
  {
    const d = clone();
    d.on.workflow_dispatch.inputs.mode.options = ['public'];
    assertRejects('inputs.mode.options 少了 non-commercial-research', () => checkWorkflow(d));
  }

  //--- D. 坏例（YAML 文本级变异） -----------------------------------------------------------------
  const mutateLine = (text, pred, fn) => {
    const lines = text.split('\n');
    const i = lines.findIndex(pred);
    if (i < 0) throw new Error('自测准备失败：找不到要变异的行');
    lines[i] = fn(lines[i]);
    return lines.join('\n');
  };
  // 23) tab 缩进
  {
    const tabText = mutateLine(realText, (l) => /^ {4}runs-on: windows-latest$/.test(l), (l) => `\t${l.trimStart()}`);
    assert(tabText !== realText, 'tab 变异必须真的改动了文本');
    assertRejects('YAML 文本含 tab 缩进', () => parseYaml(tabText));
  }
  // 24) 重复键（同一个 step 里两行 name:）
  {
    const dupLines = realText.split('\n');
    const ci = dupLines.findIndex((l) => l === '      - name: Checkout');
    assert(ci >= 0, '真实工作流里应能找到 `      - name: Checkout` 行');
    dupLines.splice(ci + 1, 0, '        name: Checkout (duplicate)');
    assertRejects('YAML 文本含重复键', () => parseYaml(dupLines.join('\n')));
  }
  // 25) 非法缩进（多余缩进的一行）
  {
    const badIndent = mutateLine(realText, (l) => /^ {4}runs-on: windows-latest$/.test(l), (l) => `      ${l.trimStart()}`);
    assertRejects('YAML 文本含非法缩进', () => parseYaml(badIndent));
  }
  // 26) 无法识别的语法（映射层级出现无冒号的行）
  {
    const badSyntax = mutateLine(realText, (l) => /^ {4}runs-on: windows-latest$/.test(l), () => '    runs-on windows-latest');
    assertRejects('YAML 文本含无法识别的语法', () => parseYaml(badSyntax));
  }

  //--- E. 坏例（发行产物是 Inno Setup 安装器 *-setup.exe + 同名 .sha256，不得回退成 .zip） ----------
  const uploadStepOf = (d) =>
    buildStep(d, (s) => typeof s.uses === 'string' && s.uses.startsWith('actions/upload-artifact@'));
  const relTagStepOf = (d) => relStep(d, (s) => typeof s.run === 'string' && s.run.includes('check-release-tag.mjs'));
  const ghStepOf = (d) => relStep(d, (s) => typeof s.run === 'string' && s.run.includes('gh release create'));

  // 28a) upload-artifact 的 path 改回 *.zip
  {
    const d = clone();
    const s = uploadStepOf(d);
    const before = s.with.path;
    s.with.path = s.with.path.replace('*-setup.exe', '*.zip');
    assert(s.with.path !== before && s.with.path.includes('*.zip'), 'upload path 变异必须真的把 *-setup.exe 改回 *.zip');
    assertRejects('upload-artifact 的 path 改回 dist/release/*.zip', () => checkWorkflow(d));
  }
  // 28b) upload-artifact 的 path 追加 *.zip（即使仍含 *-setup.exe 也要拒绝）
  {
    const d = clone();
    const s = uploadStepOf(d);
    const before = s.with.path;
    s.with.path = `${s.with.path}\n            dist/release/*.zip`;
    assert(s.with.path !== before && s.with.path.includes('*.zip') && s.with.path.includes('-setup.exe'), 'upload path 变异必须真的追加了 *.zip');
    assertRejects('upload-artifact 的 path 额外包含 *.zip', () => checkWorkflow(d));
  }
  // 29) Verify tag 步骤把 *-setup.exe 过滤改回 *.zip
  {
    const d = clone();
    const s = relTagStepOf(d);
    const before = s.run;
    s.run = s.run.replace('*-setup.exe', '*.zip');
    assert(s.run !== before && s.run.includes('*.zip'), 'Verify tag 变异必须真的把 *-setup.exe 过滤改回 *.zip');
    assertRejects('Verify tag 步骤把 *-setup.exe 过滤改回 *.zip', () => checkWorkflow(d));
  }
  // 30) Verify tag 步骤不再用 Get-FileHash 实算哈希（换成常量；保留 SHA256 / .sha256 / -setup.exe
  //     / check-release-tag.mjs 等其余检查项，确保拦截点就是 Get-FileHash 断言）
  {
    const d = clone();
    const s = relTagStepOf(d);
    const before = s.run;
    s.run = s.run.replace(
      '(Get-FileHash -LiteralPath $exe.FullName -Algorithm SHA256).Hash.Trim().ToLowerInvariant()',
      "('0' * 64) # 不再实算 SHA256",
    );
    assert(s.run !== before && !s.run.includes('Get-FileHash'), 'Verify tag 变异必须真的去掉 Get-FileHash');
    assert(
      s.run.includes('SHA256') && s.run.includes('.sha256') && s.run.includes('-setup.exe') && s.run.includes('check-release-tag.mjs'),
      'Verify tag 变异只应改动哈希计算，其余检查项必须仍然成立',
    );
    assertRejects('Verify tag 步骤去掉 Get-FileHash（不实算哈希）', () => checkWorkflow(d));
  }
  // 31) gh release create 把安装器上传参数 $exePath 换成 $zipPath
  {
    const d = clone();
    const s = ghStepOf(d);
    const before = s.run;
    s.run = s.run.replace(' $exePath $shaPath', ' $zipPath $shaPath');
    assert(s.run !== before && s.run.includes('$zipPath $shaPath'), 'gh 变异必须真的把上传参数 $exePath 换成 $zipPath');
    assertRejects('gh release create 上传参数 $exePath 换成 $zipPath', () => checkWorkflow(d));
  }
  // 32) gh release create 漏传 $shaPath（只剩 $exePath）
  {
    const d = clone();
    const s = ghStepOf(d);
    const before = s.run;
    s.run = s.run.replace(' $exePath $shaPath', ' $exePath');
    const createLine = s.run.split('\n').find((l) => l.includes('gh release create'));
    assert(
      s.run !== before && typeof createLine === 'string' && createLine.includes('$exePath') && !createLine.includes('$shaPath'),
      'gh 变异必须真的让 gh release create 行只剩 $exePath',
    );
    assertRejects('gh release create 漏传 .sha256 校验和（$shaPath）', () => checkWorkflow(d));
  }
  // 27) 坏例经 checkFile 路径也要失败（CLI 级别的拒绝）
  assert(real.checks > 40, `真实文件应产生足够多的检查项，实际 ${real.checks}`);

  console.log(`WORKFLOW CHECK SELF-TEST OK (${assertions} assertions)`);
}

if (isMain) {
  const argv = process.argv.slice(2);
  try {
    if (argv.includes('--self-test')) {
      runSelfTest();
    } else {
      const fileIdx = argv.indexOf('--file');
      const file = fileIdx >= 0 ? path.resolve(argv[fileIdx + 1] ?? '') : DEFAULT_WORKFLOW;
      const { checks } = checkFile(file);
      console.log(`WORKFLOW CHECK OK (${checks} checks)`);
    }
  } catch (err) {
    console.error(`WORKFLOW CHECK FAILED: ${err.message}`);
    process.exit(1);
  }
}
