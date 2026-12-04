// verify-store-source.js — **发布后**验证"GitHub 托管的 Store 源"真的可用（只用公开 URL，不带任何凭据）。
//
// 为什么需要：`validate-catalog.js` 只核对**本地** dist；而车机 Store 走的是 **HTTPS**：
//   `catalog.json` 从 Release 资产下载 → 按 `artifact.url`（绝对地址）下载产物 → 核对 size+sha256。
// 任何一环（资产没上传、URL 写错、tag 不对、仓库私有、大小不符）都只会在**车上**才暴露 ✗。
// 所以发布后必须用**公开 URL 拉回来比一遍**——这就是本脚本，判据是退出码。
//
// 用法：node tools/pack/verify-store-source.js            # 用 dist/catalog.json 里的期望值
//       node tools/pack/verify-store-source.js --catalog <path>
'use strict';

const crypto = require('crypto');
const fs = require('fs');
const path = require('path');

const ROOT = path.resolve(__dirname, '..', '..');
const argOf = (name, fallback) => {
  const at = process.argv.indexOf(name);
  return at >= 0 && process.argv[at + 1] ? process.argv[at + 1] : fallback;
};
const distCatalog = path.join(ROOT, 'dist', 'catalog.json');
const rootCatalog = path.join(ROOT, 'catalog.json');
const catalogPath = path.resolve(argOf('--catalog', fs.existsSync(distCatalog) ? distCatalog : rootCatalog));

let checks = 0;
let failures = 0;
function check(name, ok, detail) {
  checks += 1;
  if (ok) {
    console.log('ok   ' + name);
  } else {
    failures += 1;
    console.log('FAIL ' + name + (detail ? '  —— ' + detail : ''));
  }
}

function sha256(buffer) {
  return crypto.createHash('sha256').update(buffer).digest('hex');
}

async function fetchOk(url) {
  try {
    const res = await fetch(url, { redirect: 'follow' });
    return { ok: res.ok, status: res.status, res };
  } catch (err) {
    return { ok: false, status: 0, error: String((err && err.message) || err) };
  }
}

(async () => {
  if (!fs.existsSync(catalogPath)) {
    console.log('FAIL 找不到 catalog：' + catalogPath);
    process.exit(1);
  }
  const catalog = JSON.parse(fs.readFileSync(catalogPath, 'utf8'));
  const components = catalog.components || [];
  check('catalog 有组件', components.length > 0, 'components=' + components.length);

  const urls = components.map((c) => String((c.artifact || {}).url || ''));
  const releaseForm = urls.length > 0 && urls.every((u) => u.indexOf('https://') === 0);
  check('catalog 是 Release 绝对地址形态（GitHub 源 + Store 里选 Releases 的前提）', releaseForm,
    releaseForm ? '' : 'url 形态：' + urls.join(', '));

  if (releaseForm) {
    // 从产物 URL 反推同目录下的 catalog.json（我们发布时三个资产在同一 Release 里）
    const catalogUrl = urls[0].replace(/[^/]+$/, 'catalog.json');
    console.log('-- 公开 catalog: ' + catalogUrl);
    const got = await fetchOk(catalogUrl);
    check('公开的 catalog.json 可下载（HTTP 200）', got.ok, got.status ? 'HTTP ' + got.status : got.error);
    if (got.ok) {
      const remote = Buffer.from(await got.res.arrayBuffer());
      const local = fs.readFileSync(catalogPath);
      check('公开 catalog 与本地逐字节一致（sha256）', sha256(remote) === sha256(local),
        sha256(remote).slice(0, 12) + '… vs ' + sha256(local).slice(0, 12) + '…');
    }
  }

  for (const c of components) {
    const a = c.artifact || {};
    const url = String(a.url || '');
    console.log('-- ' + (c.id || '?') + ': ' + url);
    if (url.indexOf('https://') !== 0) {
      check((c.id || '?') + ' url 是 https 绝对地址', false, '裸文件名在 Releases 通道会失败 ✗');
      continue;
    }
    const got = await fetchOk(url);
    check((c.id || '?') + ' 产物公开可下载（HTTP 200）', got.ok, got.status ? 'HTTP ' + got.status : got.error);
    if (!got.ok) continue;
    const bytes = Buffer.from(await got.res.arrayBuffer());
    check((c.id || '?') + ' size 与 catalog 一致', bytes.length === Number(a.size),
      '下载 ' + bytes.length + ' vs catalog ' + a.size);
    check((c.id || '?') + ' sha256 与 catalog 一致', sha256(bytes) === String(a.sha256),
      sha256(bytes).slice(0, 12) + '… vs ' + String(a.sha256).slice(0, 12) + '…');
  }

  console.log('');
  console.log('verify-store-source: ' + checks + ' checks, ' + failures + ' failures');
  process.exit(failures === 0 ? 0 : 1);
})();
