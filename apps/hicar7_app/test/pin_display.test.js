'use strict';

/**
 * pin_display.js 的单元测试：位图尺寸/字节数、预乘不变式、确定性、以及"连接码字符串不出现在返回值里"。
 */
var pin = require('../src/pin_display.js');

module.exports = function (t) {
  /* scale=6, padding=14：6 位数字内容 = 6*3*6 + 5*1*6 = 138 宽、5*6 = 30 高 */
  var bmp = pin.bitmap('123456', { scale: 6, padding: 14 });
  t.eq(bmp.width, 138 + 28, '宽度 = 内容 + 2×padding');
  t.eq(bmp.height, 30 + 28, '高度 = 内容 + 2×padding');
  t.eq(bmp.data.length, bmp.width * bmp.height * 4, '数据长度 = w×h×4（RGBA）');

  /* 预乘不变式：每个通道都必须 ≤ alpha，否则渲染器合成时会发亮/发黑 */
  var premultiplied = true;
  var sawPlate = false;
  var sawDigit = false;
  for (var i = 0; i < bmp.width * bmp.height; i++) {
    var at = i * 4;
    if (bmp.data[at] > bmp.data[at + 3] || bmp.data[at + 1] > bmp.data[at + 3] ||
        bmp.data[at + 2] > bmp.data[at + 3]) {
      premultiplied = false;
    }
    if (bmp.data[at + 3] === 180 && bmp.data[at] === 0) sawPlate = true;
    if (bmp.data[at + 3] === 255 && bmp.data[at] === 255 && bmp.data[at + 1] === 255) sawDigit = true;
  }
  t.ok(premultiplied, '每个像素都满足 R,G,B ≤ A（预乘）');
  t.ok(sawPlate, '有半透明黑底板（A=180）');
  t.ok(sawDigit, '有白色数字像素（A=255）');

  /* 确定性：同样输入 → 同样字节；不同输入 → 不同字节 */
  var again = pin.bitmap('123456');
  t.ok(again.data.equals(bmp.data) && again.width === bmp.width, '同样输入得到同样字节（可重放）');
  t.ok(!pin.bitmap('654321').data.equals(bmp.data), '不同连接码画出的图不同');

  /* 返回的只有像素：不携带连接码字符串 */
  t.eq(bmp.code, undefined, '返回值不携带连接码字符串');
  t.eq(Object.keys(bmp).sort().join(), 'data,height,width', '返回值只有 width/height/data');

  /* 位数与宽度相关；边界可用 */
  t.ok(pin.bitmap('1234').width < pin.bitmap('12345').width, '位数越多越宽');
  t.ok(pin.bitmap('12345678').width > 0 && pin.bitmap('0000').width > 0, '4 位与 8 位都能画');

  /* 非法输入必须拒绝（宁可不显示，也不显示错的码） */
  ['', '123', '123456789', 'abcdef', '12 456', '12a456', null, undefined].forEach(function (value) {
    t.throws(function () {
      pin.bitmap(value);
    }, '非法连接码被拒：' + String(value));
  });
  /* 非法选项也必须拒绝 */
  t.throws(function () { pin.bitmap('123456', { scale: 0 }); }, 'scale=0 被拒');
  t.throws(function () { pin.bitmap('123456', { scale: 1.5 }); }, 'scale 非整数被拒');
  t.throws(function () { pin.bitmap('123456', { padding: -1 }); }, 'padding 负数被拒');
  t.throws(function () { pin.bitmap('123456', { plateAlpha: 256 }); }, 'plateAlpha 越界被拒');
};
