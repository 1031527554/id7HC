// check-baseline.js — 用**本次真跑**的计数核对 `tools/build/baseline.json`（提交在仓库里的单一真值）。
//
// 为什么需要：文档里的 "N checks / M 用例" 反复漂移过（第 101/148/176/194/… 轮都在手工同步 ✗），
// 而 `check-doc-consistency.js` 的 R4a/R4b 只能保证"**文档之间**一致"——**两边一起写错它照样绿** ✗。
// 本脚本补上"与**实测**比"这一步：总闸跑完 C++ 与应用套件后把实测值写成 JSON 交进来；
// 不一致就红，并**打印要改成的确切数字**（改 baseline.json 与文档里的数字，再复跑总闸）。
//
// 用法（总闸里就是这么调的）：
//   node tools/build/check-baseline.js --actual <本次实测.json>
//   node tools/build/check-baseline.js            # 只打印当前基线（供人看）
'use strict';

const fs = require('fs');
const path = require('path');

const ROOT = path.resolve(__dirname, '..', '..');
const BASELINE = path.join(ROOT, 'tools', 'build', 'baseline.json');
const argOf = (name, fallback) => {
  const at = process.argv.indexOf(name);
  return at >= 0 && process.argv[at + 1] ? process.argv[at + 1] : fallback;
};

if (!fs.existsSync(BASELINE)) {
  console.log('FAIL 找不到基线文件：' + BASELINE);
  process.exit(1);
}
const baseline = JSON.parse(fs.readFileSync(BASELINE, 'utf8'));
const actualPath = argOf('--actual', '');

if (!actualPath) {
  console.log('基线（tools/build/baseline.json）：C++ ' + baseline.cpp_checks + ' checks / ' +
    baseline.cpp_cases + ' 用例；应用 ' + baseline.app_checks + ' checks；装机干跑 ' +
    baseline.install_dryrun_checks + '；链接干跑 ' + baseline.app_link_checks + '；向量 ' + baseline.vectors);
  console.log('check-baseline: 0 checks, 0 failures（只打印，未核对）');
  process.exit(0);
}

if (!fs.existsSync(actualPath)) {
  console.log('FAIL 找不到本次实测值：' + actualPath + '（总闸应当先生成它）');
  process.exit(1);
}
const actual = JSON.parse(fs.readFileSync(actualPath, 'utf8'));

let checks = 0;
let failures = 0;
const rows = [
  ['cpp_checks', 'C++ checks'],
  ['cpp_cases', 'C++ 用例'],
  ['app_checks', '应用 checks'],
  ['install_dryrun_checks', '装机干跑 checks'],
  ['app_link_checks', '链接干跑 checks'],
];
for (const [key, label] of rows) {
  checks += 1;
  const want = baseline[key];
  const got = actual[key];
  if (got === undefined) {
    console.log('FAIL ' + label + '：本次实测没给出该数字（总闸解析失败？）');
    failures += 1;
    continue;
  }
  if (want === got) {
    console.log('ok   ' + label + ' = ' + got + '（与基线一致）');
  } else {
    failures += 1;
    console.log('FAIL ' + label + '：基线写 ' + want + '，本次实测 ' + got +
      ' ⇒ 改 tools/build/baseline.json 与文档里的数字，再复跑总闸');
  }
}

console.log('');
console.log('check-baseline: ' + checks + ' checks, ' + failures + ' failures');
process.exit(failures === 0 ? 0 : 1);
