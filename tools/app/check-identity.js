#!/usr/bin/env node
'use strict';
/**
 * check-identity.js — 校验一份 `openhc-identity.json` 是否**形状合法**（能不能被我们的服务解析）。
 *
 * 设计上的硬规矩：**只打印"合规/不合规"和字段是否存在，绝不打印任何密钥内容**。
 * 那些密钥是别人的东西，落进终端、日志或聊天记录都是泄密。
 *
 *   node tools/app/check-identity.js <openhc-identity.json>
 *
 * 校验规则镜像 `native/hicar7-recv/src/common/identity.cpp`（同源于上游 `IdentityAssets.kt`）：
 *   format == 1；host.modelId 6 位大写十六进制；subModelId 2 位大写十六进制；
 *   brand / deviceName 非空白；nearbyKeys 三段都是 16 字节（Base64）；
 *   authService.packageName / serviceType 非空；envelopeVersion 非空。
 */
const fs = require('fs');

const file = process.argv[2];
if (!file) {
    console.error('usage: node tools/app/check-identity.js <openhc-identity.json>');
    process.exit(2);
}
if (!fs.existsSync(file)) {
    console.error('找不到文件：' + file);
    process.exit(2);
}

let checks = 0;
let failed = 0;
function check(name, ok, detail) {
    checks += 1;
    if (!ok) failed += 1;
    console.log((ok ? '  ok   ' : '  FAIL ') + name + (detail === undefined ? '' : ' —— ' + detail));
    return ok;
}

const HEX6 = /^[0-9A-F]{6}$/;
const HEX2 = /^[0-9A-F]{2}$/;

let raw = null;
let parseError = null;
try {
    raw = JSON.parse(fs.readFileSync(file, 'utf8').replace(/^\uFEFF/, ''));
} catch (e) {
    parseError = e.message;
}

check('文件是合法 JSON', parseError === null, parseError || undefined);

if (raw && typeof raw === 'object') {
    console.log('  顶层字段：' + Object.keys(raw).join(', ')); // 字段名是公开信息，值不是
    check('format == 1', raw.format === 1, 'format=' + JSON.stringify(raw.format));

    const host = raw.host || {};
    check('host.modelId 是 6 位大写十六进制', HEX6.test(host.modelId || ''));
    check('host.subModelId 是 2 位大写十六进制', HEX2.test(host.subModelId || ''));
    check('host.brand 非空白', typeof host.brand === 'string' && host.brand.trim().length > 0,
        '长度 ' + (typeof host.brand === 'string' ? host.brand.trim().length : 0));
    check('host.deviceName 非空白', typeof host.deviceName === 'string' && host.deviceName.trim().length > 0,
        '长度 ' + (typeof host.deviceName === 'string' ? host.deviceName.trim().length : 0));

    const keys = raw.nearbyKeys || {};
    ['rootKey', 'constA', 'constB'].forEach((name) => {
        const value = keys[name];
        const isString = typeof value === 'string' && value.length > 0;
        // 只报"能不能解出 16 字节"，**不报内容**
        let bytes = -1;
        if (isString) {
            try {
                bytes = Buffer.from(value, 'base64').length;
            } catch (e) {
                bytes = -1;
            }
        }
        check('nearbyKeys.' + name + ' 是 16 字节（Base64）', bytes === 16, '解出 ' + bytes + ' 字节');
    });

    const service = raw.authService || {};
    check('authService.packageName 非空', typeof service.packageName === 'string' && service.packageName.length > 0,
        '长度 ' + (typeof service.packageName === 'string' ? service.packageName.length : 0));
    check('authService.serviceType 非空', typeof service.serviceType === 'string' && service.serviceType.length > 0,
        '长度 ' + (typeof service.serviceType === 'string' ? service.serviceType.length : 0));
    check('authService.envelopeVersion 非空',
        typeof service.envelopeVersion === 'string' && service.envelopeVersion.length > 0,
        '长度 ' + (typeof service.envelopeVersion === 'string' ? service.envelopeVersion.length : 0));

    if (failed === 0) {
        console.log('\n  这份文件形状合法：我们的服务可以解析它。');
        console.log('  还需在服务端提供车机真实蓝牙地址（--bluetooth），因为 DeviceId = f(modelId, subModelId, 蓝牙地址)。');
    }
}

console.log(`\n${checks - failed} of ${checks} checks ok`);
console.log(failed === 0 ? 'check-identity: OK' : 'check-identity: FAILED');
process.exit(failed === 0 ? 0 : 1);
