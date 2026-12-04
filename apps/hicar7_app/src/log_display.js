/**
 * log_display.js — 把**多行、中英混排**的日志画成预乘 RGBA 位图，交给渲染器的 pixmap/imageOp。
 *
 * 为什么不能直接用 text_display.bitmap()：那个函数按**整行一种字模**排版（整行全 ASCII 3×5 或
 * 整行全中文 16×16），混排或含无字模字符会**直接抛**（见 src/text_display.js 的 modeOf）。
 * 日志行天生中英混排，所以这里**逐字**排版：ASCII 走 3×5 字模放大 3 倍（9×15），中文走
 * 16×16 字模，两者高度接近；逐字切换而不是整行切换，于是混排也不会抛。
 *
 * 硬要求：
 *   · 折行按**像素宽度**（不是按字符数）；`rows` 行放不下就丢**最旧**的行并置 truncated。
 *   · 没有字模的字符（控制字符、生僻中文、emoji 的两半、非法 UTF-8 解出来的 U+FFFD）一律画成
 *     `?` 并累加 droppedChars —— **任何输入都不抛**（undefined、超长行、\0、半个 emoji 都一样）。
 *   · 输出**确定**：同样输入永远同样字节（只用整数运算，不取时间、不用随机）。
 *   · 行序：lines 按时间顺序给（最近的在最后），底部就是最新的一行。
 *
 * 车机上是 Node 8.16.2：不能用可选链、??、BigInt、catch 无绑定 等。
 */
'use strict';

var textDisplay = require('./text_display.js');
var cjk = require('./cjk_font.js');

var FONT = textDisplay.FONT;      /* 3×5 ASCII 字模（与状态提示、连接码**共用同一张表**） */
var ASCII_GLYPH_W = 3;
var ASCII_GLYPH_H = 5;
var CJK_CELL = cjk.cell;          /* 16×16 中文格子 */

var ASCII_SCALE = 3;              /* ASCII 放大 3 倍 ⇒ 9×15，与中文 16×16 高度接近 */
var CHAR_GAP = 1;                 /* 字间距（像素，随 scale 放大）*/
var LINE_GAP = 1;                 /* 行间距（同上）*/
var PAD = 4;                      /* 内边距 */

/* 底板：深色半透明。预乘后黑色仍是 0（0×α=0），所以只写 A 通道。 */
var BG_ALPHA = 235;

/* X_PIXMAP 的 w,h 上限是 2048（lib/mgu_render_client.js 的 pixmap() → u32 id,w,h）。 */
var MAX_SIDE = 2048;
var DEFAULT_WIDTH = 640;
var DEFAULT_ROWS = 8;
var MAX_SCALE = 4;

/* 表头标记：软件现在是测试阶段，浮层表头带 BETA。 */
var BETA = 'BETA LOG';

/** 取整数；非有限/非整数用 fallback，越界夹到 [lo, hi]。 */
function whole(value, fallback, lo, hi) {
  var n = Number(value);
  if (!isFinite(n) || n !== Math.floor(n)) n = fallback;
  if (n < lo) n = lo;
  if (n > hi) n = hi;
  return n;
}

/**
 * 版式度量：所有尺寸都是整数像素。scale 是整数倍率（默认 1）。
 * 正文行高 = max(ASCII 高, 中文格子) = 16×scale；行距 pitch = 行高 + 1×scale。
 * 调用方拿 pitch 算"一屏放几行"，拿 maxRows 守住 X_PIXMAP 的 2048 上限。
 */
function metrics(scale) {
  var s = whole(scale, 1, 1, MAX_SCALE);
  var asciiScale = ASCII_SCALE * s;
  var lineH = Math.max(ASCII_GLYPH_H * asciiScale, CJK_CELL * s);
  var pitch = lineH + LINE_GAP * s;
  return {
    scale: s,
    asciiScale: asciiScale,
    asciiW: ASCII_GLYPH_W * asciiScale,
    asciiH: ASCII_GLYPH_H * asciiScale,
    cjk: CJK_CELL * s,
    gap: CHAR_GAP * s,
    lineH: lineH,
    lineGap: LINE_GAP * s,
    pitch: pitch,
    pad: PAD * s,
    /* 一屏最多多少正文行（表头另占一行），受 2048 上限约束 */
    maxRows: Math.max(1, Math.floor((MAX_SIDE - 2 * PAD * s - pitch) / pitch))
  };
}

/**
 * 取一个字符的字模。**永远有返回值**：没有字模就用 `?`（bad=true），绝不抛。
 * ASCII 小写按大写画（FONT 只有 A–Z；日志里的 letters 保持可读）。
 */
function glyphOf(ch, m) {
  var up = ch.toUpperCase();
  var rows = FONT[up];
  if (rows) {
    return {
      kind: 'a', rows: rows, gw: ASCII_GLYPH_W, gh: ASCII_GLYPH_H, scale: m.asciiScale,
      w: m.asciiW, h: m.asciiH, y: Math.floor((m.lineH - m.asciiH) / 2), bad: false
    };
  }
  var bits = cjk.glyphs[ch];
  if (bits) {
    return {
      kind: 'c', rows: bits, gw: CJK_CELL, gh: CJK_CELL, scale: m.scale,
      w: m.cjk, h: m.cjk, y: Math.floor((m.lineH - m.cjk) / 2), bad: false
    };
  }
  return {
    kind: 'a', rows: FONT['?'], gw: ASCII_GLYPH_W, gh: ASCII_GLYPH_H, scale: m.asciiScale,
    w: m.asciiW, h: m.asciiH, y: Math.floor((m.lineH - m.asciiH) / 2), bad: true
  };
}

/** 点阵第 row 行第 col 列是不是亮点。ASCII 是字符串行（最高位在左），中文是 16 位整数。 */
function lit(g, row, col) {
  if (g.kind === 'c') return ((g.rows[row] >> (CJK_CELL - 1 - col)) & 1) === 1;
  return g.rows[row].charAt(col) === '1';
}

/** 任何值 → 文本：非字符串转 String（转不了就空串）。绝不抛。 */
function toText(value) {
  if (typeof value === 'string') return value;
  if (value === undefined || value === null) return '';
  try {
    return String(value);
  } catch (e) {
    return '';
  }
}

/** 表头：opts.header 是表头后缀；已经带 BETA 的整串也直接认（两种写法都行）。 */
function headerText(o) {
  var h = typeof o.header === 'string' ? o.header.replace(/^\s+/, '').replace(/\s+$/, '') : '';
  if (!h) return BETA;
  if (/BETA/i.test(h)) return h;
  return BETA + ' ' + h;
}

/**
 * 一行文本按**像素宽度**折行；每行是 [{ x, g }]（x 是该行内的像素起点）。
 * 空串也占一行（保留日志里的空行）。单个字符比整行还宽时照样放（否则会死循环）。
 */
function wrapLine(text, m, contentW) {
  var out = [];
  var row = [];
  var x = 0;
  for (var i = 0; i < text.length; i++) {
    var g = glyphOf(text.charAt(i), m);
    if (row.length) x += m.gap;              /* 字间距加在两个字**之间** */
    if (row.length && x + g.w > contentW) {
      out.push(row);                         /* 放不下：折行（按像素，不按字符数）*/
      row = [];
      x = 0;
    }
    row.push({ x: x, g: g });
    x += g.w;
  }
  if (row.length || !out.length) out.push(row);
  return out;
}

/** 把一个字模按整数倍画进 data（越界像素直接跳过，绝不写出去）。 */
function drawGlyph(data, width, height, g, x0, y0) {
  for (var row = 0; row < g.gh; row++) {
    for (var col = 0; col < g.gw; col++) {
      if (!lit(g, row, col)) continue;
      for (var dy = 0; dy < g.scale; dy++) {
        var py = y0 + row * g.scale + dy;
        if (py < 0 || py >= height) continue;
        for (var dx = 0; dx < g.scale; dx++) {
          var px = x0 + col * g.scale + dx;
          if (px < 0 || px >= width) continue;
          var at = (py * width + px) * 4;
          data[at] = 255;         /* 白色文字：预乘后就是 255,255,255,255 */
          data[at + 1] = 255;
          data[at + 2] = 255;
          data[at + 3] = 255;
        }
      }
    }
  }
}

/** 画一行的所有字（baseY 是该行行顶）。 */
function drawRow(data, width, height, cells, baseX, baseY) {
  for (var i = 0; i < cells.length; i++) {
    var g = cells[i].g;
    drawGlyph(data, width, height, g, baseX + cells[i].x, baseY + g.y);
  }
}

/**
 * 画一块日志浮层。
 *
 * lines：字符串数组（按时间顺序，最近的在最后）。非数组/非字符串条目都被安全处理。
 * opts：{ width=640, rows=8, header='', scale=1 }
 *   width  位图像素宽（≤2048，X_PIXMAP 上限）
 *   rows   正文最多画几行（表头另占一行）
 *   header 表头后缀（例：'12/256' ⇒ 画成 "BETA LOG 12/256"）
 *   scale  整数倍率（默认 1；ASCII 再乘 3）
 *
 * 返回 { width, height, data, shown, total, truncated, droppedChars }：
 *   width/height 位图尺寸，data 预乘 RGBA 的 Buffer（w×h×4）
 *   total      输入行数
 *   shown      真正画出来的行数（一行可能在屏幕上折成多行；折过的仍算一行）
 *   truncated  有条目被丢掉（丢了最旧的）
 *   droppedChars 画到屏幕上的字符里，被 `?` 顶替的个数
 */
function renderLines(lines, opts) {
  var o = opts || {};
  var m = metrics(o.scale);
  var width = whole(o.width, DEFAULT_WIDTH, 8, MAX_SIDE);
  var contentW = width - 2 * m.pad;
  if (contentW < 1) contentW = 1;
  var rows = whole(o.rows, DEFAULT_ROWS, 1, m.maxRows);

  var headerRow = wrapLine(headerText(o), m, contentW)[0];   /* 表头只占一行，超宽就截掉 */

  var input = Array.isArray(lines) ? lines : [];
  var wrapped = [];        /* [{ line: 输入行号, cells: [...] }]，一行可能折成多行 */
  var i;
  var p;
  for (i = 0; i < input.length; i++) {
    var parts = wrapLine(toText(input[i]), m, contentW);
    for (p = 0; p < parts.length; p++) wrapped.push({ line: i, cells: parts[p] });
  }

  /* 正文放不下：丢**最旧**的（lines 的时间顺序是"最近的在最后"）。 */
  var truncated = false;
  if (wrapped.length > rows) {
    wrapped = wrapped.slice(wrapped.length - rows);
    truncated = true;
  }

  var totalRows = 1 + wrapped.length;                              /* 表头 + 正文 */
  var height = 2 * m.pad + totalRows * m.pitch - m.lineGap;

  var data = Buffer.alloc(width * height * 4, 0);
  for (i = 0; i < width * height; i++) data[i * 4 + 3] = BG_ALPHA;  /* 半透明黑底（预乘） */

  drawRow(data, width, height, headerRow, m.pad, m.pad);
  for (i = 0; i < wrapped.length; i++) {
    drawRow(data, width, height, wrapped[i].cells, m.pad, m.pad + m.pitch * (i + 1));
  }

  /* shown：屏幕上出现过的输入行数（同一行折成多行只算一次）。 */
  var seen = {};
  var shown = 0;
  var droppedChars = 0;
  for (i = 0; i < wrapped.length; i++) {
    if (!Object.prototype.hasOwnProperty.call(seen, wrapped[i].line)) {
      seen[wrapped[i].line] = true;
      shown += 1;
    }
    var cells = wrapped[i].cells;
    for (var c = 0; c < cells.length; c++) {
      if (cells[c].g.bad) droppedChars += 1;
    }
  }

  return {
    width: width,
    height: height,
    data: data,
    shown: shown,
    total: input.length,
    truncated: truncated,
    droppedChars: droppedChars
  };
}

module.exports = {
  renderLines: renderLines,
  metrics: metrics,
  BG_ALPHA: BG_ALPHA,
  BETA: BETA,
  MAX_SIDE: MAX_SIDE
};
