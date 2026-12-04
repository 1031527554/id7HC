'use strict';

/**
 * 中文字模覆盖用例（2026-12-02 加；2026-12-04 扩到服务日志）。
 *
 * 为什么必须有：屏幕文字是我们用**自带点阵**画的（渲染器客户端没有文字 API ✓），而中文用的是
 * `src/cjk_font.js`（由 tools/app/gen-cjk-glyphs.py 从开源字体生成 ✓）。
 * 一旦有人往 `strings.zh.json` 里加了新字、或服务端加了新的中文日志却**忘了重跑生成器** ✗，
 * 运行时就只会在车上只画 `?` ✗ ⇒ 这条用例把那个坑钉在离车阶段 ✓。
 *
 * 用字有两类（清单见 `src/cjk_chars.json` ✓）：
 *   · `ui`   = `src/strings.zh.json` 的用字（状态提示）；
 *   · `logs` = `native/hicar7-recv/src/**\/*.{cpp,h}` 里**字符串字面量**的非 ASCII 字符（服务日志，
 *              注释不算 ✓）—— 日志浮层 `log_display.js` 逐字查这张表，缺字就画成 `?` ✗。
 *
 * 同时钉住两条渲染规则：① 每条文案都要**画得出来**（supports ✓）；② 每条文案是**纯中文一行**
 * （modeOf === 2 ✓）—— 混排 ASCII 与中文会因为两种字模高度不同而抛 ✓。
 */
var fs = require('fs');
var path = require('path');

var cjk = require('../src/cjk_font.js');
var ZH = require('../src/strings.zh.js');
var textDisplay = require('../src/text_display.js');

var JSON_PATH = path.join(__dirname, '..', 'src', 'strings.zh.json');
var CHARS_PATH = path.join(__dirname, '..', 'src', 'cjk_chars.json');

/** 按码位排序（与生成器/门禁同序 ✓）。 */
function byCodePoint(a, b) {
  return a.codePointAt(0) - b.codePointAt(0);
}

module.exports = function (t) {
  var raw = JSON.parse(fs.readFileSync(JSON_PATH, 'utf8'));
  var keys = Object.keys(raw).filter(function (key) {
    return key.charAt(0) !== '_';   // `_comment` 这类说明不算文案 ✓
  });
  t.ok(keys.length > 0, 'strings.zh.json 里有文案');

  /* ① 人改的 JSON 与应用用的 JS 必须一致 ✓（生成器负责同步 ✓） */
  keys.forEach(function (key) {
    t.eq(ZH[key], raw[key], 'strings.zh.js 与 .json 一致：' + key);
  });

  /* ② 每个非 ASCII 字都要有字模 ✓ */
  var missing = [];
  keys.forEach(function (key) {
    String(raw[key]).split('').forEach(function (ch) {
      if (ch.charCodeAt(0) > 0x7f && !cjk.glyphs[ch]) missing.push(ch + '（' + key + '）');
    });
  });
  t.eq(missing.length, 0, '全部用字都有字模（缺：' + missing.join('、') + '）');

  /* ②' 用字清单（ui + logs）：结构、排序、以及**每个字都有字模** ✓
     清单由 tools/app/gen-cjk-glyphs.py 生成，门禁 tools/app/check-cjk-coverage.js 会与
     JS 独立扫描器逐项对照；这里再从"应用侧"钉一遍，免得只靠一个脚本 ✓。 */
  var manifest = JSON.parse(fs.readFileSync(CHARS_PATH, 'utf8'));
  t.ok(Array.isArray(manifest.ui) && manifest.ui.length > 0, '清单 ui 是非空数组');
  t.ok(Array.isArray(manifest.logs) && manifest.logs.length > 0, '清单 logs 是非空数组');

  var uiDerived = [];
  keys.forEach(function (key) {
    String(raw[key]).split('').forEach(function (ch) {
      if (ch.charCodeAt(0) > 0x7f && uiDerived.indexOf(ch) < 0) uiDerived.push(ch);
    });
  });
  t.eq(manifest.ui, uiDerived.sort(byCodePoint), '清单 ui 与 strings.zh.json 的用字集合一致（按码位排序）');
  t.eq(manifest.logs.slice(), manifest.logs.slice().sort(byCodePoint), '清单 logs 按码位排序（确定性）');
  t.eq(manifest.total, manifest.ui.concat(manifest.logs).filter(function (ch, i, all) {
    return all.indexOf(ch) === i;
  }).length, '清单 total = ui ∪ logs 去重后的字数');

  /* 清单里 ui + logs 的**每一个字**都要有字模（少一个 → 屏幕上多一个 ? ✗） */
  var noGlyph = manifest.ui.concat(manifest.logs).filter(function (ch) {
    return !cjk.glyphs[ch];
  }).filter(function (ch, i, all) {
    return all.indexOf(ch) === i;
  });
  t.eq(noGlyph.length, 0, '清单里 ui + logs 的每个字都有字模（缺：' + noGlyph.join('') + '）');
  t.ok(cjk.cell === 16, '中文字模格子是 16×16');

  /* ③ 每条文案都画得出来，且是纯中文一行（不混排）✓ */
  keys.forEach(function (key) {
    t.eq(textDisplay.supports(raw[key]), true, '画得出来：' + key);
    t.eq(textDisplay.modeOf(raw[key]), 2, '纯中文一行（不混排）：' + key);
  });

  /* ④ 没有字模的字**如实抛** ✓（绝不画方框 ✗） */
  var threwUnknown = false;
  try {
    textDisplay.bitmap('龘');
  } catch (err) {
    threwUnknown = true;
  }
  t.eq(threwUnknown, true, '没有字模的字会抛（不画方框）');

  /* ⑤ ASCII 与中文混排会抛 ✓ */
  var threwMixed = false;
  try {
    textDisplay.bitmap('A中');
  } catch (err) {
    threwMixed = true;
  }
  t.eq(threwMixed, true, 'ASCII 与中文混排会抛');

  /* ⑥ 画出来的位图是确定的（同文同字节 ✓），且尺寸与非空都对 ✓ */
  var one = textDisplay.bitmap('未连接', { scale: 2, padding: 4 });
  var two = textDisplay.bitmap('未连接', { scale: 2, padding: 4 });
  t.eq(one.width, two.width, '同样文字同样宽度 ✓');
  t.eq(one.data.equals(two.data), true, '同样文字同样字节（确定 ✓）');
  t.ok(one.width > 0 && one.height > 0, '位图尺寸为正');
  var lit = 0;
  for (var i = 0; i < one.width * one.height; i++) {
    if (one.data[i * 4 + 3] === 255 && one.data[i * 4] === 255) lit += 1;
  }
  t.ok(lit > 0, '位图里真的画了像素（亮点 ' + lit + '）');
};
