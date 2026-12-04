'use strict';

/**
 * 渲染器接线里"显示配对二维码"的测试（假客户端记录调用）：
 *   · showQr 上传 pixmap（id=QR_ID）并送像素，尺寸与二维码模块数一致；
 *   · frame() 在二维码可见时额外叠一个 imageOp（视频 op 仍是第一个）；
 *   · hideQr 之后帧里不再有二维码 op；
 *   · 渲染器状态里**不留载荷字符串**（只有位图尺寸）；
 *   · 画不出来（载荷太长）时返回 false 且**不上传**任何东西；
 *   · 二维码与连接码可以同时显示（两个 imageOp，id 顺序是连接码在前）。
 */
var rendererModule = require('../src/renderer.js');

var OP_IMAGE = 18;
var OP_VIDEO = 19;
var QR_ID = 4;

function FakeClient() {
  this.pixmapCalls = [];
  this.pixelsCalls = [];
  this.frames = [];
}
FakeClient.prototype.pixmap = function (id, w, h, format, filter) {
  this.pixmapCalls.push({ id: id, w: w, h: h, format: format, filter: filter });
};
FakeClient.prototype.pixels = function (id, rects, data) {
  this.pixelsCalls.push({ id: id, rects: rects, bytes: data.length });
  return true;
};
FakeClient.prototype.frameWords = function (ops) {
  this.frames.push(Array.prototype.slice.call(ops));
  return true;
};
FakeClient.prototype.alive = function () {};
FakeClient.prototype.close = function () {};

var PAYLOAD = 'hicar://car/connect?devicename=MGU&mac=AA:BB:CC:DD:EE:FF&moduleid=A1B2C3' +
              '&submoduleid=4D&pin=123456&ability=4';

module.exports = function (t) {
  var log = { info: function () {}, warn: function () {}, error: function () {} };
  var renderer = new rendererModule.Renderer({ log: log });

  /* 未就绪时不能假装成功 */
  t.eq(renderer.showQr(PAYLOAD), false, '渲染器未就绪时 showQr 返回 false');

  renderer.client = new FakeClient();
  renderer.readiness = { ready: true, native: true };
  renderer.pin = null;
  renderer.qr = null;

  t.eq(renderer.showQr(PAYLOAD), true, 'showQr 成功');
  t.eq(renderer.client.pixmapCalls.length, 1, '上传了一次 pixmap');
  t.eq(renderer.client.pixmapCalls[0].id, QR_ID, 'pixmap id = QR_ID');
  t.eq(renderer.client.pixmapCalls[0].format, 'rgba', 'pixmap 格式 rgba');
  t.eq(renderer.client.pixelsCalls.length, 1, '送了一次像素');
  t.eq(renderer.client.pixelsCalls[0].bytes,
       renderer.client.pixmapCalls[0].w * renderer.client.pixmapCalls[0].h * 4,
       '像素字节数 = w×h×4');
  t.eq(renderer.client.pixmapCalls[0].w, renderer.client.pixmapCalls[0].h,
       '二维码位图是正方形');
  t.ok(renderer.qr && renderer.qr.w > 0 && renderer.qr.size >= 21, '渲染器记下了位图尺寸与模块数');
  t.eq(JSON.stringify(renderer.qr).indexOf('hicar://'), -1, '渲染器状态里不留载荷字符串');

  /* 二维码可见：一帧两个 op（视频在前、图像在后） */
  renderer.frame(1280, 720);
  var withQr = renderer.client.frames[renderer.client.frames.length - 1];
  t.eq(withQr.length, 14, '一帧包含两个 op（14 个字）');
  t.eq(withQr[0], OP_VIDEO, '第一个 op 是 VIDEO');
  t.eq(withQr[7], OP_IMAGE, '第二个 op 是 IMAGE');
  t.eq(withQr[13], QR_ID, 'IMAGE op 带着二维码 pixmap id');

  /* 收起后只剩视频 op */
  t.eq(renderer.hideQr(), true, 'hideQr 成功');
  renderer.frame(1280, 720);
  var without = renderer.client.frames[renderer.client.frames.length - 1];
  t.eq(without.length, 7, '收起后一帧只有一个 op（7 个字）');

  /* 画不出来：返回 false 且不上传（不能画半张图骗人） */
  var before = renderer.client.pixmapCalls.length;
  var tooLong = new Array(4000).join('x');
  t.eq(renderer.showQr(tooLong), false, '载荷太长时 showQr 返回 false');
  t.eq(renderer.showQr(''), false, '空载荷时 showQr 返回 false');
  t.eq(renderer.client.pixmapCalls.length, before, '画不出来时不上传 pixmap');

  /* 连接码与二维码可以同时显示：两个 imageOp，顺序是连接码在前（PIN_ID 再 QR_ID） */
  renderer.showPin('123456');
  renderer.showQr(PAYLOAD);
  renderer.frame(1280, 720);
  var both = renderer.client.frames[renderer.client.frames.length - 1];
  t.eq(both.length, 21, '同时显示时一帧三个 op（21 个字）');
  t.eq(both[7], OP_IMAGE, '第二个 op 是 IMAGE');
  t.eq(both[13], rendererModule.PIN_ID, '第二个 op 的连接码 id');
  t.eq(both[20], QR_ID, '第三个 op 的二维码 id');
};
