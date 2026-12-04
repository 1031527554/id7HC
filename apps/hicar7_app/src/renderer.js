/**
 * renderer.js — 与 mgu-render 的接线（薄封装，策略取自 state.js）
 *
 * 分工（见 docs/media-input-path.md §4.3）：**只有应用壳连渲染器**；原生服务只负责写
 * /dev/shm/mgu-video-hicar7 帧文件。渲染器可替换（mguProvides: "renderer"），所以这里
 * 只依赖 mgu-render/1 的公开客户端，不依赖任何私有实现细节。
 *
 * 车机上是 Node 8.16.2：不能用可选链、??、BigInt、catch 无绑定 等。
 */
'use strict';

/**
 * 渲染器客户端**必须按 basename 引入**。
 *
 * OAP 的链接器（src/mgu-store/tools/oap_link.js）给每个模块分配的 id 是 `'./' + basename(文件)`，
 * 并且只按这个 id 解析 require —— 也就是说**所有模块共用一个扁平命名空间**，与文件在 src/ 还是
 * lib/ 无关。上游就是这么写的：文件在 `lib/mgu_render_client.js`，而 `src/store_drawn.js` 里写的是
 * `require('./mgu_render_client.js')`。
 *
 * 写成指向 `../lib/mgu_render_client.js` 的相对路径（即使是 `require(...)` 的形式）会让车机构建**直接失败**：
 *   `src/renderer.js requires "../lib/mgu_render_client.js": not an app module, …`
 * 这是 tools/build/app-link-dryrun.js 用**真链接器**跑出来的（离线的 Node 测试发现不了）；
 * 离线测试由 tools/app/run-tests.js 模拟同一条扁平规则。
 *
 * ⚠️ 连**注释里**都不能出现 `require` 加引号路径的写法：链接器是用正则扫 require 字符串的，
 * 不认注释（这段注释本身就曾把构建搞挂过一次）。
 */
var renderClient = require('./mgu_render_client.js');
var qrDisplay = require('./qr_display.js');
var pinDisplay = require('./pin_display.js');
var textDisplay = require('./text_display.js');
var st = require('./state.js');

var VIDEO_ID = 1;
var PIN_ID = 2;    /* 连接码位图的 pixmap id */
var STATUS_ID = 3; /* 状态提示位图的 pixmap id */
var QR_ID = 4;     /* 配对二维码位图的 pixmap id */
var LOG_ID = 5;    /* "查看日志"浮层的 pixmap id（整块位图，画在所有东西之上）*/

function Renderer(opts) {
  var o = opts || {};
  this.log = o.log || console;
  this.videoPath = o.videoPath || '/dev/shm/mgu-video-hicar7';
  this.onInput = o.onInput || function () {};
  this.client = new renderClient.RenderClient('hicar7_app', this.log);
  this.info = null;
  this.screen = null;
  this.format = 'i420';
  this.readiness = { ready: false, native: false };
}

/** 连接渲染器；'ready' 时按能力把视频/触摸/控制器都摆好。 */
Renderer.prototype.connect = function () {
  var self = this;
  this.client.on('ready', function (screen, info) {
    self.applyReady(screen, info);
  });
  this.client.on('finger', function (phase, id, x, y) {
    self.onInput({ kind: 'finger', phase: phase, id: id, x: x, y: y });
  });
  this.client.on('touch', function (phase, x, y) {
    self.onInput({ kind: 'touch', phase: phase, x: x, y: y });
  });
  this.client.connect();
  return this;
};

/**
 * 渲染器就绪：决定帧格式、整屏放置、claim 触摸区、多指、控制器持有、视频文件。
 * 返回这次用到的策略（供测试与日志核对）。
 */
Renderer.prototype.applyReady = function (screen, info) {
  this.screen = screen || null;
  this.info = info || null;
  this.readiness = { ready: true, native: !!(info && info.video) };
  this.format = st.chooseVideoFormat(this.info);
  var placement = st.placementFor(this.screen);
  var hold = st.controllerHold(this.info);

  this.client.mode('layer');
  this.client.place(placement);
  this.client.show(true);
  this.client.claim([{ x: 0, y: 0, w: placement.w, h: placement.h }]);
  this.client.fingers(st.wantsFingers(this.info));
  this.client.grab(true, hold);
  this.client.video(VIDEO_ID, this.videoPath);

  return {
    format: this.format,
    placement: placement,
    hold: hold,
    fingers: st.wantsFingers(this.info),
    videoNv12: !!(this.info && this.info.videoNv12)
  };
};

/**
 * 提交一帧：把 videoOp 放进一帧的绘制指令里（连接码/二维码/状态提示可见时各叠一个 imageOp）。
 * 日志浮层**最后追加**，所以盖在所有东西之上（op 的顺序就是绘制顺序）。
 * 新视频帧**不算**"应用在说话"（PROTOCOL.md:152-155），所以卡顿时要另外 alive()。
 */
Renderer.prototype.frame = function (w, h) {
  if (!this.readiness.ready) return false;
  var ops = renderClient.videoOp(VIDEO_ID, 0, 0, w, h, 0);
  var list = [ops];
  if (this.pin) list.push(this.pinOp(w, h));
  if (this.qr) list.push(this.qrOp(w, h));
  if (this.status) list.push(this.statusOp(w, h));
  if (this.logView) list.push(this.logOp(w, h));
  if (list.length === 1) return this.client.frameWords(ops);
  var total = 0;
  for (var i = 0; i < list.length; i++) total += list[i].length;
  var merged = new Uint32Array(total);
  var at = 0;
  for (var j = 0; j < list.length; j++) {
    merged.set(list[j], at);
    at += list[j].length;
  }
  return this.client.frameWords(merged);
};

/** 连接码：画面正中，按帧面积收缩。 */
Renderer.prototype.pinOp = function (w, h) {
  var maxW = w * 0.6;
  var maxH = h * 0.25;
  var k = Math.min(1, maxW / this.pin.w, maxH / this.pin.h);
  var dw = this.pin.w * k;
  var dh = this.pin.h * k;
  return renderClient.imageOp(PIN_ID, (w - dw) / 2, (h - dh) / 2, dw, dh, 12);
};

/** 状态提示：画面下三分之一居中（连接码在正中，两者不打架）。 */
Renderer.prototype.statusOp = function (w, h) {
  var maxW = w * 0.8;
  var k = Math.min(1, maxW / this.status.w);
  var dw = this.status.w * k;
  var dh = this.status.h * k;
  var y = h * 0.72 - dh / 2;
  if (y + dh > h) y = h - dh;
  if (y < 0) y = 0;
  return renderClient.imageOp(STATUS_ID, (w - dw) / 2, y, dw, dh, 8);
};

/**
 * 显示配对连接码（车机端必须让用户看到它，手机才配得上）。
 * 只把**位图**留在内存里：连接码字符串用完即弃，不进日志、不进对象状态。
 */
Renderer.prototype.showPin = function (code) {
  if (!this.readiness.ready) return false;
  var bmp = pinDisplay.bitmap(String(code));
  this.client.pixmap(PIN_ID, bmp.width, bmp.height, 'rgba', 'linear');
  this.client.pixels(PIN_ID, [{ x: 0, y: 0, w: bmp.width, h: bmp.height }], bmp.data);
  this.pin = { w: bmp.width, h: bmp.height };
  return true;
};

/** 收起连接码（认证成功、结束、或界面自己要求时）。 */
Renderer.prototype.hidePin = function () {
  this.pin = null;
  return true;
};

/** 配对二维码：画面上三分之一居中（连接码在正中、提示在下三分之一，三者不打架）。 */
Renderer.prototype.qrOp = function (w, h) {
  var maxSide = Math.min(w * 0.45, h * 0.42);
  var k = Math.min(1, maxSide / this.qr.w);
  var side = this.qr.w * k;
  var y = h * 0.30 - side / 2;
  if (y < 0) y = 0;
  if (y + side > h) y = h - side;
  return renderClient.imageOp(QR_ID, (w - side) / 2, y, side, side, 10);
};

/**
 * 显示配对二维码（手机扫码配对用）。载荷由服务给出（status.pairingQr）。
 * 只把**位图与尺寸**留在内存里：载荷字符串用完即弃（不进日志、不进对象状态）。
 * 载荷为空或太长画不出来时返回 false（调用方应显示一句提示，而不是画半张图）。
 */
Renderer.prototype.showQr = function (payload) {
  if (!this.readiness.ready) return false;
  var bmp = qrDisplay.renderQr(String(payload));
  if (!bmp) return false;
  this.client.pixmap(QR_ID, bmp.width, bmp.height, 'rgba', 'linear');
  this.client.pixels(QR_ID, [{ x: 0, y: 0, w: bmp.width, h: bmp.height }], bmp.data);
  this.qr = { w: bmp.width, h: bmp.height, size: bmp.size };
  return true;
};

/** 收起二维码（手机连上、会话结束、或界面自己要求时）。 */
Renderer.prototype.hideQr = function () {
  this.qr = null;
  return true;
};

/**
 * 显示一行状态提示（"NOT CONNECTED"、"RECEIVER NOT RUNNING"…）。
 * 与连接码一样：只把**位图**留在内存里，文字用完即弃（不进日志）。
 * 画不出的字符会抛（调用方应先用 textDisplay.supports 检查文案）。
 */
Renderer.prototype.showStatus = function (text) {
  if (!this.readiness.ready) return false;
  var bmp = textDisplay.bitmap(String(text));
  this.client.pixmap(STATUS_ID, bmp.width, bmp.height, 'rgba', 'linear');
  this.client.pixels(STATUS_ID, [{ x: 0, y: 0, w: bmp.width, h: bmp.height }], bmp.data);
  this.status = { w: bmp.width, h: bmp.height };
  return true;
};

Renderer.prototype.hideStatus = function () {
  this.status = null;
  return true;
};

/**
 * "查看日志"浮层：由 src/log_display.js 画好**整块**位图（表头 + 多行正文，中英混排安全），
 * 这里只负责上传。块的大小由调用方按屏幕算（见 app.js 的 logLayout），所以渲染器只记尺寸。
 */
Renderer.prototype.showLog = function (bmp) {
  if (!this.readiness.ready) return false;
  if (!bmp || !bmp.data || !(bmp.width > 0) || !(bmp.height > 0)) return false;
  this.client.pixmap(LOG_ID, bmp.width, bmp.height, 'rgba', 'linear');
  this.client.pixels(LOG_ID, [{ x: 0, y: 0, w: bmp.width, h: bmp.height }], bmp.data);
  this.logView = { w: bmp.width, h: bmp.height };
  return true;
};

/** 收起日志浮层（再按一次、或关闭应用时）。 */
Renderer.prototype.hideLog = function () {
  this.logView = null;
  return true;
};

/**
 * 日志浮层：居中、按 95% 屏幕收缩（位图由调用方按屏幕画，正常情况就是 1:1）。
 * 不放大（k ≤ 1），与连接码/二维码/提示的做法一致。
 */
Renderer.prototype.logOp = function (w, h) {
  var maxW = w * 0.95;
  var maxH = h * 0.95;
  var k = Math.min(1, maxW / this.logView.w, maxH / this.logView.h);
  var dw = this.logView.w * k;
  var dh = this.logView.h * k;
  return renderClient.imageOp(LOG_ID, (w - dw) / 2, (h - dh) / 2, dw, dh, 0);
};

/** 让渲染器知道应用活着（渲染器 3 秒收不到消息就会把应用当作挂起隐藏）。 */
Renderer.prototype.alive = function () {
  if (!this.readiness.ready) return false;
  this.client.alive();
  return true;
};

Renderer.prototype.close = function () {
  this.readiness.ready = false;
  this.client.close();
};

module.exports = {
  Renderer: Renderer,
  VIDEO_ID: VIDEO_ID,
  PIN_ID: PIN_ID,
  STATUS_ID: STATUS_ID,
  LOG_ID: LOG_ID
};
