// check-line-endings.js — 仓库级**行尾**自检：**索引里**所有被跟踪的文本文件都必须是 **LF**。
//
// 为什么需要（2026-12-04 真踩到）：我用 PowerShell 的 `Get-Content | Set-Content` 改了两份文档，
// **悄悄把它们变成了 CRLF** ✗ —— 而 `check-doc-consistency.js` 用 `/\r?\n/` 切分，**看不见这个漂移** ✗；
// `check-oncar-scripts.js` 只盯 `tools/car/` 那 4 个脚本。于是"仓库里全是 LF"这条约定当时**没有门禁**。
// 本项目对行尾有真实需求：车机侧脚本经 `ssh "sh -s"` 喂入，CRLF 会让 busybox `sh` 把 `\r` 当命令的一部分
// （真踩过 `/usr/bin/env: node\r` ✗）；公开仓库被别人 clone 时，`.gitattributes` 的 `eol=lf` 也靠它守住。
//
// 判据（用 git 自己的视图 `git ls-files --eol`）：
//   · **硬判据**：文本文件的 `i/`（索引＝**对外发布的内容**）必须是 `lf`；二进制（`i/-text`）跳过；
//   · **软提示**：`w/`（工作树）非 lf 只在 Windows + autocrlf 场景下出现（索引仍是对的），**只警告不判失败** ✓
//     —— 这样门禁不会因为"本地检出形态"而红，同时把真实情况打印出来。
//
// 跑法：node tools/docs/check-line-endings.js [--repo <路径>]
'use strict';

const { execFileSync } = require('child_process');
const path = require('path');

const argOf = (name, fallback) => {
  const at = process.argv.indexOf(name);
  return at >= 0 && process.argv[at + 1] ? process.argv[at + 1] : fallback;
};
const ROOT = path.resolve(argOf('--repo', path.resolve(__dirname, '..', '..')));

function gitLsFilesEol() {
  try {
    return execFileSync('git', ['-C', ROOT, 'ls-files', '--eol'], {
      encoding: 'utf8',
      maxBuffer: 64 * 1024 * 1024,
    }).split('\n').filter((line) => line.trim().length > 0);
  } catch (err) {
    return null;
  }
}

const lines = gitLsFilesEol();
if (lines === null) {
  // 没有 git（或不是仓库）时**明说跳过**，不假装通过 ✓
  console.log('check-line-endings: 跳过（没有可用的 git 仓库：' + ROOT + '）');
  console.log('check-line-endings: 0 checks, 0 failures（跳过）');
  process.exit(0);
}

let checks = 0;
let failures = 0;
const badIndex = [];
const crlfWorktree = [];
const counts = { lf: 0, binary: 0 };

for (const line of lines) {
  const tab = line.indexOf('\t');
  const meta = (tab >= 0 ? line.slice(0, tab) : line).trim();
  const file = tab >= 0 ? line.slice(tab + 1) : '';
  const parts = meta.split(/\s+/);
  if (parts.length < 2) continue;
  const [indexEol, workEol] = parts;
  checks += 1;

  if (indexEol === 'i/-text') {          // 二进制：不做行尾要求
    counts.binary += 1;
    continue;
  }
  if (indexEol === 'i/lf') {
    counts.lf += 1;
  } else {
    failures += 1;
    badIndex.push(`${file}（索引 ${indexEol}）`);
  }
  if (workEol !== 'w/lf' && indexEol === 'i/lf') {
    crlfWorktree.push(`${file}（工作树 ${workEol}）`);
  }
}

console.log('check-line-endings: 跟踪文件 ' + checks + ' 个 —— 索引 LF ' + counts.lf +
  '、二进制 ' + counts.binary + '、**索引非 LF** ' + badIndex.length);
for (const item of badIndex.slice(0, 20)) console.log('  FAIL ' + item);
if (badIndex.length > 20) console.log('  …还有 ' + (badIndex.length - 20) + ' 个');
if (badIndex.length > 0) {
  console.log('  → 修法：用会写 LF 的编辑方式改文件（别用 PowerShell 的 Get-Content|Set-Content ✗）；' +
    '必要时 `git add --renormalize .`，或检查 .gitattributes 的 `eol=lf` 是否被覆盖');
}
if (crlfWorktree.length > 0) {
  console.log('  note 工作树非 LF（不影响发布内容，Windows 上常见）：' + crlfWorktree.length + ' 个，例：' +
    crlfWorktree.slice(0, 3).join('、'));
  console.log('  note 要本地也统一成 LF：`git checkout -- <文件>`（.gitattributes 的 eol=lf 会写出 LF ✓）');
}
console.log('check-line-endings: ' + checks + ' checks, ' + failures + ' failures');
process.exit(failures === 0 ? 0 : 1);
