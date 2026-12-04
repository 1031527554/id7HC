// 发布布局自检：产物与 catalog **必须并排放**（上游 `release/publish.js` 的 `dir:<路径>` 目标就是这么定义的）。
//
// 为什么需要：上游发布器把 `dir:` 目标描述为"catalog.json、它指名的图标与产物 **side by side**" ✓，
// 而我们的 `catalog.json` 在仓库根、产物在 `dist/` ✗ —— 直接拿 `dist/` 当源会**缺 catalog** ✗，
// 拿仓库根当源会缺产物 ✗。这条检查把"两者必须同目录、且每个 url 都能就地解析"固定下来，
// 免得以后（包括我自己）又把它们分开放 ✗。
//
// 用法：node tools/pack/check-repo-layout.js [--dir <产物目录>]
'use strict';

const fs = require('fs');
const path = require('path');

const root = path.resolve(__dirname, '..', '..');
const catalogPath = path.join(root, 'catalog.json');
const distDir = path.join(root, 'dist');

let checks = 0;
let failures = 0;
function ok(name, condition, detail) {
  checks += 1;
  if (condition) {
    console.log('ok   ' + name);
  } else {
    failures += 1;
    console.log('FAIL ' + name + (detail ? '  —— ' + detail : ''));
  }
}

const catalog = JSON.parse(fs.readFileSync(catalogPath, 'utf8'));

/* 1) schema 必须是上游接受的 1 或 2 */
ok('catalog schema 是上游接受的取值（1 或 2）', [1, 2].includes(catalog.schema), 'schema=' + catalog.schema);

/* 2) 每个条目都要"指名自己的产物"（上游 checkCatalog 的要求） */
const bad = [];
for (const c of catalog.components || []) {
  const a = c.artifact;
  if (!a || !a.name || !a.url || !a.size || !/^[0-9a-f]{64}$/.test(String(a.sha256))) bad.push(c.id);
}
ok('每个条目都有 artifact{name,url,size,sha256}', bad.length === 0, '不合格：' + bad.join(', '));

/* 3) url 必须能**就地解析**（同目录），或者是个 https 绝对 URL 且**文件名与 artifact.name 一致**。
      两种形态都是上游支持的（2026-12-04 从 `src/mgu-store` 源码取证）：
        · **就地裸文件名** ⇒ `dir:` / U 盘 / **HTTPS 源**（那种源把 catalog 的 URL 当基准，相对解析 ✓）
        · **绝对 https URL** ⇒ **GitHub 仓库源 + 在 Store 里选 Releases 通道**（该通道**原样使用** url，
          裸文件名会直接失败 ✗ ⇒ 必须写成 `https://github.com/<owner>/<repo>/releases/download/<tag>/<name>`）
      以前这里只认裸文件名 ✗ ⇒ 一改成 Release 形态就会被自家门禁红掉。 */
const urlProblems = [];
for (const c of catalog.components || []) {
  const a = c.artifact || {};
  const url = String(a.url || '');
  const name = String(a.name || '');
  if (url.indexOf('https://') === 0) {
    let parsed = null;
    try { parsed = new URL(url); } catch (e) { parsed = null; }
    if (parsed === null || parsed.protocol !== 'https:') {
      urlProblems.push((name || '?') + '(不是合法的 https 绝对 URL)');
      continue;
    }
    const base = parsed.pathname.split('/').pop();
    if (base !== name) urlProblems.push((name || '?') + '(URL 里的文件名是 ' + base + '，与 name 不一致)');
    continue;
  }
  if (url.includes('/') || url.includes('..')) {
    urlProblems.push((name || '?') + '(就地形态却含目录或 ..)');
  }
}
ok('artifact.url 要么是就地文件名、要么是「文件名与 name 一致的 https 绝对 URL」',
   urlProblems.length === 0, urlProblems.join(', '));

/* 4) 产物真的在产物目录里，且 size/sha256 与 catalog 一致 */
const crypto = require('crypto');
const distFiles = fs.existsSync(distDir) ? fs.readdirSync(distDir) : [];
const mismatched = [];
for (const c of catalog.components || []) {
  const a = c.artifact || {};
  if (!distFiles.includes(a.name || '')) { mismatched.push((a.name || '?') + '(缺文件)'); continue; }
  const data = fs.readFileSync(path.join(distDir, a.name));
  const sha = crypto.createHash('sha256').update(data).digest('hex');
  if (data.length !== a.size || sha !== a.sha256) mismatched.push(a.name + '(size/sha 不符)');
}
ok('产物都在 dist/ 且 size/sha256 与 catalog 一致', mismatched.length === 0, mismatched.join(', '));

/* 5) 发布时要把 catalog 一起放进产物目录（并排）—— 这里检查"可并排"的前提：文件名不冲突 */
const clash = (catalog.components || []).some((c) => (c.artifact || {}).name === 'catalog.json');
ok('产物名不与 catalog.json 冲突', !clash);

/* 6) 发布就绪：dist/ 里必须有 catalog.json，且与仓库根**逐字节一致**
      （上游 dir: 目标要求"catalog 与产物并排"；靠人工核对容易被漏掉，所以在这里守住） */
const distCatalog = path.join(distDir, 'catalog.json');
ok('dist/ 里有 catalog.json（并排发布就绪）', fs.existsSync(distCatalog),
  '缺 dist/catalog.json：跑 tools/pack/make-dist.ps1 会把它放进去');
if (fs.existsSync(distCatalog)) {
  const rootSum = crypto.createHash('sha256').update(fs.readFileSync(catalogPath)).digest('hex');
  const distSum = crypto.createHash('sha256').update(fs.readFileSync(distCatalog)).digest('hex');
  ok('dist/catalog.json 与仓库根逐字节一致', rootSum === distSum,
    '内容不同：重新跑 tools/pack/make-dist.ps1');
}

/* 7) `mguNeeds` / `requires` 的取值必须是上游校验器认的形状
      上游 `native/mgu-updater/js/catalog.js` 对 mguNeeds 的规则是：非空数组，且每项匹配能力名（小写）；
      能力名的权威用法见 `deploy/test/run.js`：`mgu-render` 用 `mguProvides = 'renderer'` 提供 "renderer" ✓。
      写成 "Renderer" 或空数组都会被车机 updater **拒绝** ✗，所以在发布前守住。 */
const badNeeds = [];
const badRequires = [];
for (const c of catalog.components || []) {
  if (c.mguNeeds !== undefined) {
    const list = c.mguNeeds;
    if (!Array.isArray(list) || list.length === 0 ||
        !list.every((n) => typeof n === 'string' && /^[a-z][a-z0-9-]*$/.test(n))) {
      badNeeds.push(c.id + '=' + JSON.stringify(list));
    }
  }
  if (c.requires !== undefined) {
    const map = c.requires;
    if (typeof map !== 'object' || map === null || Array.isArray(map) ||
        !Object.entries(map).every(([k, v]) => k.length > 0 && /^\d+\.\d+\.\d+$/.test(String(v)))) {
      badRequires.push(c.id + '=' + JSON.stringify(map));
    }
  }
}
ok('mguNeeds 是非空的小写能力名数组（上游 updater 的规则）', badNeeds.length === 0, badNeeds.join(', '));
ok('requires 是 {组件: x.y.z} 形状', badRequires.length === 0, badRequires.join(', '));

/* 8) 仓库树里**绝不能有**身份/信任库资产 ✓ —— 2026-12-04 起身份文件**打进 tool 包**（上游模型：
   构建时打进安装包、车主不必手工 scp），但**绝不入库**；打包器只在暂存的那一瞬间把它放进组件目录，
   `finally` 里立刻删掉 ✓。这条就是"暂存真的被清掉了"的机械证据。 */
const hygienePaths = [
  path.join(root, 'openhc-identity.json'),
  path.join(root, 'native', 'hicar7-recv', 'openhc-identity.json'),
  path.join(root, 'tools', 'pack', 'openhc-identity.json'),
  path.join(root, 'trust.bin'),
  path.join(root, 'native', 'hicar7-recv', 'trust.bin'),
];
const leakedAssets = hygienePaths.filter((p) => fs.existsSync(p));
ok('仓库树里没有身份/信任库资产（只随包、绝不入库）', leakedAssets.length === 0,
  leakedAssets.map((p) => p.replace(root + path.sep, '')).join(', '));

console.log('\n' + checks + ' checks, ' + failures + ' failures');
const usingReleaseUrls = (catalog.components || [])
  .some((c) => String((c.artifact || {}).url || '').indexOf('https://') === 0);
console.log('note artifact.url 形态：' + (usingReleaseUrls
  ? '**绝对 URL**（对应"GitHub 仓库源 + Store 里选 Releases"；tag/资产名要与 URL 一致）'
  : '**就地文件名**（对应 dir:/U 盘/**HTTPS 源**：把 dist/ 里的 catalog.json 与产物放同一目录）'));
console.log('note 两种形态二选一；切换用 node tools/pack/set-release-urls.js（见 docs/publishing.md）');
process.exit(failures === 0 ? 0 : 1);
