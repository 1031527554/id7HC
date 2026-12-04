'use strict';

/**
 * 渲染器接线里"状态提示"的测试：pixmap 上传、与连接码同时存在时的 op 顺序与位置、
 * 以及收起后回到只有视频 op。
 */
var rendererModule = require('../src/renderer.js');

var OP_IMAGE = 18;
var OP_VIDEO = 19;

function FakeClient() {
  this.pixmapCalls = [];
  this.pixelsCalls = [];
  this.frames = [];
}
FakeClient.prototype.pixmap = function (id, w, h, format) {
  this.pixmapCalls.push({ id: id, w: w, h: h, format: format });
};
FakeClient.prototype.pixels = function (id, rects, data) {
  this.pixelsCalls.push({ id: id, bytes: data.length });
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
  t.eq(renderer.showStatus('NOT CONNECTED'), false, '渲染器未就绪时 showStatus 返回 false');

  renderer.client = new FakeClient();
  renderer.readiness = { ready: true, native: true };
  renderer.pin = null;
  renderer.status = null;

  t.eq(renderer.showStatus('NOT CONNECTED'), true, 'showStatus 成功');
  t.eq(renderer.client.pixmapCalls.length, 1, '上传了一次 pixmap');
  t.eq(renderer.client.pixmapCalls[0].id, rendererModule.STATUS_ID, 'pixmap id = STATUS_ID');
  t.eq(renderer.client.pixelsCalls[0].bytes,
       renderer.client.pixmapCalls[0].w * renderer.client.pixmapCalls[0].h * 4, '像素字节数 = w×h×4');
  t.eq(JSON.stringify(renderer.status).indexOf('NOT CONNECTED'), -1, '渲染器状态里不留文字');

  /* 只有状态提示：一帧两个 op，且提示在画面下三分之一下方 */
  renderer.frame(1280, 720);
  var withStatus = renderer.client.frames[renderer.client.frames.length - 1];
  t.eq(withStatus.length, 14, '一帧含两个 op（视频 + 提示）');
  t.eq(withStatus[0], OP_VIDEO, '第一个 op 是 VIDEO');
  t.eq(withStatus[7], OP_IMAGE, '第二个 op 是 IMAGE');
  t.eq(withStatus[13], rendererModule.STATUS_ID, 'IMAGE op 带 STATUS_ID');
  var statusY = new Float32Array(new Uint32Array(withStatus.slice(8, 12)).buffer)[1];
  t.ok(statusY > 720 / 2, '提示画在画面下半部分（y=' + statusY + '）');

  /* 连接码 + 状态提示：一帧三个 op，连接码在正中 */
  renderer.showPin('123456');
  renderer.frame(1280, 720);
  var both = renderer.client.frames[renderer.client.frames.length - 1];
  t.eq(both.length, 21, '一帧含三个 op（视频 + 连接码 + 提示）');
  t.eq(both[7], OP_IMAGE, '第二个是连接码');
  t.eq(both[14], OP_IMAGE, '第三个是提示');
  var pinY = new Float32Array(new Uint32Array(both.slice(8, 12)).buffer)[1];
  t.ok(pinY < statusY, '连接码在上、提示在下（' + pinY + ' < ' + statusY + '）');

  /* 收起两者 → 回到只有视频 op */
  renderer.hidePin();
  renderer.hideStatus();
  renderer.frame(1280, 720);
  var plain = renderer.client.frames[renderer.client.frames.length - 1];
  t.eq(plain.length, 7, '收起后一帧只有一个 op');
  t.eq(plain[0], OP_VIDEO, '仍然是 VIDEO op');

  /* 画不出的文字必须抛（宁可不出，也不显示乱码）。
     2026-12-04：字模表扩到覆盖服务日志字面量（621 个字）后 `中文` 已经画得出来 ✓，
     所以这里换成**字模表里确实没有**的字（`龘` 不在界面文案/服务端日志字面量里）。 */
  t.throws(function () {
    renderer.showStatus('龘');
  }, '画不出的文字让 showStatus 抛出');
};
