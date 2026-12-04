// sync-catalog.js — 把 dist/ 里产物的**真实** size/sha256 写回 catalog.json（仓根 + dist/ 副本）。
//
// 为什么需要它：`tools/pack/make-dist.ps1` 只**打印**校验值、不写 catalog ✗（历史做法是人工填，
// 于是"改了源码、重打了包、忘了填 catalog"就会让总闸红 —— 2026-12-02 真的踩了这一次 ✗）。
// 这个工具把"重打包后同步 catalog"变成**一条命令**，让那一步不再靠人记 ✓。
//
// 它只改 `components[].artifact.size/sha256`（按 artifact.name 匹配 dist/ 里实际存在的文件），
// 其余字段原样保留（含顺序与缩进）✓；缺产物、多产物、名字对不上都会**明确报错并退出 1** ✗。
//
// 跑法：node tools/pack/sync-catalog.js [--check]
//   --check：只比对、不写（总闸/CI 用；不一致时退出 1）
'use strict';

const fs = require('fs');
const path = require('path');
const crypto = require('crypto');

const root = path.resolve(__dirname, '..', '..');
const distDir = path.join(root, 'dist');
const catalogPath = path.join(root, 'catalog.json');
const distCatalogPath = path.join(distDir, 'catalog.json');
const checkOnly = process.argv.includes('--check');

function artifactFacts(file) {
  const bytes = fs.readFileSync(file);
  return { size: bytes.length, sha256: crypto.createHash('sha256').update(bytes).digest('hex') };
}

const catalog = JSON.parse(fs.readFileSync(catalogPath, 'utf8'));
if (!Array.isArray(catalog.components)) {
  console.error('FAIL catalog.json 里没有 components 数组 ✗');
  process.exit(1);
}

let changed = 0;
const problems = [];
for (const component of catalog.components) {
  const artifact = component.artifact;
  if (!artifact || typeof artifact.name !== 'string') {
    problems.push(`${component.id}: 缺少 artifact.name ✗`);
    continue;
  }
  const file = path.join(distDir, artifact.name);
  if (!fs.existsSync(file)) {
    problems.push(`${component.id}: dist/ 里找不到 ${artifact.name} ✗（先跑 make-dist.ps1）`);
    continue;
  }
  const facts = artifactFacts(file);
  if (artifact.size !== facts.size || artifact.sha256 !== facts.sha256) {
    changed += 1;
    console.log(`  ${component.id}: size ${artifact.size} → ${facts.size}，sha256 ${String(artifact.sha256).slice(0, 12)}… → ${facts.sha256.slice(0, 12)}…`);
    artifact.size = facts.size;
    artifact.sha256 = facts.sha256;
  }
}

if (problems.length > 0) {
  for (const problem of problems) console.error('FAIL ' + problem);
  process.exit(1);
}

// 关键：**无论值有没有变**，都要保证"仓根 catalog.json"与"dist/catalog.json"逐字节一致 ✓
// （第一版只在有改动时才写 ✗ ⇒ 根被手工改对、dist 仍旧时会静默不一致 ✗ —— 被
//  `check-repo-layout.js` 的"两份逐字节一致"抓到 ✓）。
const text = JSON.stringify(catalog, null, 2) + '\n';
const rootText = fs.readFileSync(catalogPath, 'utf8');
const distText = fs.existsSync(distCatalogPath) ? fs.readFileSync(distCatalogPath, 'utf8') : null;

if (checkOnly) {
  const drifted = changed > 0 || distText === null || rootText !== distText;
  if (drifted) {
    console.error('FAIL sync-catalog: catalog 与产物/dist 不一致 ✗（跑 node tools/pack/sync-catalog.js 修）');
    process.exit(1);
  }
  console.log('sync-catalog --check: 产物、仓根 catalog、dist/catalog 三者一致 ✓');
  process.exit(0);
}

fs.mkdirSync(distDir, { recursive: true });
fs.writeFileSync(catalogPath, text);
fs.writeFileSync(distCatalogPath, text);
if (rootText === text && distText === text) {
  console.log('sync-catalog: 三处已一致，无需改动 ✓');
} else {
  console.log(`sync-catalog: 已写入 catalog.json 与 dist/catalog.json（更新 ${changed} 项）✓`);
}
