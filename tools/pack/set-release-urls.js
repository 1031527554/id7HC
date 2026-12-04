// set-release-urls.js — 在两种**受上游支持**的 Store 源形态之间切换 catalog.json 的 artifact.url。
//
// 为什么需要（2026-12-04 从 `src/mgu-store` 源码取证）：
//   · **就地文件名**（如 `hicar7-recv@0.1.0.tgz`）⇒ 用于 `dir:` / U 盘 / **HTTPS 源**
//     （HTTPS 源把 catalog.json 的 URL 当基准，`artifact.url` 相对解析 ✓）；
//   · **绝对 URL**（`https://github.com/<owner>/<repo>/releases/download/<tag>/<name>`）⇒ 用于
//     **GitHub 仓库源 + 在 Store 里选 Releases 通道**（该通道**原样使用** url；裸文件名会直接失败 ✗）。
//   两种形态二选一；切换靠这条命令，别手工改（手改容易把 name/size/sha256 一起改坏 ✗）。
//
// 用法：
//   node tools/pack/set-release-urls.js --owner <gh-owner> --repo <repo> [--tag catalog] [--apply]
//   node tools/pack/set-release-urls.js --bare [--apply]        # 切回就地文件名
//   node tools/pack/set-release-urls.js --check                # 只报告当前是哪种形态（不写）
// 不加 --apply 时只**打印**将要做的改动（默认空跑 ✓）。
// 改完请跑：node tools/pack/validate-catalog.js && node tools/pack/check-repo-layout.js
'use strict';

const fs = require('fs');
const path = require('path');

const ROOT = path.resolve(__dirname, '..', '..');
const CATALOG = path.join(ROOT, 'catalog.json');

function argValue(name, fallback) {
  const at = process.argv.indexOf(name);
  return at >= 0 && process.argv[at + 1] ? process.argv[at + 1] : fallback;
}
const APPLY = process.argv.includes('--apply');
// 不带任何参数 = 只报告当前形态（这样它能直接挂进门禁的 js_check，不需要传参 ✓）
const CHECK_ONLY = process.argv.includes('--check') || process.argv.length <= 2;
const BARE = process.argv.includes('--bare');
const OWNER = argValue('--owner', '');
const REPO = argValue('--repo', '');
const TAG = argValue('--tag', 'catalog');

function fail(message) {
  console.log('set-release-urls: ' + message);
  process.exit(2);
}

if (!fs.existsSync(CATALOG)) fail('找不到 catalog.json：' + CATALOG);
const catalog = JSON.parse(fs.readFileSync(CATALOG, 'utf8'));
const components = catalog.components || [];
if (components.length === 0) fail('catalog.json 里没有 components');

if (CHECK_ONLY) {
  let checks = 0;
  let failures = 0;
  const ok = (name, condition, detail) => {
    checks += 1;
    if (condition) { console.log('ok   ' + name); } else { failures += 1; console.log('FAIL ' + name + (detail ? '  —— ' + detail : '')); }
  };
  const forms = components.map((c) => ((c.artifact || {}).url || '').indexOf('https://') === 0 ? 'release-url' : 'bare-name');
  const allRelease = forms.every((f) => f === 'release-url');
  const allBare = forms.every((f) => f === 'bare-name');
  ok('每个条目的 artifact.url 都是受支持的形态（就地文件名 / https 绝对 URL）',
    allRelease || allBare, '形态：' + forms.join(', '));
  const releaseFormOk = !allRelease || components.every((c) => {
    const url = String((c.artifact || {}).url || '');
    return url.indexOf('https://github.com/') === 0 && url.split('/').pop() === (c.artifact || {}).name;
  });
  ok('若是 Release 形态：URL 指向 github.com、且文件名与 name 一致', releaseFormOk);
  console.log('set-release-urls: 当前形态 = ' +
    (allRelease ? '绝对 URL（GitHub 源 + Store 里选 Releases；tag 需与 URL 一致）'
      : allBare ? '就地文件名（dir/U 盘/HTTPS 源）'
        : '**混合/异常**（需修）'));
  console.log('set-release-urls: ' + checks + ' checks, ' + failures + ' failures');
  process.exit(failures === 0 ? 0 : 1);
}

if (!BARE && (!OWNER || !REPO)) {
  fail('要改成绝对 URL 需要 --owner 与 --repo（车主的 GitHub 账号与仓库名）；只想切回就地文件名请用 --bare');
}
if (BARE && (OWNER || REPO)) fail('--bare 与 --owner/--repo 不能同时用');

const planned = [];
for (const c of components) {
  const artifact = c.artifact;
  if (!artifact || !artifact.name) fail('条目 ' + (c.id || '?') + ' 缺 artifact.name');
  const next = BARE ? artifact.name
    : 'https://github.com/' + OWNER + '/' + REPO + '/releases/download/' + TAG + '/' + artifact.name;
  planned.push({ id: c.id, from: artifact.url, to: next });
}

console.log('set-release-urls: 形态 = ' + (BARE ? '就地文件名' : '绝对 URL（tag=' + TAG + '）'));
for (const p of planned) console.log('  ' + p.id + ': ' + p.from + '  ->  ' + p.to);
if (!APPLY) {
  console.log('（空跑：没有写文件。要真的改，加 --apply ✓）');
  process.exit(0);
}

for (const c of components) {
  const hit = planned.find((p) => p.id === c.id);
  if (hit) c.artifact.url = hit.to;
}
// 与现有文件同格式：2 空格缩进 + 结尾换行（写回后 check-repo-layout 会逐字节比 dist 副本）
fs.writeFileSync(CATALOG, JSON.stringify(catalog, null, 2) + '\n');
console.log('set-release-urls: 已写入 ' + CATALOG);
console.log('set-release-urls: 接着跑 node tools/pack/validate-catalog.js 与 node tools/pack/check-repo-layout.js（后者会要求 dist/catalog.json 同步：重跑 tools/pack/make-dist.ps1 或手工复制）');
process.exit(0);
