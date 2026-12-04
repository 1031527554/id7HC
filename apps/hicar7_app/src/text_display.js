/**
 * text_display.js — 把一小段文字（状态提示等）画成**预乘 RGBA 位图**，交给渲染器的 pixmap/imageOp。
 *
 * 与 pin_display.js 同样的理由：渲染器客户端**没有文字 API**，所以自带一套 3×5 点阵。
 * 这里覆盖 A–Z / 0–9 / 空格与几个标点，够画 "NOT CONNECTED"、"RECEIVER NOT RUNNING" 这类提示。
 *
 * 约定（与 mgu_render_client.js 的 FORMATS.rgba 一致）：每像素 R,G,B,A，行自上而下，
 * **颜色已预乘 alpha**。输出确定：同样的文字永远得到同样的字节。
 * 车机上是 Node 8.16.2：不用 ??、可选链、BigInt、catch 无绑定。
 */
'use strict';

/* 中文点阵（16×16，由 tools/app/gen-cjk-glyphs.py 从**开源字体**生成 ✓）。
   2026-12-02 之前这里只有 3×5 的 ASCII 字模 ✗ ⇒ 界面文案被迫全用英文 ✗；现在默认简体中文 ✓。 */
var cjk = require('./cjk_font.js');

/* 3×5 点阵（'1' = 亮点）。 */
var FONT = {
  A: ['111', '101', '111', '101', '101'],
  B: ['110', '101', '110', '101', '110'],
  C: ['111', '100', '100', '100', '111'],
  D: ['110', '101', '101', '101', '110'],
  E: ['111', '100', '111', '100', '111'],
  F: ['111', '100', '111', '100', '100'],
  G: ['111', '100', '101', '101', '111'],
  H: ['101', '101', '111', '101', '101'],
  I: ['111', '010', '010', '010', '111'],
  J: ['001', '001', '001', '101', '111'],
  K: ['101', '101', '110', '101', '101'],
  L: ['100', '100', '100', '100', '111'],
  M: ['101', '111', '111', '101', '101'],
  N: ['101', '111', '101', '101', '101'],
  O: ['111', '101', '101', '101', '111'],
  P: ['111', '101', '111', '100', '100'],
  Q: ['111', '101', '101', '111', '001'],
  R: ['111', '101', '111', '110', '101'],
  S: ['111', '100', '111', '001', '111'],
  T: ['111', '010', '010', '010', '010'],
  U: ['101', '101', '101', '101', '111'],
  V: ['101', '101', '101', '101', '010'],
  W: ['101', '101', '111', '111', '101'],
  X: ['101', '101', '010', '101', '101'],
  Y: ['101', '101', '010', '010', '010'],
  Z: ['111', '001', '010', '100', '111'],
  '0': ['111', '101', '101', '101', '111'],
  '1': ['010', '110', '010', '010', '111'],
  '2': ['111', '001', '111', '100', '111'],
  '3': ['111', '001', '111', '001', '111'],
  '4': ['101', '101', '111', '001', '001'],
  '5': ['111', '100', '111', '001', '111'],
  '6': ['111', '100', '111', '101', '111'],
  '7': ['111', '001', '001', '010', '010'],
  '8': ['111', '101', '111', '101', '111'],
  '9': ['111', '101', '111', '001', '111'],
  ' ': ['000', '000', '000', '000', '000'],
  '.': ['000', '000', '000', '000', '010'],
  ':': ['000', '010', '000', '010', '000'],
  '-': ['000', '000', '111', '000', '000'],
  '/': ['001', '001', '010', '100', '100'],
  '?': ['111', '001', '011', '000', '010'],
  '!': ['010', '010', '010', '000', '010'],
  '+': ['000', '010', '111', '010', '000']
};

var GLYPH_W = 3;
var GLYPH_H = 5;
var GLYPH_GAP = 1;

/* 中文格子 16×16（来自 cjk_font.js ✓）。两套字模**高度不同** ⇒ 同一行混排会很难看 ✗，
   所以这里干脆禁止混排：一行要么全 ASCII（3×5）、要么全中文（16×16）✓。 */
var CJK_CELL = cjk.cell;
var CJK_GAP = 1;

/** 一行文字的"模式"：1=全 ASCII、2=全中文（且字字有模）、3=混排或含无模字符（画不了）。 */
function modeOf(text) {
  var hasAscii = false;
  var hasCjk = false;
  for (var i = 0; i < text.length; i++) {
    var ch = text.charAt(i);
    if (FONT[ch]) {
      hasAscii = true;
    } else if (cjk.glyphs[ch]) {
      hasCjk = true;
    } else {
      return 3;   // 没有字模：如实报"画不了" ✓（绝不画方框 ✗）
    }
  }
  if (hasAscii && hasCjk) return 3;
  if (hasCjk) return 2;
  return 1;
}

/** 这段文字能画吗（不支持的字符会让 bitmap 抛错；界面可以先问一下再决定显示什么）。 */
function supports(text) {
  var upper = String(text).toUpperCase();
  if (modeOf(upper) === 3) return false;   // 混排 / 缺字模：画不了 ✓
  for (var i = 0; i < upper.length; i++) {
    if (!FONT[upper.charAt(i)] && !cjk.glyphs[upper.charAt(i)]) return false;
  }
  return true;
}

/**
 * 画一段文字。
 * opts: { scale=4, padding=10, plateAlpha=170, uppercase=true }
 * 返回 { width, height, data }（data 为 Buffer，已预乘）。
 */
function bitmap(text, opts) {
  var o = opts || {};
  var scale = o.scale === undefined ? 4 : o.scale;
  var padding = o.padding === undefined ? 10 : o.padding;
  var plateAlpha = o.plateAlpha === undefined ? 170 : o.plateAlpha;
  var upper = o.uppercase === false ? String(text) : String(text).toUpperCase();

  if (typeof text !== 'string' || text.length === 0) throw new Error('文字不能为空');
  if (!(scale >= 1) || scale !== Math.floor(scale)) throw new Error('scale 必须是 ≥1 的整数');
  if (!(padding >= 0) || padding !== Math.floor(padding)) throw new Error('padding 必须是 ≥0 的整数');
  if (!(plateAlpha >= 0) || plateAlpha > 255) throw new Error('plateAlpha 必须在 0..255');

  var glyphs = upper.length;
  if (modeOf(upper) === 2) {
    return cjkBitmap(upper, scale, padding, plateAlpha);   // 全中文走 16×16 那条 ✓
  }
  if (modeOf(upper) === 3) throw new Error('同一行不能混排 ASCII 与中文，或含无字模字符：' + upper);
  var contentW = glyphs * GLYPH_W * scale + (glyphs - 1) * GLYPH_GAP * scale;
  var contentH = GLYPH_H * scale;
  var width = contentW + 2 * padding;
  var height = contentH + 2 * padding;

  var data = Buffer.alloc(width * height * 4, 0);
  for (var i = 0; i < width * height; i++) data[i * 4 + 3] = plateAlpha; // 半透明黑底（预乘仍为 0）

  for (var g = 0; g < glyphs; g++) {
    var rows = FONT[upper.charAt(g)];
    if (!rows) throw new Error('画不出的字符：' + upper.charAt(g));
    var originX = padding + g * (GLYPH_W + GLYPH_GAP) * scale;
    for (var row = 0; row < GLYPH_H; row++) {
      for (var col = 0; col < GLYPH_W; col++) {
        if (rows[row].charAt(col) !== '1') continue;
        for (var dy = 0; dy < scale; dy++) {
          for (var dx = 0; dx < scale; dx++) {
            var at = ((padding + row * scale + dy) * width + originX + col * scale + dx) * 4;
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

/** 全中文一行：每个字 16×16，按 scale 放大，字间 1 格；底衬与 ASCII 路径一致 ✓。 */
function cjkBitmap(text, scale, padding, plateAlpha) {
  var count = text.length;
  var contentW = count * CJK_CELL * scale + (count - 1) * CJK_GAP * scale;
  var width = contentW + 2 * padding;
  var height = CJK_CELL * scale + 2 * padding;
  var data = Buffer.alloc(width * height * 4, 0);
  for (var i = 0; i < width * height; i++) data[i * 4 + 3] = plateAlpha;
  for (var g = 0; g < count; g++) {
    var rows = cjk.glyphs[text.charAt(g)];
    if (!rows) throw new Error('画不出的字符：' + text.charAt(g));
    var originX = padding + g * (CJK_CELL + CJK_GAP) * scale;
    for (var row = 0; row < CJK_CELL; row++) {
      for (var col = 0; col < CJK_CELL; col++) {
        if (((rows[row] >> (CJK_CELL - 1 - col)) & 1) === 0) continue;
        for (var dy = 0; dy < scale; dy++) {
          for (var dx = 0; dx < scale; dx++) {
            var at = ((padding + row * scale + dy) * width + originX + col * scale + dx) * 4;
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
  supports: supports,
  modeOf: modeOf,
  CJK_CELL: CJK_CELL,
  FONT: FONT,
  GLYPH_W: GLYPH_W,
  GLYPH_H: GLYPH_H,
  GLYPH_GAP: GLYPH_GAP
};
