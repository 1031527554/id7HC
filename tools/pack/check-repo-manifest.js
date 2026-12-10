// mgu-repo.json 自检（退出码即结论）—— **2026-12-10 新增**：这个文件此前**没有任何门禁** ✗。
//
// 它是什么：**分支通道（repo tree）**下 Store 读的仓库描述（`sources.js`），以及给人看的
// `service` 块（真正生效的次序/权限来自随包的 unit，见 docs/packaging.md §6.1c）。
// 我们**不让车主走分支通道**（二进制在 `native/hicar7-recv/build/` 而不入库 ⇒ 分支通道必然
// `is missing` ✗，见 publishing.md §5.3），但文件本身仍然会随仓库发布 ⇒ 它里面的版本/依赖
// **必须与产物、与各组件自己的清单一致**，否则将来有人照它做会拿到过期值 ✗。
//
// 起这条检查的起因（实测）：`mgu-repo.json` 的 app 条目还写着 `"requires": { "hicar7-recv": "0.1.0" }`，
// 而 catalog 与 tool 都是 `0.1.1` —— 没人管、也没门禁 ⇒ 漂移活了下来 ✗。
//
// 用法：node tools/pack/check-repo-manifest.js [--dir <仓库根>]
'use strict';

const fs = require('fs');
const path = require('path');

const args = process.argv.slice(2);
const dirIndex = args.indexOf('--dir');
const root = dirIndex >= 0 && args[dirIndex + 1]
    ? path.resolve(args[dirIndex + 1])
    : path.resolve(__dirname, '..', '..');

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
    return condition;
}

const SEMVER = /^\d+\.\d+\.\d+$/;
const repoPath = path.join(root, 'mgu-repo.json');
if (!fs.existsSync(repoPath)) {
    console.log('FAIL 找不到 ' + repoPath);
    process.exit(1);
}

let repo = null;
let parseError = null;
try {
    repo = JSON.parse(fs.readFileSync(repoPath, 'utf8'));
} catch (e) {
    parseError = String(e.message);
}
ok('mgu-repo.json 可解析', repo !== null, parseError || '');
if (!repo) {
    console.log('\n' + checks + ' checks, ' + failures + ' failures');
    process.exit(1);
}

/* 1) schema 与上游一致（`sources.js` 读的就是 schema 1 的 components[]/apps/tools） */
ok('schema 是 1', repo.schema === 1, 'schema=' + repo.schema);
ok('有 components[] 数组', Array.isArray(repo.components), typeof repo.components);

/* 2) 每个条目指名自己的清单文件；**清单里的 id 必须等于条目 id**，**version 若写了就必须与清单一致**。
     （上游 `sources.js`：对 tool 读 `component.json`、对 app 读 `mgu-app.json`，并比 `c.id !== rc.id`、
      取 `c.version`（**取自清单**）做 SEMVER 校验 ⇒ 条目里的 `version` 是**冗余的人读字段**，
      写错了最初不会被拒、却会误导照它操作的人 ✗。实测：app 条目写 `requires: hicar7-recv 0.1.0` 而 tool 是 0.1.1 漂了很久。
      ⚠️ 注意：app 条目**本来就可以不写 `version`** —— 上游 Store 自己那份 `mgu-repo.json` 就只有
      `{id,kind,path,build:"unit"}`（`src/mgu-store/mgu-repo.json`）✓；所以这里只查"写了就得对"。） */
const entryProblems = [];
for (const c of repo.components || []) {
    if (!c || !c.id || !c.path) {
        entryProblems.push((c && c.id) + '(缺 id/path)');
        continue;
    }
    if (c.version !== undefined && !SEMVER.test(String(c.version))) {
        entryProblems.push(c.id + '(version ' + c.version + ' 不是 x.y.z)');
        continue;
    }
    const manifestName = c.kind === 'tool' ? 'component.json' : 'mgu-app.json';
    const manifestPath = path.join(root, c.path, manifestName);
    if (!fs.existsSync(manifestPath)) {
        entryProblems.push(c.id + '(' + path.relative(root, manifestPath) + ' 不存在)');
        continue;
    }
    let own = null;
    try { own = JSON.parse(fs.readFileSync(manifestPath, 'utf8')); } catch (e) { /* 下面报 */ }
    if (!own || own.id !== c.id) {
        entryProblems.push(c.id + '(' + manifestName + ' 的 id 是 ' + (own && own.id) + ')');
    } else if (c.version !== undefined && own.version !== c.version) {
        entryProblems.push(c.id + '(条目 ' + c.version + ' 与 ' + manifestName + ' 的 ' + own.version + ' 不一致)');
    }
}
ok('每条目的 id 与它自己清单一致；写了 version 就必须与清单的 version 一致',
    entryProblems.length === 0, entryProblems.join(', '));

/* 3) app 条目 `requires` 里的 tool 版本必须**就是**该 tool 条目的版本
     （否则照分支通道装会去要一个不存在的版本 ⇒ `needs <id> <ver> or newer, which no source has` ✗） */
const requireProblems = [];
const toolVersion = {};
for (const c of repo.components || []) {
    if (c && c.kind === 'tool' && c.id) toolVersion[c.id] = c.version;
}
for (const c of repo.components || []) {
    for (const [dep, ver] of Object.entries((c && c.requires) || {})) {
        if (!SEMVER.test(String(ver))) {
            requireProblems.push(c.id + ' -> ' + dep + '=' + ver + '（不是 x.y.z）');
            continue;
        }
        /* 只对我们自己的组件做"必须相等"的判定：`mgu-deploy` 之类是**系统组件**，
           它的 requires 是"最低版本"（实车 0.8.36 ≥ 0.7.0 ✓），不能要求相等 ✗ */
        if (Object.prototype.hasOwnProperty.call(toolVersion, dep) && String(ver) !== String(toolVersion[dep])) {
            requireProblems.push(c.id + ' requires ' + dep + ' ' + ver + '，但 ' + dep + ' 条目是 ' + toolVersion[dep]);
        }
    }
}
ok('requires 指向我们自己组件的版本与本仓库条目一致（对系统组件只要求是 x.y.z）',
    requireProblems.length === 0, requireProblems.join(', '));

/* 4) tool 带 `service` 时，人读字段必须与随包 unit 里的对应行一致（docs/packaging.md §6.1c）。
     `mgu-repo.json` 的 `service` 只是说明（真正生效的是 unit），但它会随仓库发布 ⇒ 漂了就误导 ✗。 */
const serviceProblems = [];
for (const c of repo.components || []) {
    if (!c || c.kind !== 'tool' || !c.service) continue;
    const unitPath = path.join(root, c.path, 'systemd', c.id + '.service');
    if (!fs.existsSync(unitPath)) {
        serviceProblems.push(c.id + '(' + path.relative(root, unitPath) + ' 不存在)');
        continue;
    }
    const unit = fs.readFileSync(unitPath, 'utf8');
    const sv = c.service;
    if (sv.user && !unit.includes('User=' + sv.user)) serviceProblems.push(c.id + '(unit 没有 User=' + sv.user + ')');
    if (sv.runtimeDirectory && !unit.includes('RuntimeDirectory=' + sv.runtimeDirectory)) {
        serviceProblems.push(c.id + '(unit 没有 RuntimeDirectory=' + sv.runtimeDirectory + ')');
    }
    if (sv.wantedBy && !unit.includes('WantedBy=' + sv.wantedBy)) {
        serviceProblems.push(c.id + '(unit 没有 WantedBy=' + sv.wantedBy + ')');
    }
    /* `after` 要**两向**都合上（只查"声明的都在 unit 里"会漏掉"unit 里少了声明的那条" ✗ ——
       反向验证时真踩到：把 mgu-repo 的 `after` 从两条删成一条，单向检查照样绿 ✗）。
       unit 的 `After=` 取值集合必须与声明的完全一致（多余的、少了的都算漂）。 */
    if (Array.isArray(sv.after)) {
        const afterLine = (unit.match(/^After=(.*)$/m) || [])[1] || '';
        const inUnit = afterLine.split(/\s+/).filter(Boolean).sort();
        const declared = sv.after.slice().sort();
        if (JSON.stringify(inUnit) !== JSON.stringify(declared)) {
            serviceProblems.push(c.id + '(After 不一致：unit=' + JSON.stringify(inUnit) +
                ' vs 声明=' + JSON.stringify(declared) + ')');
        }
    }
    if (sv.exec && !unit.includes(sv.exec)) serviceProblems.push(c.id + '(unit 的 ExecStart 里没有 ' + sv.exec + ')');
}
ok('tool 的 service 块与随包 unit 一致（人读说明不漂）', serviceProblems.length === 0, serviceProblems.join(', '));

console.log('\n' + checks + ' checks, ' + failures + ' failures');
process.exit(failures === 0 ? 0 : 1);
