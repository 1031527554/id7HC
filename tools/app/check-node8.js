#!/usr/bin/env node
'use strict';
/**
 * check-node8.js — 车机是 Node 8.16.2，这里闸住"新语法/新 API"。
 *
 *   node tools/app/check-node8.js            # 检查随包发布的 JS
 *
 * 做法：先把注释与字符串字面量剥掉（小状态机），再在**纯代码**里找禁用模式，
 * 因此不会把注释里写的 `?.` 当成违规。任何一处命中即退出码 1。
 *
 * 覆盖范围：apps/hicar7_app/{src,lib}/**\/*.js（随 app 包上车的那些）。
 * test/ 与 tools/ 不在车上跑，不检查。
 */
var fs = require('fs');
var path = require('path');

var ROOT = path.resolve(__dirname, '..', '..');
var TARGETS = [path.join(ROOT, 'apps', 'hicar7_app', 'src'), path.join(ROOT, 'apps', 'hicar7_app', 'lib')];

// Node 8.16 不支持 / 有风险（括号里是原因）
var FORBIDDEN = [
  [/\?\./, 'optional chaining (?.)'],
  [/\?\?/, 'nullish coalescing (??)'],
  [/\b\d[\d_]*_[\dA-Fa-f]/, 'numeric separator (1_000)'],
  [/\b\d+n\b/, 'BigInt literal (1n)'],
  [/catch\s*\{/, 'optional catch binding (catch {})'],
  [/\bObject\.fromEntries\b/, 'Object.fromEntries (Node 12)'],
  [/\bObject\.hasOwn\b/, 'Object.hasOwn (Node 16)'],
  [/\.matchAll\s*\(/, 'String.matchAll (Node 12)'],
  [/\.replaceAll\s*\(/, 'String.replaceAll (Node 15)'],
  [/\.flat(?:Map)?\s*\(/, 'Array.flat/flatMap (Node 11)'],
  [/\bPromise\.allSettled\b/, 'Promise.allSettled (Node 12.9)'],
  [/\bglobalThis\b/, 'globalThis (Node 12)'],
  [/\bstructuredClone\b/, 'structuredClone (Node 17)'],
  [/\.at\s*\(/, 'Array.prototype.at (Node 16.6)'],
  [/\bimport\s*\(/, 'dynamic import() (Node 9+)'],
  [/\bstatic\s+[A-Za-z_$][\w$]*\s*=/, 'class static field (Node 12)'],
  [/^\s*#[A-Za-z_$]/, 'private class field (#x, Node 12)']
];

/** 剥掉注释与字符串/模板字面量，保留换行以便报行号。 */
function stripCommentsAndStrings(src) {
  var out = '';
  var i = 0;
  var n = src.length;
  var state = 'code'; // code | line | block | squote | dquote | template
  while (i < n) {
    var c = src[i];
    var c2 = src[i + 1];
    if (state === 'code') {
      if (c === '/' && c2 === '/') {
        state = 'line';
        i += 2;
        continue;
      }
      if (c === '/' && c2 === '*') {
        state = 'block';
        i += 2;
        continue;
      }
      if (c === "'") {
        state = 'squote';
        out += ' ';
        i += 1;
        continue;
      }
      if (c === '"') {
        state = 'dquote';
        out += ' ';
        i += 1;
        continue;
      }
      if (c === '`') {
        state = 'template';
        out += ' ';
        i += 1;
        continue;
      }
      out += c;
      i += 1;
      continue;
    }
    if (state === 'line') {
      if (c === '\n') {
        state = 'code';
        out += '\n';
      }
      i += 1;
      continue;
    }
    if (state === 'block') {
      if (c === '*' && c2 === '/') {
        state = 'code';
        i += 2;
        continue;
      }
      if (c === '\n') out += '\n';
      i += 1;
      continue;
    }
    // 字符串状态：处理转义，遇到结束引号回 code
    if (c === '\\') {
      i += 2;
      continue;
    }
    if ((state === 'squote' && c === "'") || (state === 'dquote' && c === '"') || (state === 'template' && c === '`')) {
      state = 'code';
      i += 1;
      continue;
    }
    if (c === '\n') out += '\n';
    i += 1;
  }
  return out;
}

function listJs(dir) {
  var out = [];
  if (!fs.existsSync(dir)) return out;
  fs.readdirSync(dir).forEach(function (name) {
    var full = path.join(dir, name);
    if (fs.statSync(full).isDirectory()) {
      out = out.concat(listJs(full));
    } else if (/\.js$/.test(name)) {
      out.push(full);
    }
  });
  return out;
}

var files = [];
TARGETS.forEach(function (d) {
  files = files.concat(listJs(d));
});

var violations = [];
var checked = 0;
files.forEach(function (f) {
  checked += 1;
  var raw = fs.readFileSync(f, 'utf8');
  var code = stripCommentsAndStrings(raw);
  var lines = code.split('\n');
  lines.forEach(function (line, idx) {
    FORBIDDEN.forEach(function (rule) {
      if (rule[0].test(line)) {
        violations.push({
          file: path.relative(ROOT, f).replace(/\\/g, '/'),
          line: idx + 1,
          what: rule[1],
          text: (raw.split('\n')[idx] || '').trim().slice(0, 100)
        });
      }
    });
  });
});

console.log('checked ' + checked + ' shipped js file(s) under apps/hicar7_app/{src,lib}');
if (violations.length === 0) {
  console.log('node 8 compatibility: OK (0 violations)');
  process.exit(0);
}
violations.forEach(function (v) {
  console.error('VIOLATION ' + v.file + ':' + v.line + '  ' + v.what + '\n  ' + v.text);
});
console.error('\n' + violations.length + ' violation(s)');
process.exit(1);
