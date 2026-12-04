#!/usr/bin/env node
'use strict';
/**
 * check-cjk-coverage.js — 中文字模覆盖门禁（2026-12-04 加）。
 *
 * 为什么需要：日志浮层（`apps/hicar7_app/src/log_display.js`）逐字查 `src/cjk_font.js`，
 * **没有字模的字会被画成 `?`**（`glyphOf()` 的 `bad=true` 分支）。而服务端日志
 * （`native/hicar7-recv/src/**` 里的 `logf_out/logf_err/printf` 字面量）几乎全是中文 ——
 * 字模表只覆盖界面文案那 34 个字时，日志里的汉字**基本都是 `?`** ✗，等于浮层白做。
 *
 * 所以这里把"用字"钉住三件事：
 *   ① **两套独立抽取必须一致**：本脚本用 **JS 重写**一遍与
 *      `tools/app/gen-cjk-glyphs.py` 同规则的扫描器（**只收双引号字符串字面量、跳过 `//` 行注释与
 *      块注释、跳过字符字面量、处理 `\"` 转义**），抽出的 `logs` 字符集必须与清单
 *      `src/cjk_chars.json` 的 `logs` **逐项相同**。任一侧漂移（改规则、漏跳注释、漏加字）都 FAIL ✓。
 *      —— 两套实现互为对照，正是"独立"的意义：不会一起错 ✓。
 *   ② `src/cjk_font.js` 必须覆盖清单里 **ui + logs 的每一个字**（少一个字就是屏幕上多个 `?` ✗）。
 *   ③ 清单必须**按码位排序**（确定性；否则每次生成都产生无意义 diff ✗）。
 *
 * 跑法：node tools/app/check-cjk-coverage.js     （挂进 tools/build/preflight-release.sh 的 js_check ✓）
 * 输出末行是 `N checks, 0 failures` ✓。
 */
var fs = require('fs');
var path = require('path');

var ROOT = path.resolve(__dirname, '..', '..');
var APP = path.join(ROOT, 'apps', 'hicar7_app');
var NATIVE_SRC = path.join(ROOT, 'native', 'hicar7-recv', 'src');
var LITERAL_EXT = /\.(cpp|h)$/;
var MANIFEST_PATH = path.join(APP, 'src', 'cjk_chars.json');
var FONT_PATH = path.join(APP, 'src', 'cjk_font.js');
var PHRASES_PATH = path.join(APP, 'src', 'strings.zh.json');
var REF_SRC = 'tools/app/gen-cjk-glyphs.py';

var checks = 0;
var failures = 0;
function ok(name, condition, detail) {
  checks += 1;
  if (condition) {
    console.log('ok   ' + name);
  } else {
    failures += 1;
    console.log('FAIL ' + name + (detail === undefined || detail === '' ? '' : '  —— ' + detail));
  }
}

/* ------------------------------------------------------------------ 独立实现的扫描器
 * 与 tools/app/gen-cjk-glyphs.py 的 scan_string_literals() **同规则**（故意重写一遍 ✓）：
 *   · 只收**双引号字符串字面量**里的非 ASCII 码位（按码位遍历，代理对算一个字 ✓）；
 *   · `//` 行注释与块注释（`/*` 开头那种）整段跳过；
 *   · `'...'` 字符字面量跳过（本需求只要字符串字面量）；
 *   · 字符串内的 `\` 转义（含 `\"`、续行 `\`+换行）跳过；
 *   · 字符串/字符字面量里出现**裸换行** ⇒ 引号不平衡或用到了 raw string ⇒ 结果不可信，报错 ✗。
 */
function scanStringLiterals(text) {
  var out = [];
  var problems = [];
  var i = 0;
  var n = text.length;
  var state = 'code'; // code | line | block | string | char
  while (i < n) {
    var c = text.charAt(i);
    if (state === 'code') {
      if (c === '/' && i + 1 < n) {
        var next = text.charAt(i + 1);
        if (next === '/') { state = 'line'; i += 2; continue; }
        if (next === '*') { state = 'block'; i += 2; continue; }
      }
      if (c === '"') { state = 'string'; i += 1; continue; }
      if (c === "'") { state = 'char'; i += 1; continue; }
      i += 1;
      continue;
    }
    if (state === 'line') {
      if (c === '\n') state = 'code';
      i += 1;
      continue;
    }
    if (state === 'block') {
      if (c === '*' && text.charAt(i + 1) === '/') { state = 'code'; i += 2; continue; }
      i += 1;
      continue;
    }
    if (state === 'string') {
      if (c === '\\') { i += 2; continue; }
      if (c === '"') { state = 'code'; i += 1; continue; }
      if (c === '\n') { problems.push('字符串字面量跨行/引号不平衡'); state = 'code'; i += 1; continue; }
      var cp = text.codePointAt(i);
      if (cp > 0x7F) out.push(String.fromCodePoint(cp));
      i += (cp > 0xFFFF ? 2 : 1);
      continue;
    }
    // char literal
    if (c === '\\') { i += 2; continue; }
    if (c === "'") { state = 'code'; i += 1; continue; }
    if (c === '\n') { problems.push('字符字面量跨行/引号不平衡'); state = 'code'; i += 1; continue; }
    i += 1;
    continue;
  }
  if (state === 'string') problems.push('文件末尾字符串字面量没有闭合');
  else if (state === 'block') problems.push('文件末尾块注释没有闭合');
  else if (state === 'char') problems.push('文件末尾字符字面量没有闭合');
  return { chars: out, problems: problems };
}

function listNativeSources(dir, prefix) {
  var out = [];
  if (!fs.existsSync(dir)) return out;
  fs.readdirSync(dir).sort().forEach(function (name) {
    var full = path.join(dir, name);
    var rel = prefix ? prefix + '/' + name : name;
    if (fs.statSync(full).isDirectory()) {
      out = out.concat(listNativeSources(full, rel));
    } else if (LITERAL_EXT.test(name)) {
      out.push(rel);
    }
  });
  return out;
}

/** 按码位排序（与 Python 的 sorted(list_of_str) 同序 ✓）。 */
function byCodePoint(a, b) {
  var ca = a.codePointAt(0);
  var cb = b.codePointAt(0);
  return ca - cb;
}

function codePoints(str) {
  var out = [];
  for (var i = 0; i < str.length;) {
    var cp = str.codePointAt(i);
    out.push(String.fromCodePoint(cp));
    i += (cp > 0xFFFF ? 2 : 1);
  }
  return out;
}

function firstDiff(a, b) {
  var n = Math.min(a.length, b.length);
  for (var i = 0; i < n; i++) {
    if (a[i] !== b[i]) {
      return '第 ' + i + ' 项不同：清单 ' + a[i] + ' / 扫描 ' + b[i];
    }
  }
  if (a.length !== b.length) return '长度不同：清单 ' + a.length + ' / 扫描 ' + b.length;
  return '';
}

function showChars(list) {
  return list.slice(0, 60).join('') + (list.length > 60 ? ' …（共 ' + list.length + '）' : '');
}

/* ------------------------------------------------------------------ ① 独立抽取 logs */
var nativeFiles = listNativeSources(NATIVE_SRC, '');
ok('找到服务端源文件（native/hicar7-recv/src/**/*.{cpp,h}）', nativeFiles.length > 0,
  '扫到 ' + nativeFiles.length + ' 个');

var scanned = 0;
var scanProblems = [];
var logSet = {};
nativeFiles.forEach(function (rel) {
  var text = fs.readFileSync(path.join(NATIVE_SRC, rel), 'utf8');
  if (text.charCodeAt(0) === 0xFEFF) text = text.slice(1);
  var got = scanStringLiterals(text);
  got.problems.forEach(function (why) { scanProblems.push(rel + '：' + why); });
  got.chars.forEach(function (ch) { logSet[ch] = true; });
  scanned += 1;
});
ok('独立扫描器（JS 版）扫完了所有服务端源文件', scanned === nativeFiles.length,
  '扫了 ' + scanned + ' / ' + nativeFiles.length);
ok('服务端源码里没有"跨行字符串/引号不平衡"（扫描结果可信）', scanProblems.length === 0,
  scanProblems.slice(0, 5).join('；'));
var logsFromSource = Object.keys(logSet).sort(byCodePoint);
ok('独立扫描抽到了日志字面量用字（非空）', logsFromSource.length > 0,
  '抽到 ' + logsFromSource.length + ' 个字');

/* ------------------------------------------------------------------ ② 清单（ui/logs/total） */
var manifest = null;
var manifestError = '';
try {
  manifest = JSON.parse(fs.readFileSync(MANIFEST_PATH, 'utf8'));
} catch (err) {
  manifest = null;
  manifestError = err.message;
}
ok('用字清单存在且是 JSON（src/cjk_chars.json）', manifest !== null && typeof manifest === 'object',
  manifestError !== '' ? manifestError : String(MANIFEST_PATH));
if (manifest !== null) {
  ok('清单只有 ui / logs / total 三个键',
    Object.keys(manifest).sort().join(',') === 'logs,total,ui', Object.keys(manifest).join(','));
  ok('清单 ui / logs 都是数组', Array.isArray(manifest.ui) && Array.isArray(manifest.logs));
}

var ui = (manifest && Array.isArray(manifest.ui)) ? manifest.ui : [];
var logs = (manifest && Array.isArray(manifest.logs)) ? manifest.logs : [];

/* 清单条目：必须是单个码位 */
function badEntries(list) {
  return list.filter(function (item) {
    return typeof item !== 'string' || item.length === 0 || codePoints(item).length !== 1;
  });
}
ok('清单 ui 每一项都是单个字', badEntries(ui).length === 0, showChars(badEntries(ui)));
ok('清单 logs 每一项都是单个字', badEntries(logs).length === 0, showChars(badEntries(logs)));

/* 排序 + 去重（确定性） */
function isSorted(list) {
  for (var i = 1; i < list.length; i++) {
    if (byCodePoint(list[i - 1], list[i]) >= 0) return false;
  }
  return true;
}
function uniqueCount(list) {
  var map = {};
  list.forEach(function (c) { map[c] = true; });
  return Object.keys(map).length;
}
ok('清单 ui 按码位排序且无重复', isSorted(ui), '去重后 ' + uniqueCount(ui) + ' / ' + ui.length);
ok('清单 logs 按码位排序且无重复', isSorted(logs), '去重后 ' + uniqueCount(logs) + ' / ' + logs.length);

/* total = 并集大小 */
var unionMap = {};
ui.concat(logs).forEach(function (ch) { unionMap[ch] = true; });
var union = Object.keys(unionMap).sort(byCodePoint);
ok('清单 total = ui ∪ logs 去重后的字数', manifest !== null && manifest.total === union.length,
  'total=' + (manifest && manifest.total) + '，实际 ' + union.length);

/* ------------------------------------------------------------------ ③ 两套独立抽取必须一致 */
var logsDiff = firstDiff(logs, logsFromSource);
ok('清单 logs 与 JS 独立扫描**逐项一致**（' + REF_SRC + ' 的同规则实现）', logsDiff === '',
  logsDiff + (logsDiff ? '（清单 ' + logs.length + ' 字 / 扫描 ' + logsFromSource.length + ' 字）' : ''));

/* 界面用字：直接从 strings.zh.json 再抽一遍（同一份单一来源 ✓） */
var uiFromSource = [];
try {
  var phrases = JSON.parse(fs.readFileSync(PHRASES_PATH, 'utf8'));
  var uiMap = {};
  Object.keys(phrases).forEach(function (key) {
    if (key.charAt(0) === '_') return;
    codePoints(String(phrases[key])).forEach(function (ch) {
      if (ch.codePointAt(0) > 0x7F) uiMap[ch] = true;
    });
  });
  uiFromSource = Object.keys(uiMap).sort(byCodePoint);
  ok('清单 ui 与 strings.zh.json 的用字逐项一致', firstDiff(ui, uiFromSource) === '',
    firstDiff(ui, uiFromSource));
} catch (err) {
  ok('清单 ui 与 strings.zh.json 的用字逐项一致', false, '读不到 ' + PHRASES_PATH + '：' + err.message);
}

/* ------------------------------------------------------------------ ④ 字模覆盖 */
var cjk = null;
var cjkError = '';
try {
  cjk = require(FONT_PATH);
} catch (err) {
  cjk = null;
  cjkError = err.message;
}
ok('字模文件可 require（src/cjk_font.js）', cjk !== null && cjk.glyphs && typeof cjk.glyphs === 'object',
  cjkError !== '' ? cjkError : '');
ok('字模格子是 16（CELL）', cjk !== null && cjk.cell === 16, 'cell=' + (cjk && cjk.cell));

if (cjk !== null && cjk.glyphs) {
  var missing = union.filter(function (ch) { return !cjk.glyphs[ch]; });
  ok('cjk_font.js 覆盖清单里 ui + logs 的每一个字', missing.length === 0,
    '缺 ' + missing.length + ' 个：' + showChars(missing));

  var badGlyphs = [];
  Object.keys(cjk.glyphs).forEach(function (ch) {
    var rows = cjk.glyphs[ch];
    if (!Array.isArray(rows) || rows.length !== 16) { badGlyphs.push(ch + '(行数)'); return; }
    for (var r = 0; r < 16; r++) {
      if (typeof rows[r] !== 'number' || rows[r] < 0 || rows[r] > 0xFFFF || rows[r] !== Math.floor(rows[r])) {
        badGlyphs.push(ch + '(第' + r + '行)');
        return;
      }
    }
  });
  ok('每个字模都是 16 行 × 16 位（0..65535 整数）', badGlyphs.length === 0, showChars(badGlyphs));

  var extra = Object.keys(cjk.glyphs).filter(function (ch) { return !unionMap[ch]; });
  ok('字模表与清单一致（没有清单之外的多余字）', extra.length === 0, showChars(extra));

  ok('字模表非空', Object.keys(cjk.glyphs).length > 0, '');
}

/* ------------------------------------------------------------------ 结论 */
var fontBytes = fs.existsSync(FONT_PATH) ? fs.statSync(FONT_PATH).size : 0;
console.log('');
console.log('中文字模：' + union.length + ' 个（界面 ' + ui.length + ' + 服务日志字面量 ' + logs.length
  + '），扫描源文件 ' + scanned + ' 个，cjk_font.js ' + fontBytes + ' 字节');
console.log(checks + ' checks, ' + failures + ' failures');
process.exit(failures === 0 ? 0 : 1);
