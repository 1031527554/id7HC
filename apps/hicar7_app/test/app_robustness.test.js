'use strict';

/**
 * 应用对**畸形/缺失字段事件**的韧性：事件的字段来自服务（也会来自任何错误的实现或中间环节），
 * 应用绝不能因为一条坏事件抛异常或乱掉状态——车机上没人能重启它。
 * 这里直接调 onServiceEvent，覆盖缺字段、错类型、超长字符串与未知事件。
 */
var protocol = require('../src/protocol.js');

module.exports = function (t) {
  var HiCar7App = require('../src/app.js');
  var log = { info: function () {}, warn: function () {}, error: function () {} };

  function freshApp(statusSink) {
    var app = new HiCar7App();
    app.log = log;
    app.renderer = {
      showPin: function (code) { statusSink.push(['showPin', code]); return true; },
      hidePin: function () { statusSink.push(['hidePin']); return true; },
      showStatus: function (text) { statusSink.push(['showStatus', text]); return true; },
      hideStatus: function () { statusSink.push(['hideStatus']); return true; },
      frame: function (w, h) { statusSink.push(['frame', w, h]); return true; },
      alive: function () { return true; }
    };
    app.control = { connected: true, sent: [], send: function (obj) { this.sent.push(obj); return true; } };
    return app;
  }

  /* 每条都不得抛——这就是本用例的全部要义。
     注意：`ended`/`authenticated` 会**合法地**推进状态机（见 state.js 的迁移表），
     所以它们不进"状态不得改变"这一组，单独在下面断言。 */
  var garbage = [
    {},
    { ev: null },
    { ev: 42 },
    { ev: '' },
    { ev: 'pin' },                                  // 缺 code
    { ev: 'pin', code: 123456 },                    // code 是数字而非字符串
    { ev: 'pin', code: null },
    { ev: 'pin', code: {} },
    { ev: 'pin', code: 'ABCDEF' },                  // 不是数字
    { ev: 'pin', code: '12345678901' },             // 超长
    { ev: 'frame' },                                // 缺 w/h/seq
    { ev: 'frame', seq: 'x', w: 'y', h: null },
    { ev: 'frame', seq: -1, w: 0, h: 0 },
    { ev: 'status' },                               // 缺全部字段
    { ev: 'status', ended: 'yes', listeningPort: 'abc', units: {}, frames: [], gaps: null },
    { ev: 'never-heard-of-it', payload: 1 },
    { ev: 'log', text: 'x'.repeat(100000) }         // 超长文本
  ];

  var threw = null;
  var calls = [];
  var app = freshApp(calls);
  for (var i = 0; i < garbage.length; i++) {
    try {
      app.onServiceEvent(garbage[i]);
    } catch (e) {
      threw = { index: i, message: e && e.message };
      break;
    }
  }
  t.eq(threw, null, '畸形事件不得抛异常（' + (threw ? '第 ' + threw.index + ' 条：' + threw.message : 'ok') + '）');
  t.eq(app.conn.state, 'idle', '不会推进状态机的坏事件不得乱改状态');

  /* 合法的"结束"仍然要能推进（别为了健壮性把正常路径也堵死） */
  app.onServiceEvent({ ev: 'ended', reason: 'phone closed' });
  t.eq(app.conn.state, 'stopped', 'idle 收到 ended → stopped（合法迁移未被削弱）');
  t.eq(app.conn.lastReason, 'phone closed', '结束原因照样记录');

  /* pin 事件：只有"6 位数字字符串"才该显示位图 */
  var pinCalls = [];
  var pinApp = freshApp(pinCalls);
  pinApp.conn.apply('start'); // idle → connecting，pin 才合法
  pinApp.onServiceEvent({ ev: 'pin', code: '123456' });
  var shown = pinCalls.filter(function (c) { return c[0] === 'showPin'; });
  t.eq(shown.length, 1, '合法连接码显示一次');
  t.eq(shown[0][1], '123456', '显示的就是收到的码');

  var badPinCalls = [];
  var badPinApp = freshApp(badPinCalls);
  badPinApp.conn.apply('start');
  badPinApp.onServiceEvent({ ev: 'pin' });
  badPinApp.onServiceEvent({ ev: 'pin', code: 'ABCDEF' });
  badPinApp.onServiceEvent({ ev: 'pin', code: 123456 });
  t.eq(badPinCalls.filter(function (c) { return c[0] === 'showPin'; }).length, 0,
       '拿不出合法连接码时不显示位图（也绝不抛）');

  /* status：字段类型乱七八糟时，计数必须是安全的数字、监听端口视为"没有" */
  var statusCalls = [];
  var statusApp = freshApp(statusCalls);
  statusApp.onServiceEvent({ ev: 'status', ended: 'yes', listeningPort: 'abc', units: {}, frames: [], gaps: null });
  t.ok(statusApp.receiverStatus !== null, '仍然记录了状态对象');
  t.eq(statusApp.receiverStatus.ended, true, '非空 ended 视为 true（保守）');
  t.eq(statusApp.receiverStatus.listeningPort, 0, '端口解析不出来时视为 0（= 没在监听）');
  t.eq(statusApp.receiverStatus.units, 0, '计数不是数字时归零');
  t.eq(statusApp.receiverStatus.frames, 0, 'frames 归零');
  t.eq(statusApp.receiverStatus.gaps, 0, 'gaps 归零');

  /* frame：只有 w/h 是正数才真的提交一帧；seq 非法就不回执 */
  var frameCalls = [];
  var frameApp = freshApp(frameCalls);
  frameApp.onServiceEvent({ ev: 'frame', seq: 'x', w: 'y', h: null });
  frameApp.onServiceEvent({ ev: 'frame', seq: 3, w: 0, h: 0 });
  t.eq(frameCalls.filter(function (c) { return c[0] === 'frame'; }).length, 0,
       '尺寸不合法时不提交画面');
  t.eq(frameApp.control.sent.length, 0, '尺寸不合法时不回执 frameShown');

  frameApp.onServiceEvent({ ev: 'frame', seq: 7, w: 1280, h: 720, format: 1 });
  t.eq(frameCalls.filter(function (c) { return c[0] === 'frame'; }).length, 1, '合法尺寸提交一次画面');
  t.eq(frameApp.control.sent.length, 1, '合法帧回执一次');
  t.eq(frameApp.control.sent[0].op, 'frameShown', '回执是 frameShown');
  t.eq(frameApp.control.sent[0].seq, 7, '回执带 seq');
};
