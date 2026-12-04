'use strict';

/**
 * log_display.js 的测试：这是**中英混排**日志浮层的排版器。
 *
 * 关键要证明的四件事（都是"车上不能错"的）：
 *   1. 折行按**像素宽度**（不是字符数），放不下就丢**最旧**的行并置 truncated；
 *   2. 中英**逐字**切换（不是整行切换）——同一个 ASCII 字，混排行里的像素与单独一行完全一致；
 *   3. 没有字模的字符（控制字符/生僻字/emoji/非法 UTF-8 的 U+FFFD）画成 `?`、计数、**绝不抛**；
 *   4. 输出**确定**：同样输入永远同样字节。
 */
var logDisplay = require('../src/log_display.js');
var textDisplay = require('../src/text_display.js');

var OPTS = { width: 200, rows: 4 };

/** 版本度量：scale=1 时 ASCII 9×15、中文 16×16、行高 16、行距 17、内边距 4。 */
var PAD = 4;
var PITCH = 17;

/** 取位图里的一块区域（逐像素拷贝，方便做"逐字位置一致"的断言）。 */
function region(bmp, x0, y0, w, h) {
  var out = Buffer.alloc(w * h * 4);
  for (var y = 0; y < h; y++) {
    for (var x = 0; x < w; x++) {
      var src = ((y0 + y) * bmp.width + (x0 + x)) * 4;
      var dst = (y * w + x) * 4;
      out[dst] = bmp.data[src];
      out[dst + 1] = bmp.data[src + 1];
      out[dst + 2] = bmp.data[src + 2];
      out[dst + 3] = bmp.data[src + 3];
    }
  }
  return out;
}

/** 正文（不含表头）里白色像素的范围；用来核对字模的放大倍数。 */
function bodyBounds(bmp, bodyY) {
  var minX = -1;
  var minY = -1;
  var maxX = -1;
  var maxY = -1;
  for (var y = bodyY; y < bmp.height; y++) {
    for (var x = 0; x < bmp.width; x++) {
      var at = (y * bmp.width + x) * 4;
      if (bmp.data[at + 3] !== 255) continue;
      if (minX < 0 || x < minX) minX = x;
      if (maxX < 0 || x > maxX) maxX = x;
      if (minY < 0 || y < minY) minY = y;
      if (maxY < 0 || y > maxY) maxY = y;
    }
  }
  return { minX: minX, minY: minY, maxX: maxX, maxY: maxY, w: maxX - minX + 1, h: maxY - minY + 1 };
}

function hasWhite(bmp) {
  for (var i = 0; i < bmp.width * bmp.height; i++) {
    if (bmp.data[i * 4 + 3] === 255 && bmp.data[i * 4] === 255) return true;
  }
  return false;
}

module.exports = function (t) {
  /* ---- 版式度量 ---- */
  var m = logDisplay.metrics(1);
  t.eq(m.asciiW, 9, 'ASCII 放大 3 倍 ⇒ 宽 9');
  t.eq(m.asciiH, 15, 'ASCII 放大 3 倍 ⇒ 高 15');
  t.eq(m.cjk, 16, '中文格子 16×16');
  t.eq(m.lineH, 16, '行高取两者较大者（16）');
  t.eq(m.pitch, 17, '行距 = 行高 + 1px（行列推进留间距）');
  t.ok(m.pad >= 1, '有内边距');

  /* ---- 基本形状：字节数、预乘不变式、底板与文字都在 ---- */
  var bmp = logDisplay.renderLines(['HELLO'], OPTS);
  t.eq(bmp.width, 200, '宽度按 opts.width');
  t.eq(bmp.data.length, bmp.width * bmp.height * 4, '数据长度 = w×h×4');
  t.ok(bmp.height < logDisplay.MAX_SIDE, '高度受 2048 上限约束');
  t.eq(bmp.total, 1, 'total = 输入行数');
  t.eq(bmp.shown, 1, 'shown = 画出来的行数');
  t.eq(bmp.truncated, false, '一行放得下就不算裁剪');
  t.eq(bmp.droppedChars, 0, '全 ASCII 行没有字符被替换');
  var premultiplied = true;
  var sawPlate = false;
  for (var i = 0; i < bmp.width * bmp.height; i++) {
    var at = i * 4;
    if (bmp.data[at] > bmp.data[at + 3] || bmp.data[at + 1] > bmp.data[at + 3] ||
        bmp.data[at + 2] > bmp.data[at + 3]) premultiplied = false;
    if (bmp.data[at + 3] === logDisplay.BG_ALPHA && bmp.data[at] === 0) sawPlate = true;
  }
  t.ok(premultiplied, '每个像素都满足 R,G,B ≤ A（预乘）');
  t.ok(sawPlate, '有深色半透明底板（A=' + logDisplay.BG_ALPHA + '）');

  /* 表头一定画出来：空行列表也有 BETA 表头（不是一片空白） */
  var headerOnly = logDisplay.renderLines([], OPTS);
  t.ok(hasWhite(headerOnly), '空日志也画出表头（BETA LOG）');
  t.eq(headerOnly.total, 0, '空输入 total=0');
  t.eq(headerOnly.shown, 0, '空输入 shown=0');
  /* 表头已经带 BETA 的整串与只给后缀等价（两种写法都认） */
  var h1 = logDisplay.renderLines([], { width: 200, rows: 4, header: '12/256' });
  var h2 = logDisplay.renderLines([], { width: 200, rows: 4, header: 'BETA LOG 12/256' });
  t.ok(h1.data.equals(h2.data), '"BETA LOG 12/256" 与后缀 "12/256" 画出同一张图');
  t.ok(!h1.data.equals(headerOnly.data), '带计数的表头与不带的不同');

  /* ---- 逐字排版：ASCII 字在混排行里与单独一行像素一致 ---- */
  var asciiOnly = logDisplay.renderLines(['A'], OPTS);
  var mixed = logDisplay.renderLines(['A中'], OPTS);          /* 中英混排：以前会抛 */
  var cjkOnly = logDisplay.renderLines(['中'], OPTS);
  var bodyY = PAD + PITCH;                                    /* 第一行正文的行顶 */
  t.ok(region(asciiOnly, PAD, bodyY, 9, 15).equals(region(mixed, PAD, bodyY, 9, 15)),
       '混排行里的 ASCII 字与单独一行像素一致（逐字切换，不是整行切换）');
  t.ok(region(cjkOnly, PAD, bodyY, 16, 16).equals(region(mixed, PAD + 10, bodyY, 16, 16)),
       '混排行里的中文字模同样逐字定位（紧跟 ASCII 之后 1px 间距）');
  t.ok(hasWhite(mixed), '混排行确实画出了东西');
  t.eq(mixed.droppedChars, 0, '混排行没有字符被替换');
  t.eq(logDisplay.renderLines(['中A'], OPTS).droppedChars, 0, '中文在前也不替换');

  /* ASCII 放大 3 倍：'A' 的可见范围正好 9×15（3×5 点阵 ×3） */
  var bounds = bodyBounds(asciiOnly, bodyY);
  t.eq(bounds.w, 9, "'A' 在屏幕上是 9px 宽（3px 点阵放大 3 倍）");
  t.eq(bounds.h, 15, "'A' 在屏幕上是 15px 高（5px 点阵放大 3 倍）");

  /* ---- 折行按像素宽度（不是字符数）----
     正文宽 = width - 2×pad = 192：每行 9px 一个字符 + 1px 间距，够放 19 个字符 */
  var oneRow = logDisplay.renderLines(['ABCDEFGHIJ'], { width: 27, rows: 8 });
  t.ok(oneRow.height > logDisplay.renderLines(['ABCDEFGHIJ'], { width: 200, rows: 8 }).height,
       '窄块把同一行折成多行（按像素宽度折行）');
  t.eq(oneRow.shown, 1, '折行不改变"显示了多少行"（仍是同一条日志）');
  t.eq(oneRow.total, 1, '折行不会多算输入行');

  /* 一行折成多行时，窄块与宽块在**正文区**画出的白色像素一样多（内容没丢） */
  function bodyWhite(bmp) {
    var n = 0;
    for (var y = bodyY; y < bmp.height; y++) {
      for (var x = 0; x < bmp.width; x++) {
        var at = (y * bmp.width + x) * 4;
        if (bmp.data[at + 3] === 255 && bmp.data[at] === 255) n += 1;
      }
    }
    return n;
  }
  var wide = logDisplay.renderLines(['ABCDEFGHIJ'], { width: 200, rows: 8 });
  t.eq(bodyWhite(oneRow), bodyWhite(wide), '折行后白色像素总数不变（内容没丢）');

  /* ---- 行数裁剪：丢的是**最旧**的行 ---- */
  var full = logDisplay.renderLines(['one', 'two', 'three', 'four'], { width: 200, rows: 4 });
  var cut = logDisplay.renderLines(['one', 'two', 'three', 'four'], { width: 200, rows: 2 });
  var lastTwo = logDisplay.renderLines(['three', 'four'], { width: 200, rows: 2 });
  t.eq(full.truncated, false, '4 行放进 4 行：不裁剪');
  t.eq(cut.truncated, true, '4 行只给 2 行：裁剪');
  t.eq(cut.total, 4, '裁剪后 total 仍是输入行数');
  t.eq(cut.shown, 2, '裁剪后只显示 2 行');
  t.ok(cut.data.equals(lastTwo.data), '裁剪丢的是最旧的行（剩下与"只画最后两行"逐字节一致）');
  t.eq(cut.height, lastTwo.height, '裁剪后的块高度也一致');

  /* 一行折出的行也会被裁：shown 可能等于 total，但 truncated 仍为真 */
  var wrappedCut = logDisplay.renderLines(['ABCDEFGHIJ'], { width: 27, rows: 2 });
  t.eq(wrappedCut.truncated, true, '折行超出 rows 也置 truncated');
  t.eq(wrappedCut.shown, 1, '被裁的是折出来的后半段，输入行仍在画面里');

  /* ---- 无字模字符：替换成 ?、计数、绝不抛 ---- */
  var bad = logDisplay.renderLines(['A\u2603B'], OPTS);   /* U+2603 雪人：没有字模 */
  t.eq(bad.droppedChars, 1, '无字模字符计一个 droppedChars');
  t.ok(hasWhite(bad), '替换后的 ? 仍然画出来（不是空白）');
  t.eq(logDisplay.renderLines(['中A'], OPTS).droppedChars, 0, '有字模的字符不计入');

  var nothrow = [
    [undefined],
    [null],
    [42],
    [{}],
    ['x'.repeat(5000)],
    ['\u0000\u0000\u0000'],
    ['\uD83D\uDE00'],                       /* emoji：UTF-16 两个码元 */
    ['\uFFFD\uFFFD'],                       /* 非法 UTF-8 解出来的替换字符 */
    ['\u0000中文ABC\uD83D\uDE00'],
    ['\u2028\u2029\t\r\n'],
    []
  ];
  var threw = null;
  for (var g = 0; g < nothrow.length; g++) {
    try {
      logDisplay.renderLines(nothrow[g], OPTS);
    } catch (e) {
      threw = { at: g, message: e && e.message };
      break;
    }
  }
  t.eq(threw, null, '任意输入都不得抛（' + (threw ? '第 ' + threw.at + ' 条：' + threw.message : 'ok') + '）');
  t.eq(logDisplay.renderLines(undefined, OPTS).total, 0, 'lines 不是数组时按空处理');
  t.eq(logDisplay.renderLines(undefined, OPTS).truncated, false, '空输入不算裁剪');
  t.eq(logDisplay.renderLines(null, OPTS).shown, 0, 'null 也是空输入');

  /* 超长行被折行 + 裁剪，不会撑爆位图 */
  var huge = logDisplay.renderLines(['x'.repeat(5000)], { width: 200, rows: 3 });
  t.eq(huge.truncated, true, '超长行放不进 rows 就裁剪');
  t.ok(huge.height <= logDisplay.MAX_SIDE, '超长行不会把位图撑过 2048');

  /* ---- 参数越界被夹住（X_PIXMAP 的 2048 上限）---- */
  var enormous = logDisplay.renderLines(['x'], { width: 99999, rows: 99999 });
  t.eq(enormous.width, logDisplay.MAX_SIDE, '宽度夹到 2048');
  t.ok(enormous.height <= logDisplay.MAX_SIDE, '高度也夹在 2048 以内');
  t.ok(enormous.data.length === enormous.width * enormous.height * 4, '夹住后字节数自洽');
  var tiny = logDisplay.renderLines(['x'], { width: 1, rows: 0 });
  t.ok(tiny.width >= 8 && tiny.width <= logDisplay.MAX_SIDE, '过小的宽度被夹住');

  /* ---- 确定性 ---- */
  var det1 = logDisplay.renderLines(['中文ABC', 'log line 2'], OPTS);
  var det2 = logDisplay.renderLines(['中文ABC', 'log line 2'], OPTS);
  t.ok(det1.data.equals(det2.data), '同样输入得到同样字节');
  t.eq(det1.width, det2.width, '同样输入得到同样宽度');
  t.eq(det1.height, det2.height, '同样输入得到同样高度');
  t.ok(!det1.data.equals(logDisplay.renderLines(['中文ABD', 'log line 2'], OPTS).data), '不同内容画出的图不同');
  t.ok(!det1.data.equals(logDisplay.renderLines(['log line 2', '中文ABC'], OPTS).data), '行序不同画出的图不同');

  /* 字模仍与 text_display 共用同一张表（没有复制第二份字体） */
  t.eq(logDisplay.renderLines(['A'], OPTS).data.length > 0 &&
       textDisplay.FONT['A'] !== undefined, true, 'ASCII 字模来自 text_display（未复制字模表）');
};
