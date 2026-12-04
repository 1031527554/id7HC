// 应用清单（mgu-app.json）与**上游权威实例**的一致性自检（退出码即结论）。
//
// 为什么需要：清单字段名/取值只有车机宿主认了才有效，装错字段名会在**装机时才暴露** ✗。
// 上游 `apps/robertn_store/mgu-app.json` 是"一定能装上车"的权威实例（Store 自己），
// 拿它当参照，比我们自己猜字段靠谱得多。
//
// 注意（我用这条守住自己）：上游 `deploy/test/run.js` 里 `robertn_demo` 的 `tree` 写成
// `<id>@<version>`，那只是它造"源码包"时**暂存目录**的名字 —— `tree` 指的是**包内**目录名，
// `"package"` 与 `<id>@<version>` 都合法。别因为看到那行就以为我们的 `"package"` 错了 ✗。
'use strict';

const fs = require('fs');
const path = require('path');

const root = path.resolve(__dirname, '..', '..');
const appDir = path.join(root, 'apps', 'hicar7_app');
const upstreamPath = path.join(root, 'src', 'mgu-store', 'apps', 'robertn_store', 'mgu-app.json');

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

const ours = JSON.parse(fs.readFileSync(path.join(appDir, 'mgu-app.json'), 'utf8'));
const upstream = JSON.parse(fs.readFileSync(upstreamPath, 'utf8'));

/* 1) 只允许上游也有的顶层字段（不自造字段） */
const upstreamKeys = Object.keys(upstream);
const ourKeys = Object.keys(ours);
const invented = ourKeys.filter((k) => !upstreamKeys.includes(k));
ok('顶层字段都在上游实例里出现过（不自造字段）', invented.length === 0,
  '多出来的字段：' + invented.join(', '));

/* 2) 上游实例有的必填字段，我们也要有 */
for (const key of ['schema', 'id', 'version', 'tree', 'modules']) {
  ok('有 "' + key + '" 字段', Object.prototype.hasOwnProperty.call(ours, key));
}

/* 3) schema 与上游一致（=1） */
ok('schema 与上游一致（1）', ours.schema === upstream.schema && ours.schema === 1,
  '我们 ' + ours.schema + ' / 上游 ' + upstream.schema);

/* 4) tree 指的是**包内**已存在的目录，且里面有 package.json（上游部署测试也是这么摆的） */
const treeDir = path.join(appDir, ours.tree);
ok('tree 指向已存在的目录（' + ours.tree + '）', fs.existsSync(treeDir) && fs.statSync(treeDir).isDirectory());
ok('tree 目录里有 package.json', fs.existsSync(path.join(treeDir, 'package.json')));

/* 5) modules 里每个路径都真的存在（装机时少一个文件就是运行时崩溃） */
const missingModules = ours.modules.filter((m) => !fs.existsSync(path.join(appDir, m)));
ok('modules 里每个路径都存在', missingModules.length === 0, '缺少：' + missingModules.join(', '));

/* 6) sdk 里的每一项都要在上游实例里出现过（宿主只认得这些） */
const unknownSdk = ours.sdk.filter((s) => !upstream.sdk.includes(s));
ok('sdk 每一项都在上游实例里出现过', unknownSdk.length === 0, '多出来的：' + unknownSdk.join(', '));

/* 7) id 与目录/组件命名一致（装机系统按 id 找东西） */
ok('id 与目录名一致（hicar7_app）', ours.id === path.basename(appDir), 'id=' + ours.id);
ok('version 形如 x.y.z', /^\d+\.\d+\.\d+$/.test(ours.version), 'version=' + ours.version);

console.log('\n' + checks + ' checks, ' + failures + ' failures');
process.exit(failures === 0 ? 0 : 1);
