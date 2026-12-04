// stage-release.js — 把"发布 Store 源"要上传的东西**一次备齐并自检**，并打印可以照抄的上传命令。
//
// 为什么需要：车机 Store 加源要的是 **tag 名为 `catalog` 的 Release**，里面放 `catalog.json` + 两个 `.tgz`
// （资产名必须与 catalog 里的 `artifact.name` 一致）。手工挑文件很容易漏/挑错版本 ✗ —— 这个脚本
// 逐个核对 **catalog ↔ dist 的实际字节数与 sha256**，再把它们放进一个暂存目录，并打印 gh/curl 命令。
//
// 用法：
//   node tools/pack/stage-release.js            # 只自检（不写文件）—— 这是门禁用的模式
//   node tools/pack/stage-release.js --stage    # 自检 + 复制到 release/（默认），并打印上传命令
//   node tools/pack/stage-release.js --stage --out <目录>
//   node tools/pack/stage-release.js --stage --owner X --repo Y   # 只影响打印出来的示例字符串
'use strict';

const crypto = require('crypto');
const fs = require('fs');
const path = require('path');

const ROOT = path.resolve(__dirname, '..', '..');
const CATALOG = path.join(ROOT, 'catalog.json');
const DIST = path.join(ROOT, 'dist');

const args = process.argv.slice(2);
const STAGE = args.includes('--stage');
const argOf = (name, fallback) => {
  const at = args.indexOf(name);
  return at >= 0 && args[at + 1] ? args[at + 1] : fallback;
};
const OUT = path.resolve(ROOT, argOf('--out', 'release'));
const OWNER = argOf('--owner', '<owner>');
const REPO = argOf('--repo', '<repo>');
const TAG = argOf('--tag', 'catalog');

let checks = 0;
let failures = 0;
function check(name, condition, detail) {
  checks += 1;
  if (condition) {
    console.log('ok   ' + name);
  } else {
    failures += 1;
    console.log('FAIL ' + name + (detail ? '  —— ' + detail : ''));
  }
}

if (!fs.existsSync(CATALOG)) {
  console.log('FAIL 找不到 catalog.json：' + CATALOG);
  process.exit(1);
}
const catalog = JSON.parse(fs.readFileSync(CATALOG, 'utf8'));
const components = catalog.components || [];

check('catalog 有 components', components.length > 0, 'components=' + components.length);
check('catalog schema 是 1 或 2', [1, 2].includes(catalog.schema), 'schema=' + catalog.schema);

// ── 逐个组件核对：产物在 dist/，且 size/sha256 与 catalog 一字不差（Store 装的时候就是这么比的）
const assets = [];
for (const c of components) {
  const a = c.artifact || {};
  const file = path.join(DIST, String(a.name || ''));
  const present = a.name && fs.existsSync(file);
  check('产物在 dist/：' + (a.name || '?'), !!present);
  if (!present) continue;
  const bytes = fs.readFileSync(file);
  const sha = crypto.createHash('sha256').update(bytes).digest('hex');
  check('size 与 catalog 一致：' + a.name, bytes.length === a.size,
    '磁盘 ' + bytes.length + ' vs catalog ' + a.size);
  check('sha256 与 catalog 一致：' + a.name, sha === a.sha256,
    '磁盘 ' + sha.slice(0, 12) + '… vs catalog ' + String(a.sha256).slice(0, 12) + '…');
  assets.push({ name: a.name, size: bytes.length, sha256: sha });
}

// ── 形态提示：Store 源怎么填取决于 catalog 里的 url 形态（见 docs/publishing.md）
const releaseForm = components.length > 0 &&
  components.every((c) => String((c.artifact || {}).url || '').indexOf('https://') === 0);
if (!releaseForm) {
  // 就地形态：url 必须**就是产物文件名**（相对 catalog 的 URL 解析）
  const bad = components.filter((c) =>
    String((c.artifact || {}).url || '') !== String((c.artifact || {}).name || ''));
  check('就地文件名形态：每个条目的 url 就是产物文件名', bad.length === 0,
    '不一致：' + bad.map((c) => c.id).join(', '));
} else {
  check('Release 形态：每个 url 指向 github.com 且文件名与 name 一致',
    components.every((c) => {
      const url = String((c.artifact || {}).url || '');
      return url.indexOf('https://github.com/') === 0 && url.split('/').pop() === (c.artifact || {}).name;
    }));
}

console.log('');
console.log('要上传的资产（' + assets.length + ' 个 + catalog.json）：');
for (const a of assets) console.log('  ' + a.name + '  ' + a.size + ' B  ' + a.sha256.slice(0, 12) + '…');

if (STAGE && failures === 0) {
  fs.mkdirSync(OUT, { recursive: true });
  fs.copyFileSync(CATALOG, path.join(OUT, 'catalog.json'));
  for (const a of assets) fs.copyFileSync(path.join(DIST, a.name), path.join(OUT, a.name));
  console.log('');
  console.log('已暂存到：' + OUT);
  console.log('  ' + fs.readdirSync(OUT).sort().join('\n  '));
  console.log('');
  console.log('接着做（把 <owner>/<repo> 换成真值）：');
  console.log('  # ① 若 catalog 还是"就地文件名"形态，先切成 Release 绝对地址（并同步 dist 副本）');
  if (!releaseForm) {
    console.log(`  node tools/pack/set-release-urls.js --owner ${OWNER} --repo ${REPO} --apply`);
    console.log('  node tools/pack/sync-catalog.js && node tools/pack/check-repo-layout.js');
  } else {
    console.log('  （已经是 Release 形态 ✓ 不用切）');
  }
  console.log('  # ② 建 Release（tag 必须是 ' + TAG + '），资产名要与 catalog 的 name 一致');
  console.log(`  gh release create ${TAG} --title "Store source (${TAG})" --notes "hicar7 BETA store source" \\`);
  console.log(`    ${path.basename(OUT)}/catalog.json ` + assets.map((a) => path.basename(OUT) + '/' + a.name).join(' '));
  console.log('  # ① 的改动记得提交：git add catalog.json dist/catalog.json && git commit -m "release: store source urls" && git push');
  console.log('  # 车机 Store → Add source 填 ' + OWNER + '/' + REPO + ' → 选 Releases（不要选分支）');
}

console.log('');
console.log('stage-release: ' + checks + ' checks, ' + failures + ' failures');
process.exit(failures === 0 ? 0 : 1);
