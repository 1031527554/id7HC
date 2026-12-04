/**
 * state.js — 连接状态机与渲染/输入策略（纯逻辑，可离线单测）
 *
 * 车机上是 Node 8.16.2：不能用可选链、??、BigInt、catch 无绑定、Object.fromEntries 等。
 * 本模块不 require 任何东西，便于在电脑上直接测。
 */
'use strict';

var STATES = ['idle', 'connecting', 'pin', 'connected', 'stopped'];

/** 允许的迁移；不在表里的迁移返回 null（调用方决定记日志还是丢弃）。 */
var TRANSITIONS = {
  idle: { start: 'connecting', ended: 'stopped', stop: 'stopped' },
  connecting: { pin: 'pin', authenticated: 'connected', ended: 'idle', stop: 'stopped' },
  pin: { authenticated: 'connected', ended: 'idle', stop: 'stopped' },
  connected: { ended: 'idle', stop: 'stopped' },
  stopped: {}
};

function ConnectionState() {
  this.state = 'idle';
  this.pin = null;
  this.lastReason = null;
  this.history = [];
}

/** 当前状态是否合法（用于自检与测试）。 */
ConnectionState.prototype.isValid = function () {
  return STATES.indexOf(this.state) >= 0;
};

/**
 * 推进状态。返回 {ok, from, to}；非法迁移 ok=false 且状态不变。
 * 事件：start / pin / authenticated / ended / stop。
 */
ConnectionState.prototype.apply = function (event, detail) {
  var from = this.state;
  var row = TRANSITIONS[from];
  var to = row ? row[event] : undefined;
  if (!to) {
    return { ok: false, from: from, to: from };
  }
  if (event === 'pin') {
    this.pin = detail && detail.code ? String(detail.code) : null;
  }
  if (event === 'authenticated') {
    this.pin = null;
  }
  if (event === 'ended') {
    this.pin = null;
    this.lastReason = detail && detail.reason ? String(detail.reason) : null;
  }
  if (event === 'stop') {
    this.pin = null;
  }
  this.history.push({ from: from, event: event, to: to });
  this.state = to;
  return { ok: true, from: from, to: to };
};

// ------------------------------------------------------------------ 渲染策略

/**
 * 帧格式：渲染器 caps 256（info.videoNv12）时才写 NV12，否则 I420。
 * 老渲染器把每一帧都按 I420 读（mgu-render PROTOCOL.md:168-170），所以这是硬规则。
 */
function chooseVideoFormat(info) {
  return info && info.videoNv12 ? 'nv12' : 'i420';
}

/** 视频限额（PROTOCOL.md:190-194）：按 w*h*3 计，单应用 12 MiB。 */
function videoBytes(w, h) {
  return w * h * 3;
}

function fitsVideoLimit(w, h, limitBytes) {
  var limit = typeof limitBytes === 'number' ? limitBytes : 12 * 1024 * 1024;
  return videoBytes(w, h) <= limit;
}

/**
 * 帧策略：不做队列，只保留最新一帧（服务侧写 slot 环形，渲染器读 slot）。
 * aliveMs = 1000：渲染器 3 秒没收到消息就当应用挂起并隐藏（PROTOCOL.md:152-155）。
 */
function framePolicy() {
  return { queueMax: 2, dropOldest: true, aliveMs: 1000, slots: 3 };
}

function shouldSendAlive(nowMs, lastAliveMs, aliveMs) {
  var window = typeof aliveMs === 'number' ? aliveMs : 1000;
  return nowMs - lastAliveMs >= window;
}

/** 视频放置矩形：铺满屏幕（偶数宽高，16..2048，见 PROTOCOL.md:176）。 */
function placementFor(screen, requested) {
  var w = requested && requested.w ? requested.w : (screen && screen.w ? screen.w : 0);
  var h = requested && requested.h ? requested.h : (screen && screen.h ? screen.h : 0);
  if (w > 2048) w = 2048;
  if (h > 2048) h = 2048;
  if (w % 2 !== 0) w -= 1;
  if (h % 2 !== 0) h -= 1;
  return { x: requested && requested.x ? requested.x : 0, y: requested && requested.y ? requested.y : 0, w: w, h: h };
}

/**
 * 控制器持有：渲染器支持分部件（caps 128）时只拿 knob+press，tilt 留给 HMI；
 * 否则整拿（mgu-render README.md:269-275）。
 */
function controllerHold(info) {
  return info && info.controllerHold ? ['knob', 'press'] : true;
}

/** 是否要请求多指（caps 64）；老渲染器只能拿第一根手指。 */
function wantsFingers(info) {
  return !!(info && info.fingers);
}

module.exports = {
  STATES: STATES,
  ConnectionState: ConnectionState,
  chooseVideoFormat: chooseVideoFormat,
  videoBytes: videoBytes,
  fitsVideoLimit: fitsVideoLimit,
  framePolicy: framePolicy,
  shouldSendAlive: shouldSendAlive,
  placementFor: placementFor,
  controllerHold: controllerHold,
  wantsFingers: wantsFingers
};
