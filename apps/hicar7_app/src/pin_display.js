/**
 * pin_display.js — 把配对连接码画成**预乘 RGBA 位图**，交给 mgu-render 的 pixmap/imageOp 显示。
 *
 * 为什么需要它：车机端必须把 6 位连接码显示给用户，手机才能配对。渲染器客户端只有
 * `pixmap()`/`pixels()`/`imageOp()`（**没有文字 API**），所以这里自带一套 3×5 点阵数字，
 * 按整数倍放大——不引入字体依赖，输出确定（同样的 code 永远得到同样的字节）。
 *
 * 约定（与 mgu_render_client.js 的 FORMATS.rgba 一致）：每像素 4 字节 R,G,B,A，
 * 行自上而下，**颜色已预乘 alpha**（这样半透明黑底不会把白字压暗）。
 * 车机上是 Node 8.16.2：无箭头函数以外的现代语法、不能用 ??/可选链/BigInt。
 */
'use strict';

var textDisplay = require('./text_display.js');

/* 连接码只用数字：字形与状态提示共用同一张点阵表（text_display.js），避免两份字体互相漂移。 */
var FONT = textDisplay.FONT;

var GLYPH_W = 3;
var GLYPH_H = 5;
var GLYPH_GAP = 1; /* 字形之间的间隔（点阵单位） */

/* 连接码：4..8 位数字（上游车机端显示 6 位，这里放宽一点但必须全是数字）。 */
var CODE_PATTERN = /^[0-9]{4,8}$/;

/**
 * 画一张连接码位图。
 * opts: { scale=6（整数倍）, padding=14（像素）, plateAlpha=180 }
 * 返回 { width, height, data } —— data 是 Buffer，长度 width*height*4，已预乘。
 */
function bitmap(code, opts) {
  var o = opts || {};
  var scale = o.scale === undefined ? 6 : o.scale;
  var padding = o.padding === undefined ? 14 : o.padding;
  var plateAlpha = o.plateAlpha === undefined ? 180 : o.plateAlpha;

  if (typeof code !== 'string' || !CODE_PATTERN.test(code)) {
    throw new Error('连接码必须是 4..8 位数字');
  }
  if (!(scale >= 1) || scale !== Math.floor(scale)) throw new Error('scale 必须是 ≥1 的整数');
  if (!(padding >= 0) || padding !== Math.floor(padding)) throw new Error('padding 必须是 ≥0 的整数');
  if (!(plateAlpha >= 0) || plateAlpha > 255) throw new Error('plateAlpha 必须在 0..255');

  var digits = code.split('');
  var glyphs = digits.length;
  var contentW = glyphs * GLYPH_W * scale + (glyphs - 1) * GLYPH_GAP * scale;
  var contentH = GLYPH_H * scale;
  var width = contentW + 2 * padding;
  var height = contentH + 2 * padding;

  var data = Buffer.alloc(width * height * 4, 0);
  /* 底板：半透明黑，预乘后 RGB 仍是 0（黑×alpha=0），A=plateAlpha */
  for (var i = 0; i < width * height; i++) {
    data[i * 4 + 3] = plateAlpha;
  }
  /* 白色数字，不透明（预乘后就是 255,255,255,255） */
  for (var g = 0; g < glyphs; g++) {
    var rows = FONT[digits[g]];
    if (!rows) throw new Error('不认识的数字：' + digits[g]);
    var originX = padding + g * (GLYPH_W + GLYPH_GAP) * scale;
    for (var row = 0; row < GLYPH_H; row++) {
      for (var col = 0; col < GLYPH_W; col++) {
        if (rows[row].charAt(col) !== '1') continue;
        for (var dy = 0; dy < scale; dy++) {
          for (var dx = 0; dx < scale; dx++) {
            var px = originX + col * scale + dx;
            var py = padding + row * scale + dy;
            var at = (py * width + px) * 4;
            data[at] = 255;
            data[at + 1] = 255;
            data[at + 2] = 255;
            data[at + 3] = 255;
          }
        }
      }
    }
  }
  return { width: width, height: height, data: data };
}

module.exports = {
  bitmap: bitmap,
  FONT: FONT,
  CODE_PATTERN: CODE_PATTERN,
  GLYPH_W: GLYPH_W,
  GLYPH_H: GLYPH_H
};
