'use strict';

/** state.js 的单元测试（在电脑上跑；跑测试的 Node 可以是新版）。 */
var st = require('../src/state.js');

module.exports = function (t) {
  // 状态机：合法迁移
  var c = new st.ConnectionState();
  t.eq(c.state, 'idle', 'initial state idle');
  t.eq(c.apply('start').to, 'connecting', 'idle + start -> connecting');
  t.eq(c.apply('pin', { code: '123456' }).to, 'pin', 'connecting + pin -> pin');
  t.eq(c.pin, '123456', 'pin stored');
  t.eq(c.apply('authenticated').to, 'connected', 'pin + authenticated -> connected');
  t.eq(c.pin, null, 'pin cleared after authentication');
  t.eq(c.apply('ended', { reason: 'phone closed' }).to, 'idle', 'connected + ended -> idle');
  t.eq(c.lastReason, 'phone closed', 'end reason stored');

  // 非法迁移不改状态
  var d = new st.ConnectionState();
  var bad = d.apply('authenticated');
  t.eq(bad.ok, false, 'authenticated from idle is refused');
  t.eq(d.state, 'idle', 'state unchanged after refused event');
  var e = new st.ConnectionState();
  e.apply('stop');
  t.eq(e.apply('start').ok, false, 'stopped accepts nothing');

  // 免码回连：connecting 直接进入 connected
  var f = new st.ConnectionState();
  f.apply('start');
  t.eq(f.apply('authenticated').to, 'connected', 'auto reconnect: connecting + authenticated -> connected');

  // 帧格式：老渲染器只能 I420
  t.eq(st.chooseVideoFormat(null), 'i420', 'no info -> i420');
  t.eq(st.chooseVideoFormat({ videoNv12: false }), 'i420', 'videoNv12 false -> i420');
  t.eq(st.chooseVideoFormat({ videoNv12: true }), 'nv12', 'videoNv12 true -> nv12');

  // 额度按 w*h*3 计（PROTOCOL.md:190-194）
  t.eq(st.videoBytes(1280, 720), 1280 * 720 * 3, '720p bytes = w*h*3');
  t.ok(st.fitsVideoLimit(1280, 720), '720p fits 12 MiB');
  t.ok(st.fitsVideoLimit(1920, 1080), '1080p fits 12 MiB');
  // 2048×2048×3 = 12,582,912 = 恰好 12 MiB：上游说"一个 2048×2048 视频"正好落在 12 MiB 内
  t.ok(st.fitsVideoLimit(2048, 2048), '2048x2048 is exactly 12 MiB and fits (boundary)');
  t.ok(!st.fitsVideoLimit(2048, 2049), 'a hair over the boundary is refused');

  // 帧策略：不排队，保留最新
  var fp = st.framePolicy();
  t.eq(fp.queueMax, 2, 'queue max 2');
  t.eq(fp.dropOldest, true, 'drop oldest');
  t.eq(fp.aliveMs, 1000, 'alive every 1000 ms');
  t.eq(fp.slots, 3, 'three slots');

  t.ok(st.shouldSendAlive(1000, 0, 1000), 'alive at 1000 ms');
  t.ok(!st.shouldSendAlive(999, 0, 1000), 'not yet just before the window');
  t.ok(!st.shouldSendAlive(1900, 1000, 1000), 'not alive before window');
  t.ok(st.shouldSendAlive(2000, 1000, 1000), 'alive at window end');

  // 放置：铺满屏幕、偶数、上限 2048
  t.eq(st.placementFor({ w: 1920, h: 720 }), { x: 0, y: 0, w: 1920, h: 720 }, 'full screen placement');
  t.eq(st.placementFor({ w: 1921, h: 721 }), { x: 0, y: 0, w: 1920, h: 720 }, 'odd sides made even');
  t.eq(st.placementFor({ w: 4096, h: 4096 }), { x: 0, y: 0, w: 2048, h: 2048 }, 'clamped to 2048');
  t.eq(st.placementFor(null, { x: 4, y: 6, w: 640, h: 480 }), { x: 4, y: 6, w: 640, h: 480 }, 'requested rect wins');

  // 控制器：能分部件时只拿 knob+press
  t.eq(st.controllerHold({ controllerHold: true }), ['knob', 'press'], 'hold knob+press when supported');
  t.eq(st.controllerHold({ controllerHold: false }), true, 'hold all when unsupported');
  t.eq(st.controllerHold(null), true, 'hold all without info');

  // 多指：caps 64
  t.eq(st.wantsFingers({ fingers: true }), true, 'wants fingers when caps 64');
  t.eq(st.wantsFingers({ fingers: false }), false, 'no fingers without caps 64');
  t.eq(st.wantsFingers(null), false, 'no fingers without info');
};
