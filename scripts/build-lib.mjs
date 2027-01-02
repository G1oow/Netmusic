// Pure-ish helpers shared by scripts/build.mjs (incremental build, asset copying, toolchain
// version selection). Kept in a separate module so `node scripts/build.mjs --self-test` can
// exercise them without a full build.
import crypto from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';

export function sha256File(file) {
  const hash = crypto.createHash('sha256');
  hash.update(fs.readFileSync(file));
  return hash.digest('hex');
}

// Same size first, then content hash — avoids hashing large DLLs that obviously differ.
export function sameFileContent(a, b) {
  const sa = fs.statSync(a);
  const sb = fs.statSync(b);
  if (!sa.isFile() || !sb.isFile() || sa.size !== sb.size) return false;
  return sha256File(a) === sha256File(b);
}

function versionParts(name) {
  return String(name)
    .split(/[^0-9]+/)
    .filter((s) => s.length > 0)
    .map(Number);
}

// Numeric, descending: 14.44.17.14 > 14.10.0.1 > 14.10.0 > 14.9.1 (lexicographic order would pick 14.9.1).
export function compareVersionNamesDesc(a, b) {
  const pa = versionParts(a);
  const pb = versionParts(b);
  const n = Math.max(pa.length, pb.length);
  for (let i = 0; i < n; i++) {
    const x = i < pa.length ? pa[i] : -1;
    const y = i < pb.length ? pb[i] : -1;
    if (x !== y) return y - x;
  }
  return a === b ? 0 : a < b ? 1 : -1;
}

// Highest valid (numeric) version directory under root; null when none qualifies.
export function pickVersionDir(root, isValid) {
  let entries;
  try {
    entries = fs.readdirSync(root, { withFileTypes: true });
  } catch {
    return null;
  }
  const candidates = entries
    .filter((e) => e.isDirectory() && versionParts(e.name).length > 0 && isValid(path.join(root, e.name), e.name))
    .map((e) => e.name)
    .sort(compareVersionNamesDesc);
  return candidates.length ? candidates[0] : null;
}

// clang-cl /showIncludes emits "Note: including file: <absolute path>" for every included header.
export function parseShowIncludes(output) {
  const headers = [];
  for (const line of String(output || '').split(/\r?\n/)) {
    const m = /^\s*Note: including file:\s*(.+?)\s*$/i.exec(line);
    if (m) headers.push(path.normalize(m[1]));
  }
  return headers;
}

export function stripShowIncludes(output) {
  return String(output || '')
    .split(/\r?\n/)
    .filter((line) => !/^\s*Note: including file:/i.test(line))
    .join('\n')
    .trim();
}

// Returns null when the existing object file is still valid, otherwise a short reason string.
// `dependencies` lists the source (kind 'source') followed by every recorded header (kind 'header').
export function staleReason({ hasObject, meta, expectedArgsHash, objectMtimeMs, dependencies }) {
  if (!hasObject) return 'missing';
  if (!meta || typeof meta !== 'object' || typeof meta.argsHash !== 'string') return 'no-dependency-file';
  if (meta.argsHash !== expectedArgsHash) return 'compile-args-changed';
  for (const dep of dependencies) {
    if (typeof dep.mtimeMs !== 'number' || !Number.isFinite(dep.mtimeMs)) {
      return `missing-dependency:${dep.path}`;
    }
    // >= so a timestamp tie (file rewritten within the same clock tick) still rebuilds.
    if (dep.mtimeMs >= objectMtimeMs) return dep.kind === 'source' ? 'source-changed' : 'header-changed';
  }
  return null;
}

// Stage next to the destination and rename, so a failed/aborted write never leaves a truncated
// destination behind. Throws on failure (callers classify lock errors).
export function copyFileAtomic(src, dest) {
  fs.mkdirSync(path.dirname(dest), { recursive: true });
  const tmp = `${dest}.tmp-${process.pid}-${crypto.randomBytes(3).toString('hex')}`;
  try {
    fs.copyFileSync(src, tmp);
    fs.renameSync(tmp, dest);
  } catch (err) {
    rmQuiet(tmp);
    throw err;
  }
}

// Sharing violations on Windows (宿主占用) surface as EPERM/EBUSY/EACCES, or as linker LNK1104.
export function isFileLockedError(err) {
  if (!err) return false;
  const code = String(err.code || '');
  if (code === 'EPERM' || code === 'EBUSY' || code === 'EACCES') return true;
  const text = `${err.message || ''}\n${err.output || ''}`;
  return /being used by another process|used by another process|正在被另一个程序使用|另一个程序正在使用|LNK1104|LNK1168/i.test(
    text,
  );
}

export function rmQuiet(file) {
  try {
    fs.rmSync(file, { force: true });
  } catch {
    /* best effort cleanup */
  }
}
