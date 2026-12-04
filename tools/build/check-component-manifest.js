// 工具清单（component.json）与**上游权威实例**的一致性自检 + 产物内清单不变量（退出码即结论）。
//
// 两个层面：
//   ① 源码清单：字段名只允许上游真实实例里出现过的；内部引用（from/units/enable）必须自洽 ✗→✓。
//   ② 产物清单：上游部署测试的硬性不变量 —— 打包后的 component.json 里**每个文件都要有 sha256**、
//      且**不能残留 `from` 源码路径**（否则等于把构建机目录结构泄进产物，且装机无法校验完整性）。
//
// 参照物：上游 `src/mgu-store/**/component.json`（Store/updater/render/uplink/python/deploy 自己的清单，
// 它们都真的装上车跑过）。跑法：node tools/build/check-component-manifest.js
'use strict';

const fs = require('fs');
const path = require('path');
const { execFileSync } = require('child_process');

const root = path.resolve(__dirname, '..', '..');
const compDir = path.join(root, 'native', 'hicar7-recv');
const upstreamRoot = path.join(root, 'src', 'mgu-store');
const ours = JSON.parse(fs.readFileSync(path.join(compDir, 'component.json'), 'utf8'));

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

/* ── ① 源码清单 ────────────────────────────────────────────────────────────── */

/* 上游所有实例的字段并集 = 允许出现的字段 */
function upstreamManifests(dir, found = []) {
  for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
    if (entry.name === 'node_modules') continue;
    const full = path.join(dir, entry.name);
    if (entry.isDirectory()) upstreamManifests(full, found);
    else if (entry.name === 'component.json') found.push(full);
  }
  return found;
}
const upstreamFiles = upstreamManifests(upstreamRoot);
const allowed = new Set();
let examples = 0;
for (const file of upstreamFiles) {
  try {
    const manifest = JSON.parse(fs.readFileSync(file, 'utf8'));
    if (manifest && manifest.id && manifest.files) {
      examples += 1;
      Object.keys(manifest).forEach((k) => allowed.add(k));
    }
  } catch (_) { /* 读不动的不算参照 */ }
}
ok('找到上游 component.json 参照实例', examples >= 3, '只有 ' + examples + ' 个');

const invented = Object.keys(ours).filter((k) => !allowed.has(k));
ok('顶层字段都在上游实例里出现过（不自造字段）', invented.length === 0,
  '多出来的：' + invented.join(', ') + '（上游字段：' + [...allowed].join(',') + '）');
for (const key of ['id', 'kind', 'version', 'title', 'files']) {
  ok('有 "' + key + '" 字段', Object.prototype.hasOwnProperty.call(ours, key));
}
ok('id 与组件目录名一致（hicar7-recv）', ours.id === path.basename(compDir), 'id=' + ours.id);
ok('kind 是上游出现过的取值', ['tool', 'app', 'driver'].includes(ours.kind), 'kind=' + ours.kind);
ok('version 形如 x.y.z', /^\d+\.\d+\.\d+$/.test(ours.version), 'version=' + ours.version);
ok('files 非空', Array.isArray(ours.files) && ours.files.length > 0);

/* 内部引用自洽：from 指的文件真的在。
   **唯一例外**：`openhc-identity.json` —— 它**绝不进仓库**（从公开的 OpenHC APK 取出，见 runbook §2.2），
   而是在 `tools/pack/make-dist.ps1` 打包时从仓库外**暂存**进来、打完立刻删掉 ✓。
   所以这里反过来断言"**仓库里不能有它**"（证明暂存真的清掉了 ✓），并允许它不在源码树里 ✓。 */
const IDENTITY_NAME = 'openhc-identity.json';
const missingFrom = [];
let identityLeak = null;
for (const f of ours.files) {
  if (!f.path || !f.from) { missingFrom.push('(缺 path/from)'); continue; }
  if (f.path === IDENTITY_NAME) {
    const inRepo = path.join(compDir, IDENTITY_NAME);
    if (fs.existsSync(inRepo)) identityLeak = inRepo;
    continue;
  }
  if (!fs.existsSync(path.join(compDir, f.from))) missingFrom.push(f.from);
}
ok('files[].from 指向的文件都存在（身份文件除外，它打包时注入）', missingFrom.length === 0, '缺少：' + missingFrom.join(', '));
ok('身份文件不在仓库里（打包时才暂存、打完即删）', identityLeak === null,
  identityLeak ? '仓库里居然有它：' + identityLeak : 'ok');
ok('身份文件在清单里、且声明为 0600', ours.files.some((f) => f.path === IDENTITY_NAME && String(f.mode) === '0600'));
ok('files[].mode 是四位八进制串', ours.files.every((f) => /^0[0-7]{3}$/.test(String(f.mode))));

const unitNames = new Set((ours.units || []).map((u) => u.name));
const missingUnits = (ours.units || []).filter((u) => !fs.existsSync(path.join(compDir, u.from)));
ok('units[].from 指向的文件都存在', missingUnits.length === 0,
  '缺少：' + missingUnits.map((u) => u.from).join(', '));
const badEnable = (ours.enable || []).filter((e) => !unitNames.has(e.unit));
ok('enable[].unit 都在 units 里声明过', badEnable.length === 0,
  '未声明：' + badEnable.map((e) => e.unit).join(', '));
ok('requires 里的依赖名非空', Object.keys(ours.requires || {}).every((k) => k.length > 0));

/* ── ② 产物清单的不变量（有 tgz 才查；没有就如实说明跳过）────────────────────── */

const distDir = path.join(root, 'dist');
const tgz = path.join(distDir, ours.id + '@' + ours.version + '.tgz');
if (!fs.existsSync(tgz)) {
  console.log('note 产物不存在，跳过产物检查：' + path.relative(root, tgz));
} else {
  let entries = [];
  let inner = null;
  try {
    entries = execFileSync('tar', ['-tzf', tgz], { encoding: 'utf8' }).split('\n').filter(Boolean);
    inner = JSON.parse(execFileSync('tar', ['-xzf', tgz, '-O', 'component.json'], { encoding: 'utf8' }));
  } catch (error) {
    ok('能读出产物里的 component.json', false, String(error.message).slice(0, 120));
  }
  if (inner) {
    ok('产物里的 component.json 能解析', typeof inner.id === 'string');
    ok('产物里的 id/version 与源码一致',
      inner.id === ours.id && inner.version === ours.version);
    const noSha = (inner.files || []).filter((f) => !/^[0-9a-f]{64}$/.test(String(f.sha256)));
    ok('产物里每个文件都有 sha256（上游不变量）', noSha.length === 0,
      '缺 sha256：' + noSha.map((f) => f.path).join(', '));
    const leaked = (inner.files || []).filter((f) => f.from !== undefined);
    ok('产物里不残留 from 源码路径（上游不变量）', leaked.length === 0,
      '残留：' + leaked.map((f) => f.path).join(', '));
    const archived = new Set(entries.map((e) => e.replace(/^\.\//, '')));
    /* 归档布局（与上游一致）：component.json + files/<path> + units/<name>。
       注意：`files/` 这一层前缀是我第一版漏掉的 —— 我因此先判成"产物缺文件" ✗，
       实际是我**假设错了路径** ✓。检查产物前先把真实布局打印出来看，比按记忆写断言靠谱。 */
    const listedFiles = (inner.files || []).map((f) => 'files/' + f.path);
    const absent = listedFiles.filter((p) => !archived.has(p));
    ok('清单列的文件都在归档里（files/<path>）', absent.length === 0, '不在归档：' + absent.join(', '));
    const listedUnits = (inner.units || []).map((u) => 'units/' + u.name);
    const absentUnits = listedUnits.filter((p) => !archived.has(p));
    ok('清单列的 unit 都在归档里', absentUnits.length === 0, '不在归档：' + absentUnits.join(', '));
  }
}

console.log('\n' + checks + ' checks, ' + failures + ' failures');
process.exit(failures === 0 ? 0 : 1);
