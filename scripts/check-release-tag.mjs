#!/usr/bin/env node
// Verifies that a release tag (e.g. v0.1.0) exactly matches the single version source VERSION.
// Used by the GitHub Release workflow before publishing and testable locally:
//   node scripts/check-release-tag.mjs v0.1.0
//   node scripts/check-release-tag.mjs v9.9.9   # exits 1 with a Chinese error
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { loadVersion, releaseTag } from './version.mjs';

const repo = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');

export function checkReleaseTag(tag, repoRoot = repo) {
  const parsed = loadVersion(repoRoot);
  const expected = releaseTag(parsed);
  if (tag !== expected) {
    return {
      ok: false,
      expected,
      message: `tag ${JSON.stringify(tag)} 与 VERSION 不一致：应为 ${expected}（VERSION=${parsed.version}）`,
    };
  }
  return { ok: true, expected, message: `tag ${tag} 与 VERSION（${parsed.version}）一致` };
}

const invokedPath = process.argv[1] ? path.resolve(process.argv[1]) : '';
const thisPath = path.resolve(fileURLToPath(import.meta.url));
const isMain = process.platform === 'win32' ? invokedPath.toLowerCase() === thisPath.toLowerCase() : invokedPath === thisPath;

if (isMain) {
  const args = process.argv.slice(2);
  const tag = args.find((a) => !a.startsWith('--'));
  if (!tag) {
    console.error('用法：node scripts/check-release-tag.mjs <tag>（例如 v0.1.0）');
    process.exit(2);
  }
  const result = checkReleaseTag(tag);
  if (!result.ok) {
    console.error(result.message);
    process.exit(1);
  }
  console.log(result.message);
}
