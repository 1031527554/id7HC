'use strict';

/**
 * text_display.js 的测试：字形覆盖、尺寸与字节数、预乘不变式、确定性，以及"画不出的字符直接抛"。
 */
var textDisplay = require('../src/text_display.js');

module.exports = function (t) {
  /* 状态提示用到的文案必须都能画（不然车上会抛） */
  var phrases = [
    'NOT CONNECTED', 'CONNECTING', 'CONNECTED', 'RECEIVER NOT RUNNING', 'STOPPED',
    'PIN', 'ENTER THIS CODE ON YOUR PHONE', '123456', 'A-Z: 0/9?', '!+.'
  ];
  var allRenderable = phrases.every(function (p) {
    return textDisplay.supports(p);
  });
  t.ok(allRenderable, '所有状态文案都能画');
  /* 2026-12-04：字模表从 34 个字扩到覆盖服务日志字面量（621 个字）⇒ `中文` 现在**画得出来** ✓，
     所以"画不出"的样本要换成**字模表里确实没有**的字（`龘` 没在界面文案或服务端日志字面量里出现）。 */
  t.ok(textDisplay.supports('中'), '字模表里的中文 supports() 返回 true');
  t.ok(!textDisplay.supports('龘'), '没有字模的字符 supports() 返回 false');

  /* scale=4, padding=10 时：'AB' = 2*3*4 + 1*4 = 28 宽、5*4 = 20 高 */
  var bmp = textDisplay.bitmap('AB', { scale: 4, padding: 10 });
  t.eq(bmp.width, 28 + 20, '宽度 = 内容 + 2×padding');
  t.eq(bmp.height, 20 + 20, '高度 = 内容 + 2×padding');
  t.eq(bmp.data.length, bmp.width * bmp.height * 4, '数据长度 = w×h×4（RGBA）');

  /* 预乘不变式 + 底板/文字两类像素都存在 */
  var premultiplied = true;
  var sawPlate = false;
  var sawText = false;
  for (var i = 0; i < bmp.width * bmp.height; i++) {
    var at = i * 4;
    if (bmp.data[at] > bmp.data[at + 3] || bmp.data[at + 1] > bmp.data[at + 3] ||
        bmp.data[at + 2] > bmp.data[at + 3]) {
      premultiplied = false;
    }
    if (bmp.data[at + 3] === 170 && bmp.data[at] === 0) sawPlate = true;
    if (bmp.data[at + 3] === 255 && bmp.data[at] === 255) sawText = true;
  }
  t.ok(premultiplied, '每个像素都满足 R,G,B ≤ A（预乘）');
  t.ok(sawPlate, '有半透明底板（A=170）');
  t.ok(sawText, '有白色文字像素');

  /* 默认把文字转大写：小写与大写结果一致；supports 也对大小写不敏感 */
  var lower = textDisplay.bitmap('abc');
  var upper = textDisplay.bitmap('ABC');
  t.ok(lower.data.equals(upper.data) && lower.width === upper.width, '默认转大写');
  t.ok(textDisplay.supports('abc'), 'supports 对大小写不敏感（默认会转大写）');
  t.throws(function () {
    textDisplay.bitmap('abc', { uppercase: false });
  }, '关掉 uppercase 后小写画不出（点阵只有大写）');

  /* 确定性 + 不同文字不同图 */
  t.ok(textDisplay.bitmap('CONNECTED').data.equals(textDisplay.bitmap('CONNECTED').data), '同样文字得到同样字节');
  t.ok(!textDisplay.bitmap('CONNECTED').data.equals(textDisplay.bitmap('STOPPED').data), '不同文字画出的图不同');

  /* 非法输入 */
  t.throws(function () { textDisplay.bitmap(''); }, '空文字被拒');
  t.throws(function () { textDisplay.bitmap('龘'); }, '画不出的字符被拒（字模表里没有这个字）');
  t.throws(function () { textDisplay.bitmap('OK', { scale: 0 }); }, 'scale=0 被拒');
  t.throws(function () { textDisplay.bitmap('OK', { padding: -1 }); }, 'padding 负数被拒');
  t.throws(function () { textDisplay.bitmap('OK', { plateAlpha: 300 }); }, 'plateAlpha 越界被拒');

  /* 连接码字形与 pin_display 共用同一张表（避免两份字体漂移） */
  var pin = require('../src/pin_display.js');
  t.eq(pin.FONT, textDisplay.FONT, 'pin_display 与 text_display 共用同一张点阵表');
};
