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

/* 8) SOME/IP 清单 `package/manifest.json` —— **2026-12-08 车上实测踩到** ✗→✓
   车机 AppManager 装应用时找它：缺了就 `No manifest.json found. Abort installation; nothing is installed` ✗
   （车主照片原文）。我们此前按"链接器 unknown: null"判过"不需要它" ✗ —— 离车干跑用的是链接器、
   车上却是 AppManager，两者要求不同 ⇒ 这条检查就是防止再漏。
   接口集合取**本平台上同类 app 的可用基准**（`src/idrive-apps` 的 robertn_waze_cluster，MIT）：
   多列的接口在车上不存在时 deploy 会自动剔除（`deploy/CHANGELOG.md:270`）⇒ 超集是安全方向 ✓。 */
const refManifestPath = path.join(root, 'src', 'idrive-apps', 'apps', 'robertn_waze_cluster', 'package', 'manifest.json');
const manifestPath = path.join(treeDir, 'manifest.json');
ok('有 package/manifest.json（车机 AppManager 的硬要求）', fs.existsSync(manifestPath), manifestPath.replace(root + path.sep, ''));
const pkgJson = JSON.parse(fs.readFileSync(path.join(treeDir, 'package.json'), 'utf8'));
ok('package.json 的 files[] 列了 manifest.json', Array.isArray(pkgJson.files) && pkgJson.files.includes('manifest.json'),
  'files=' + JSON.stringify(pkgJson.files));
ok('oapAppSettings.someipManifest 指到 manifest.json（链接器按它读）',
  pkgJson.oapAppSettings && pkgJson.oapAppSettings.someipManifest === 'manifest.json',
  'someipManifest=' + (pkgJson.oapAppSettings && pkgJson.oapAppSettings.someipManifest));
ok('package.json 与 mgu-app.json 的 version 一致', pkgJson.version === ours.version,
  pkgJson.version + ' vs ' + ours.version);
if (fs.existsSync(manifestPath)) {
  let man = null;
  let parseError = null;
  try { man = JSON.parse(fs.readFileSync(manifestPath, 'utf8')); } catch (e) { parseError = String(e.message); }
  ok('manifest.json 可解析', man !== null, parseError || '');
  if (man) {
    ok('manifest.json 有 proxies/services 两个对象',
      man.proxies && typeof man.proxies === 'object' && man.services && typeof man.services === 'object');
    /* 覆盖参照 app 的接口集合：少一个都可能是"运行期调不通"✗ */
    if (fs.existsSync(refManifestPath)) {
      const ref = JSON.parse(fs.readFileSync(refManifestPath, 'utf8'));
      const missing = Object.keys(ref.proxies || {}).filter((k) => !(man.proxies || {})[k]);
      const missingSvc = Object.keys(ref.services || {}).filter((k) => !(man.services || {})[k]);
      ok('proxies 覆盖参照 app 的接口集合', missing.length === 0, '缺：' + missing.join(', '));
      ok('services 覆盖参照 app 的集合', missingSvc.length === 0, '缺：' + missingSvc.join(', '));
    } else {
      ok('参照 app 的 manifest 可读（src/idrive-apps 克隆）', false, '缺少 ' + refManifestPath);
    }
  }
}

/* 9) `package/permissions.json` —— **2026-12-10 补**（与上一条 `manifest.json` 同一类"只有装到车上才暴露"的要求 ✗）
   真应用树里都有它（`src/mgu-store/apps/robertn_store/package/permissions.json` 与
   `src/idrive-apps/apps/robertn_waze_cluster/package/permissions.json`，两份**逐字节相同**），
   而上游代码明说它会被校验：`tools/oap_link.js:822-824`「MainApp's aclManager.js reads both tables of an app's
   permissions.json **and fails the install when either is missing**」；`deploy/README.md:518` 也把它列进
   "装之前必须补齐"的清单。⚠️ **但这套补齐逻辑在我们这条路上不会跑** ✗：`completePermissions()` 只在
   ① module 模式（`oap_link.js:970`）与 ② **iDrive 8**（`mgu-deploy.js:6680`）里被调用；我们的 app 是
   **ID7 + build:unit** ⇒ 走 `validateSource → prepare:'build'`（`mgu-deploy.js:3106-3112`）→
   `oap_link.js:749-750` 只补 certification 与剔除本机没有的接口 ✗ ⇒ **必须自己带**。
   两条都要（`oap_pack.js:29-33` 只打包 `files[]` 点名的东西 ⇒ 文件在但没列 = 静默不随包 ✗）。 */
const permissionsPath = path.join(treeDir, 'permissions.json');
ok('有 package/permissions.json（MainApp aclManager 的硬要求）', fs.existsSync(permissionsPath),
  permissionsPath.replace(root + path.sep, ''));
ok('package.json 的 files[] 列了 permissions.json',
  Array.isArray(pkgJson.files) && pkgJson.files.includes('permissions.json'),
  'files=' + JSON.stringify(pkgJson.files));
if (fs.existsSync(permissionsPath)) {
  let acl = null;
  let aclError = null;
  try { acl = JSON.parse(fs.readFileSync(permissionsPath, 'utf8')); } catch (e) { aclError = String(e.message); }
  ok('permissions.json 可解析', acl !== null, aclError || '');
  if (acl) {
    /* 缺任一表 = 装不上（aclManager 两张都读）⇒ 分别断言，别只判"文件在" */
    ok('permissions.json 有 masterAccessTable 数组',
      Array.isArray(acl.masterAccessTable), typeof acl.masterAccessTable);
    ok('permissions.json 有 masterRegistrationTable 数组',
      Array.isArray(acl.masterRegistrationTable), typeof acl.masterRegistrationTable);
    /* 与**可用基准**逐字节一致 ⇒ 任何将来"顺手改错"都会红（上游两份本来就完全相同） */
    const refPermissions = ['src/idrive-apps/apps/robertn_waze_cluster/package/permissions.json',
      'src/mgu-store/apps/robertn_store/package/permissions.json']
      .map((r) => path.join(root, r)).filter((f) => fs.existsSync(f));
    if (refPermissions.length) {
      const norm = (b) => b.toString('utf8').replace(/\r\n/g, '\n');
      const same = refPermissions.some((f) =>
        norm(fs.readFileSync(f)) === norm(fs.readFileSync(permissionsPath)));
      ok('permissions.json 与参照 app 的那份一致（ACL 表逐条相同）', same,
        '参照：' + refPermissions.map((f) => f.replace(root + path.sep, '')).join(', '));
    } else {
      ok('参照 app 的 permissions.json 可读（src/idrive-apps 克隆）', false,
        '缺少 ' + refPermissions.join(', '));
    }
  }
}

/* 10) 版本字段四处一致（上游惯例：`mgu-app.json` / `package.json` / `npm-shrinkwrap.json` /
   `rhmiData/application.json` 全相等 —— robertn_store 就是 `0.9.48`×4）。
   2026-12-10 加入：我们发现过 `npm-shrinkwrap.json` 与 `application.json` 落在 0.1.0 而另两处是 0.1.1 的漂移 ✗
   （当时查证过**没有消费者**读/比这两个版本 ⇒ 不影响安装，但正是这种"没人管"的字段最容易长期漂移 ✗）。 */
const shrinkwrapPath = path.join(treeDir, 'npm-shrinkwrap.json');
const appJsonPath = path.join(treeDir, 'rhmiData', 'application.json');
if (fs.existsSync(shrinkwrapPath)) {
  const sw = JSON.parse(fs.readFileSync(shrinkwrapPath, 'utf8'));
  ok('npm-shrinkwrap.json 的 version 与 mgu-app.json 一致', sw.version === ours.version,
    sw.version + ' vs ' + ours.version);
} else {
  ok('有 package/npm-shrinkwrap.json', false, shrinkwrapPath.replace(root + path.sep, ''));
}
if (fs.existsSync(appJsonPath)) {
  const appJson = JSON.parse(fs.readFileSync(appJsonPath, 'utf8'));
  const v = appJson.application && appJson.application.version;
  ok('rhmiData/application.json 的 version 与 mgu-app.json 一致', v === ours.version,
    v + ' vs ' + ours.version);
} else {
  ok('有 package/rhmiData/application.json', false, appJsonPath.replace(root + path.sep, ''));
}

console.log('\n' + checks + ' checks, ' + failures + ' failures');
process.exit(failures === 0 ? 0 : 1);
