'use strict';

/**
 * 一致性核对：**起网受阻短码**在三个地方必须一致 ——
 *   ① native 侧 net/wifi_radio_guard.cpp（`wifi_start_error_code` 的返回值）
 *   ② 应用侧 apps/hicar7_app/src/app.js（`WIFI_CODES`）
 *   ③ 文档 docs/handoff.md 与 docs/on-car-runbook.md 里提到的短码
 *
 * 为什么值得单独一个 harness：这三处一旦不一致，症状是"屏上显示了一个谁都不认识的码"
 * 或者"文档让你看到的码根本不会出现"——而且平时没人会发现。`carplay` 大小写那次就是这一类。
 *
 * 判据：① == ②（集合完全相同）；③ ⊆ ①（文档不能提不存在的码）。
 * 退出码即结论：0 = 一致。
 */
var fs = require('fs');
var path = require('path');

var ROOT = path.join(__dirname, '..', '..');
var failures = 0;
var checks = 0;

function check(what, ok, detail) {
  checks += 1;
  if (ok) {
    console.log('ok   ' + what);
  } else {
    console.log('FAIL ' + what + (detail ? '  —— ' + detail : ''));
    failures += 1;
  }
}

function readText(rel) {
  return fs.readFileSync(path.join(ROOT, rel), 'utf8');
}

function uniq(values) {
  var out = [];
  values.forEach(function (v) {
    if (out.indexOf(v) === -1) out.push(v);
  });
  return out.sort();
}

function same(a, b) {
  return a.length === b.length && a.every(function (v, i) { return v === b[i]; });
}

/* ① native：wifi_start_error_code 里 return "WIFI …" 的字面量 */
var guardSrc = readText('native/hicar7-recv/src/net/wifi_radio_guard.cpp');
var nativeCodes = uniq((guardSrc.match(/return\s+"(WIFI [A-Z]+)"/g) || []).map(function (m) {
  return m.replace(/.*"(WIFI [A-Z]+)"/, '$1');
}));
check('native 侧能读出短码（至少 3 个）', nativeCodes.length >= 3, JSON.stringify(nativeCodes));

/* ② 应用：WIFI_CODES 数组 */
var appSrc = readText('apps/hicar7_app/src/app.js');
var appBlock = (appSrc.match(/var WIFI_CODES = \[([\s\S]*?)\];/) || [])[1] || '';
var appCodes = uniq((appBlock.match(/'(WIFI [A-Z]+)'/g) || []).map(function (m) {
  return m.replace(/'(WIFI [A-Z]+)'/, '$1');
}));
check('应用侧能读出短码列表', appCodes.length > 0, JSON.stringify(appCodes));
check('① native 与 ② 应用**完全相同**', same(nativeCodes, appCodes),
      'native=' + JSON.stringify(nativeCodes) + ' app=' + JSON.stringify(appCodes));

/* ③ 文档：提到的短码必须是 ① 里存在的 */
['docs/handoff.md', 'docs/on-car-runbook.md'].forEach(function (doc) {
  var text = readText(doc);
  var mentioned = uniq((text.match(/WIFI [A-Z]+/g) || []));
  var unknown = mentioned.filter(function (code) { return nativeCodes.indexOf(code) === -1; });
  check(doc + ' 里没有不存在的短码', unknown.length === 0,
        '不存在的: ' + JSON.stringify(unknown));
});

console.log('');
console.log(checks + ' checks, ' + failures + ' failures');
process.exit(failures === 0 ? 0 : 1);
