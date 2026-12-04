'use strict';

/**
 * 渲染器接线里"显示连接码"的测试（假客户端记录调用）：
 *   · showPin 上传 pixmap（id=PIN_ID）并送像素；
 *   · frame() 在连接码可见时额外叠一个 imageOp（视频 op 仍是第一个）；
 *   · hidePin 之后帧里只有视频 op；
 *   · 渲染器状态里不留连接码字符串。
 */
var rendererModule = require('../src/renderer.js');

var OP_IMAGE = 18;
var OP_VIDEO = 19;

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

module.exports = function (t) {
  var log = { info: function () {}, warn: function () {}, error: function () {} };
  var renderer = new rendererModule.Renderer({ log: log });

  /* 未就绪时不能假装成功 */
  t.eq(renderer.showPin('123456'), false, '渲染器未就绪时 showPin 返回 false');
  t.eq(renderer.frame(1280, 720), false, '渲染器未就绪时 frame 返回 false');

  renderer.client = new FakeClient();
  renderer.readiness = { ready: true, native: true };
  renderer.pin = null;

  t.eq(renderer.showPin('123456'), true, 'showPin 成功');
  t.eq(renderer.client.pixmapCalls.length, 1, '上传了一次 pixmap');
  t.eq(renderer.client.pixmapCalls[0].id, rendererModule.PIN_ID, 'pixmap id = PIN_ID');
  t.eq(renderer.client.pixmapCalls[0].format, 'rgba', 'pixmap 格式 rgba');
  t.eq(renderer.client.pixelsCalls.length, 1, '送了一次像素');
  t.eq(renderer.client.pixelsCalls[0].bytes,
       renderer.client.pixmapCalls[0].w * renderer.client.pixmapCalls[0].h * 4,
       '像素字节数 = w×h×4');
  t.ok(renderer.pin && renderer.pin.w > 0 && renderer.pin.h > 0, '渲染器记下了位图尺寸');
  t.eq(JSON.stringify(renderer.pin).indexOf('123456'), -1, '渲染器状态里不留连接码字符串');

  /* 连接码可见：一帧两个 op（视频在前、图像在后） */
  renderer.frame(1280, 720);
  var withPin = renderer.client.frames[renderer.client.frames.length - 1];
  t.eq(withPin.length, 14, '一帧包含两个 op（14 个字）');
  t.eq(withPin[0], OP_VIDEO, '第一个 op 是 VIDEO');
  t.eq(withPin[7], OP_IMAGE, '第二个 op 是 IMAGE');
  t.eq(withPin[13], rendererModule.PIN_ID, 'IMAGE op 带着 pixmap id');

  /* 收起后只剩视频 op */
  t.eq(renderer.hidePin(), true, 'hidePin 成功');
  renderer.frame(1280, 720);
  var withoutPin = renderer.client.frames[renderer.client.frames.length - 1];
  t.eq(withoutPin.length, 7, '收起后一帧只有一个 op（7 个字）');
  t.eq(withoutPin[0], OP_VIDEO, '仍然是 VIDEO op');

  /* 可以再次显示，且尺寸与第一次一致 */
  renderer.showPin('123456');
  t.eq(renderer.client.pixmapCalls.length, 2, '可以再次显示（重新上传 pixmap）');
  t.eq(renderer.client.pixmapCalls[1].w, renderer.client.pixmapCalls[0].w, '第二次尺寸一致');

  /* 非法连接码必须抛：宁可不出，也不显示错的码 */
  t.throws(function () {
    renderer.showPin('12');
  }, '非法连接码让 showPin 抛出');
};
