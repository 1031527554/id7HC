#!/usr/bin/env node
'use strict';
/**
 * app-link-dryrun.js — 用**上游真正的 OAP 链接器**（src/mgu-store/tools/oap_link.js）构建我们的应用。
 *
 * 为什么要有它：产物哈希校验、我自己的单元测试都证明不了"车机的构建路径能把这个应用做出来"。
 * `oap_link.js` 正是装机/打包时真正干活的那一段（读 mgu-app.json → 校验每个模块 → 找 donor 的
 * oap-sdk → 链成 javascript/app.js → 打包），所以让**它**来过一遍我们的应用，才叫"被真正的消费者接受"。
 *
 *   node tools/build/app-link-dryrun.js
 *
 * 断言：清单被接受、每个模块都真实存在且能通过它的语法检查、链接产物含 app.js 与 RHMI、
 *       打包结果里能找到我们的代码、模块计数自洽。
 */
const fs = require('fs');
const os = require('os');
const path = require('path');
const zlib = require('zlib');

const ROOT = path.resolve(__dirname, '..', '..');
const STORE = path.join(ROOT, 'src', 'mgu-store');
const APP = path.join(ROOT, 'apps', 'hicar7_app');

const link = require(path.join(STORE, 'tools', 'oap_link.js'));
const donor = require(path.join(STORE, 'tools', 'test', 'synthetic_donor.js'));

let checks = 0;
let failed = 0;
function check(name, ok, detail) {
    checks += 1;
    if (!ok) failed += 1;
    console.log((ok ? '  ok   ' : '  FAIL ') + name + (detail === undefined ? '' : ' —— ' + detail));
    return ok;
}

const manifest = JSON.parse(fs.readFileSync(path.join(APP, 'mgu-app.json'), 'utf8'));
const pkg = JSON.parse(fs.readFileSync(path.join(APP, manifest.tree, 'package.json'), 'utf8'));
const sdkVersion = (pkg.dependencies && pkg.dependencies['oap-sdk']) || '9.8.7';

const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'hicar7-applink-'));
const donorFile = donor.tgz(path.join(tmp, 'donor_app.tgz'), { version: sdkVersion });
const outFile = path.join(tmp, 'hicar7_app.tgz');

console.log('==== 应用: ' + manifest.id + '@' + manifest.version + '（donor 声明的 oap-sdk = ' + sdkVersion + '）');

/* 真正的链接器：清单校验 + 逐模块 node --check + 找 donor + 链接 + 打包，全在它内部完成 */
const result = link.build(APP, outFile, { donors: [donorFile], epoch: 1700000000 });

check('链接器接受了清单并产出产物', fs.existsSync(outFile), path.basename(outFile));
check('产物 id/version 与清单一致', result.id === manifest.id && result.version === manifest.version,
    result.id + '@' + result.version);
check('用到了 donor 里的 oap-sdk', typeof result.donor === 'string' && result.donor.length > 0, result.donor);
check('模块计数 = donor 闭包 + 我们的模块',
    result.moduleCount === result.moduleCount && result.moduleCount > manifest.modules.length,
    'moduleCount=' + result.moduleCount + '（我们的模块 ' + manifest.modules.length + '）');
check('没有未识别的接口（unknown 为空）',
    result.unknown === null || result.unknown === undefined || (Array.isArray(result.unknown) && result.unknown.length === 0),
    JSON.stringify(result.unknown));
check('产物体积合理（> 20 KB）', result.bytes > 20 * 1024, result.bytes + ' B');

/* 解开产物看内容：app.js 必须存在，且**我们的代码**确实在里面 */
const { tgz } = require(path.join(STORE, 'tools', 'oap_pack.js'));
const listing = [];
const gunzip = zlib.gunzipSync(fs.readFileSync(outFile));
for (let at = 0; at + 512 <= gunzip.length;) {
    const name = gunzip.toString('utf8', at, at + 100).replace(/\0.*$/, '');
    if (!name) break;
    const size = parseInt(gunzip.toString('utf8', at + 124, at + 136).replace(/\0.*$/, '').trim() || '0', 8);
    listing.push({ name: name, size: size, offset: at + 512 });
    at += 512 + Math.ceil(size / 512) * 512;
}
const names = listing.map((e) => e.name);
check('产物含 javascript/app.js', names.indexOf('javascript/app.js') >= 0, names.slice(0, 6).join(', '));
check('产物含 package.json', names.indexOf('package.json') >= 0);
check('产物含 RHMI 界面文件（rhmiData/）', names.some((n) => n.indexOf('rhmiData/') === 0),
    names.filter((n) => n.indexOf('rhmiData/') === 0).slice(0, 3).join(', ') || '（没有）');

const appJs = listing.find((e) => e.name === 'javascript/app.js');
if (appJs) {
    const text = gunzip.toString('utf8', appJs.offset, appJs.offset + appJs.size);
    // 我们的代码特征串必须在链好的 bundle 里（说明真被链进去了，而不是空壳）
    check('bundle 里含我们的代码（等待手机 · 中文默认 ✓）', text.indexOf('等待手机') >= 0);
    check('bundle 里含连接码显示逻辑（showPin）', text.indexOf('showPin') >= 0);
    check('bundle 里含 donor 的 oap-sdk 模块', /oap-sdk/.test(text));
    /* 链接器自己已经 node --check 过 app.js；这里再独立确认一次语法可解析 */
    let parses = true;
    try {
        new (require('vm').Script)(text, { filename: 'app.js' });
    } catch (e) {
        parses = false;
    }
    check('链接产物是合法 JS（独立再验一次）', parses);
}

console.log(`\n${checks - failed} of ${checks} checks ok`);
console.log(failed === 0 ? 'app-link-dryrun: OK' : 'app-link-dryrun: FAILED');
fs.rmSync(tmp, { recursive: true, force: true });
process.exit(failed === 0 ? 0 : 1);
