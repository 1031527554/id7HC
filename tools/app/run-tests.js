#!/usr/bin/env node
'use strict';
/**
 * run-tests.js — 应用壳的离线测试与清单自检（不需要车机、不需要 oap-sdk）。
 *
 *   node tools/app/run-tests.js
 *
 * 做三件事：
 *   1. 跑 apps/hicar7_app/test/*.test.js（纯逻辑，注入式依赖）
 *   2. 校验 mgu-app.json 的 modules 列表与磁盘文件一致、入口在最前
 *   3. 校验 package.json 的 mguHmi 与 id 等关键字段
 */
var fs = require('fs');
var path = require('path');

var ROOT = path.resolve(__dirname, '..', '..');
var APP = path.join(ROOT, 'apps', 'hicar7_app');

var checks = 0;
var failures = 0;

function eq(actual, expected, what) {
  checks += 1;
  var a = JSON.stringify(actual);
  var b = JSON.stringify(expected);
  if (a !== b) {
    failures += 1;
    console.error('FAIL ' + what + '\n  got      ' + a + '\n  expected ' + b);
  }
}
function ok(v, what) {
  eq(!!v, true, what);
}
function throws(fn, what) {
  checks += 1;
  try {
    fn();
    failures += 1;
    console.error('FAIL ' + what + ': did not throw');
  } catch (e) {
    // expected
  }
}
var t = { eq: eq, ok: ok, throws: throws };

// ---------------------------------------------------------------- 单元测试
// 1) app.js 会 require oap-sdk（车机上由 donor bundle 提供）；离线用 test/stubs 下的替身。
process.env.NODE_PATH = path.join(__dirname, '..', '..', 'apps', 'hicar7_app', 'test', 'stubs') +
  (process.env.NODE_PATH ? path.delimiter + process.env.NODE_PATH : '');
require('module').Module._initPaths();

// 2) 模拟 **OAP 链接器的扁平命名空间**：它给模块分配的 id 是 './' + basename(文件)，
//    所以 src/x.js 里的 `require('./y.js')` 可以解析到 lib/y.js（上游的 mgu_render_client.js 就是这么用的）。
//    离线 Node 没有这条规则，不模拟就会在 require 时 ENOENT —— 而"改成 ../lib/..."会让车机构建失败
//    （tools/build/app-link-dryrun.js 会抓到），所以这条 shim 是必须的。
const Module = require('module');
const APP_SRC = path.join(__dirname, '..', '..', 'apps', 'hicar7_app', 'src');
const APP_LIB = path.join(__dirname, '..', '..', 'apps', 'hicar7_app', 'lib');
const realResolve = Module._resolveFilename;
Module._resolveFilename = function (request, parent, isMain, options) {
  try {
    return realResolve.call(this, request, parent, isMain, options);
  } catch (err) {
    const flat = /^\.\/[^/]+\.js$/.test(request) && parent && parent.filename &&
      parent.filename.indexOf(APP_SRC) === 0;
    if (!flat) throw err;
    const candidate = path.join(APP_LIB, request.slice(2));
    if (fs.existsSync(candidate)) return candidate;
    throw err;
  }
};

var testDir = path.join(APP, 'test');
var files = fs.readdirSync(testDir).filter(function (f) {
  return /\.test\.js$/.test(f);
}).sort();
eq(files.length > 0, true, 'test files found');
files.forEach(function (f) {
  var run = require(path.join(testDir, f));
  var before = failures;
  run(t);
  console.log((failures === before ? 'ok   ' : 'FAIL ') + 'apps/hicar7_app/test/' + f);
});

// ------------------------------------------------------------ 清单与文件一致
var mguApp = JSON.parse(fs.readFileSync(path.join(APP, 'mgu-app.json'), 'utf8'));
var pkg = JSON.parse(fs.readFileSync(path.join(APP, 'package', 'package.json'), 'utf8'));

eq(mguApp.schema, 1, 'mgu-app.json schema is 1');
eq(mguApp.id, pkg.name, 'mgu-app id matches package name');
eq(mguApp.version, pkg.version, 'mgu-app version matches package version');
eq(mguApp.tree, 'package', 'tree is package');
eq(pkg.mguHmi, ['ID7'], 'package mguHmi is ID7');
eq(pkg.main, 'javascript/app.js', 'package main is the linker entry');

// 磁盘上的自家 JS（不含 node_modules）都必须在 modules 里
function listJs(dir, prefix) {
  var out = [];
  fs.readdirSync(dir).forEach(function (name) {
    var full = path.join(dir, name);
    var rel = prefix ? prefix + '/' + name : name;
    var st = fs.statSync(full);
    if (st.isDirectory()) {
      out = out.concat(listJs(full, rel));
    } else if (/\.js$/.test(name)) {
      out.push(rel);
    }
  });
  return out;
}
var onDisk = listJs(path.join(APP, 'src'), 'src').concat(listJs(path.join(APP, 'lib'), 'lib')).sort();
var listed = mguApp.modules.slice().sort();
eq(listed, onDisk, 'mgu-app modules list covers every js file on disk');
eq(mguApp.modules[0], 'src/app.js', 'the entry module is first');

// 每个 modules 条目都存在
mguApp.modules.forEach(function (m) {
  ok(fs.existsSync(path.join(APP, m)), 'module exists: ' + m);
});

// 入口点声明（rhmiData）与 app 名一致
var appJson = JSON.parse(fs.readFileSync(path.join(APP, 'package', 'rhmiData', 'application.json'), 'utf8'));
eq(appJson.application.name, pkg.name, 'rhmiData application name matches package name');
ok(appJson.application.entryPoints.length >= 1, 'at least one entry point');
eq(appJson.application.uiDescriptions[0].hmi, ['ID7'], 'rhmiData targets ID7');

console.log('\n' + checks + ' checks, ' + failures + ' failures');
process.exit(failures === 0 ? 0 : 1);
