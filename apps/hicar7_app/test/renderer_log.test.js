'use strict';

/**
 * 渲染器接线里"查看日志浮层"的测试（假客户端记录调用）：
 *   · showLog 上传 pixmap（id=LOG_ID）并送像素，尺寸与 log_display 给的位图一致；
 *   · frame() 在浮层可见时**最后**追加一个 imageOp（盖在视频/连接码/二维码/状态提示之上）；
 *   · hideLog 之后帧里不再有浮层 op；
 *   · 没准备好、或位图不合法时返回 false 且**不上传**任何东西。
 */
var rendererModule = require('../src/renderer.js');
var logDisplay = require('../src/log_display.js');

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

  t.eq(rendererModule.LOG_ID, 5, 'LOG_ID = 5（不与视频/连接码/提示/二维码撞号）');
  t.ok(rendererModule.LOG_ID !== rendererModule.VIDEO_ID &&
       rendererModule.LOG_ID !== rendererModule.PIN_ID &&
       rendererModule.LOG_ID !== rendererModule.STATUS_ID, 'LOG_ID 与已有 pixmap id 都不重复');

  var bmp = logDisplay.renderLines(['BETA line one', '第二行 log'], { width: 320, rows: 6 });
  t.eq(renderer.showLog(bmp), false, '渲染器未就绪时 showLog 返回 false');

  renderer.client = new FakeClient();
  renderer.readiness = { ready: true, native: true };
  renderer.pin = null;
  renderer.qr = null;
  renderer.status = null;

  t.eq(renderer.showLog(bmp), true, 'showLog 成功');
  t.eq(renderer.client.pixmapCalls.length, 1, '上传了一次 pixmap');
  t.eq(renderer.client.pixmapCalls[0].id, rendererModule.LOG_ID, 'pixmap id = LOG_ID');
  t.eq(renderer.client.pixmapCalls[0].w, bmp.width, 'pixmap 宽 = 位图宽');
  t.eq(renderer.client.pixmapCalls[0].h, bmp.height, 'pixmap 高 = 位图高');
  t.eq(renderer.client.pixmapCalls[0].format, 'rgba', 'pixmap 格式 rgba');
  t.eq(renderer.client.pixelsCalls.length, 1, '送了一次像素');
  t.eq(renderer.client.pixelsCalls[0].bytes, bmp.width * bmp.height * 4, '像素字节数 = w×h×4');
  t.ok(renderer.logView && renderer.logView.w === bmp.width && renderer.logView.h === bmp.height,
       '渲染器记下了位图尺寸');
  /* 位图里有中文行；渲染器状态里只有尺寸，不该留日志文本 */
  t.eq(JSON.stringify(renderer.logView).indexOf('BETA'), -1, '渲染器状态里不留日志文本');

  /* 只有浮层：一帧两个 op，浮层在最后 */
  renderer.frame(1280, 720);
  var withLog = renderer.client.frames[renderer.client.frames.length - 1];
  t.eq(withLog.length, 14, '一帧含两个 op（视频 + 浮层）');
  t.eq(withLog[0], OP_VIDEO, '第一个 op 是 VIDEO');
  t.eq(withLog[7], OP_IMAGE, '第二个 op 是 IMAGE');
  t.eq(withLog[13], rendererModule.LOG_ID, 'IMAGE op 带 LOG_ID');

  /* 提示 + 浮层：浮层必须排在提示之后（op 顺序就是绘制顺序 ⇒ 盖在最上面） */
  renderer.showStatus('NOT CONNECTED');
  renderer.frame(1280, 720);
  var withStatus = renderer.client.frames[renderer.client.frames.length - 1];
  t.eq(withStatus.length, 21, '一帧三个 op（视频 + 提示 + 浮层）');
  t.eq(withStatus[13], rendererModule.STATUS_ID, '提示的 pixmap id');
  t.eq(withStatus[14], OP_IMAGE, '第三个 op 是浮层');
  t.eq(withStatus[20], rendererModule.LOG_ID, '浮层盖在提示之上（最后一个是 LOG_ID）');
  /* 浮层铺满 95% 面积：不放大（k ≤ 1）且居中 */
  var logRect = new Float32Array(new Uint32Array(withStatus.slice(15, 19)).buffer);
  t.ok(logRect[2] <= 1280 * 0.95 + 0.01 && logRect[3] <= 720 * 0.95 + 0.01, '浮层不超过 95% 屏幕');
  t.ok(Math.abs((logRect[0] + logRect[2] / 2) - 640) < 1, '浮层水平居中');

  /* 连接码 + 二维码 + 提示 + 浮层：浮层仍是最后一个 */
  renderer.showPin('123456');
  renderer.showQr('hicar://car/connect?devicename=MGU&mac=AA:BB:CC:DD:EE:FF&moduleid=A1B2C3&submoduleid=4D&pin=123456&ability=4');
  renderer.frame(1280, 720);
  var all = renderer.client.frames[renderer.client.frames.length - 1];
  t.eq(all.length, 35, '一帧五个 op（视频 + 连接码 + 二维码 + 提示 + 浮层）');
  t.eq(all[34], rendererModule.LOG_ID, '最后一个 op 仍是浮层');
  t.eq(all[27], rendererModule.STATUS_ID, '提示在浮层之前');

  /* 收起后不再有浮层 op（提示还在） */
  t.eq(renderer.hideLog(), true, 'hideLog 成功');
  renderer.frame(1280, 720);
  var noLog = renderer.client.frames[renderer.client.frames.length - 1];
  t.eq(noLog.length, 28, '收起浮层后一帧四个 op');
  t.eq(renderer.logView, null, 'hideLog 清掉尺寸');

  /* 不合法的位图：返回 false 且不上传（不能画半张图骗人） */
  var before = renderer.client.pixmapCalls.length;
  t.eq(renderer.showLog(null), false, 'null 位图被拒');
  t.eq(renderer.showLog({}), false, '没有 data 的位图被拒');
  t.eq(renderer.showLog({ width: 0, height: 0, data: Buffer.alloc(0) }), false, '零尺寸位图被拒');
  t.eq(renderer.client.pixmapCalls.length, before, '被拒时不上传 pixmap');
};
