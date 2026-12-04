'use strict';

var ZH = require('../src/strings.zh.js');

/**
 * 应用入口 app.js 的离线测试（用假 socket 拦截 net.connect）：
 *   · **两条连接**：control.sock 发 op、events.sock 收 ev（op 发到 events 会被服务丢弃）；
 *   · 连上先问一次 status，并用回包对齐状态（服务端说结束了而本端以为连着 → 回到 idle）；
 *   · forwardInput 走 control，不走 events。
 */
var net = require('net');
var protocol = require('../src/protocol.js');

var realConnect = net.connect;
var opened = [];
var writes = [];

function FakeSocket(path) {
  this.path = path;
  this.handlers = {};
}
FakeSocket.prototype.on = function (name, fn) {
  if (!this.handlers[name]) this.handlers[name] = [];
  this.handlers[name].push(fn);
  return this;
};
FakeSocket.prototype.write = function (text) {
  writes.push({ path: this.path, text: text });
  return true;
};
FakeSocket.prototype.end = function () {};
FakeSocket.prototype.fire = function (name, arg) {
  var list = this.handlers[name] || [];
  for (var i = 0; i < list.length; i++) list[i](arg);
};

module.exports = function (t) {
  net.connect = function (path) {
    var socket = new FakeSocket(path);
    opened.push({ path: path, socket: socket });
    return socket;
  };
  try {
    var HiCar7App = require('../src/app.js');
    var methods = ['connectControl', 'onServiceEvent', 'forwardInput'];
    var hasMethods = methods.every(function (m) {
      return typeof HiCar7App.prototype[m] === 'function';
    });
    t.ok(hasMethods, 'app.js 导出的事件入口齐备（connectControl/onServiceEvent/forwardInput）');

    var app = new HiCar7App();
    app.connectControl();

    var paths = protocol.defaultPaths();
    t.eq(opened.length, 2, '连了两条 socket（control + events）');
    t.eq(opened[0].path, paths.control, '第一条是 control.sock');
    t.eq(opened[1].path, paths.events, '第二条是 events.sock');

    var onControl = writes.filter(function (w) { return w.path === paths.control; });
    var onEvents = writes.filter(function (w) { return w.path === paths.events; });
    t.eq(onControl.length, 1, '连上后在 control 上发了一条 op');
    t.eq(JSON.parse(onControl[0].text).op, 'status', '发的是 status 查询');
    t.eq(onEvents.length, 0, '**没有**把 op 发到 events（服务会丢弃）');

    /* 事件只从 events 进来：status 回包被记录 */
    var eventsSocket = opened[1].socket;
    eventsSocket.fire('data', '{"ev":"status","ended":false,"listeningPort":41000,"units":7,"frames":5,"gaps":0,"ops":3}\n');
    t.ok(app.receiverStatus !== null, '记录了服务端状态');
    t.eq(app.receiverStatus.listeningPort, 41000, '记录监听端口');
    t.eq(app.receiverStatus.units, 7, '记录访问单元计数');
    t.eq(app.receiverStatus.ended, false, '记录未结束');

    /* 服务端说结束了，而本端以为连着 → 对齐回 idle */
    app.conn.state = 'connected';
    eventsSocket.fire('data', '{"ev":"status","ended":true,"listeningPort":41000}\n');
    t.eq(app.conn.state, 'idle', '服务端已结束时本端对齐回 idle');
    t.eq(app.conn.lastReason, 'receiver ended', '记下对齐原因');

    /* 输入走 control */
    writes.length = 0;
    app.forwardInput({ kind: 'touch', phase: 'down', x: 0.5, y: 0.5 });
    t.eq(writes.length, 1, '输入发了一条 op');
    t.eq(writes[0].path, protocol.defaultPaths().control, '输入发在 control 上');
    t.eq(JSON.parse(writes[0].text).op, 'input', 'op 是 input');

    /* 帧事件 → 画面提交 + 向服务回执（放行下一帧） */
    writes.length = 0;
    eventsSocket.fire('data', '{"ev":"frame","seq":7,"w":1280,"h":720,"format":1}\n');
    var frameOps = writes.filter(function (w) { return w.path === protocol.defaultPaths().control; });
    t.eq(frameOps.length, 1, '收到帧后向 control 回了一条 op');
    if (frameOps.length === 1) {
      var ack = JSON.parse(frameOps[0].text);
      t.eq(ack.op, 'frameShown', '回执 op 是 frameShown');
      t.eq(ack.seq, 7, '回执带上同一个 seq');
    }
    t.eq(writes.filter(function (w) { return w.path === protocol.defaultPaths().events; }).length, 0,
         '回执没有发到 events');

    /* 连接码事件走渲染器（这里没有 renderer，只验证状态机与不抛） */
    // 先走合法路径：idle 收到 pin 本来就该被拒（状态机表里没有这条迁移）
    t.eq(app.conn.apply('start').to, 'connecting', 'idle + start → connecting');
    eventsSocket.fire('data', '{"ev":"pin","code":"123456"}\n');
    t.eq(app.conn.state, 'pin', 'pin 事件推进状态机');
    t.eq(app.conn.pin, '123456', '状态机记下连接码');

    /* 状态提示：接一个假渲染器，验证文案跟随状态 */
    var statuses = [];
    var pinVisibles = [];
    app.renderer = {
      showPin: function (code) { pinVisibles.push(code); return true; },
      hidePin: function () { pinVisibles.push(null); return true; },
      showStatus: function (text) { statuses.push(text); return true; },
      hideStatus: function () { statuses.push(null); return true; },
      frame: function () { return true; },
      alive: function () { return true; }
    };

    // 连接码可见时不该同时显示文字提示
    app.refreshStatus();
    t.eq(statuses[statuses.length - 1], null, 'pin 状态不显示文字提示（连接码才是要点）');

    // 回到 idle + 接收服务在监听但没有手机 → 等待手机（比 未连接 更准确 ✓）
    app.conn.apply('ended', { reason: 'test' });
    eventsSocket.fire('data', '{"ev":"status","ended":false,"listeningPort":41000,"peer":false,"phase":"waiting"}\n');
    t.eq(statuses[statuses.length - 1], ZH.waiting, '服务在等手机 → WAITING FOR PHONE');

    // 手机连上了（peer=true）→ 收起提示，让画面说话
    eventsSocket.fire('data', '{"ev":"status","ended":false,"listeningPort":41000,"peer":true,"phase":"connected"}\n');
    t.eq(statuses[statuses.length - 1], null, '手机已连上 → 收起提示');
    t.eq(app.receiverStatus.peer, true, '记录了 peer');
    t.eq(app.receiverStatus.phase, 'connected', '记录了 phase');

    // 投影中（phase=projecting）同样不叠文字
    eventsSocket.fire('data', '{"ev":"status","ended":false,"listeningPort":41000,"peer":true,"phase":"projecting"}\n');
    t.eq(statuses[statuses.length - 1], null, '投影中 → 不叠文字');

    // 没有 peer/phase 字段的老格式回包也不能崩、且退回按状态机取文案
    app.conn.state = 'idle';
    eventsSocket.fire('data', '{"ev":"status","ended":false,"listeningPort":41000}\n');
    t.eq(app.receiverStatus.peer, false, '缺 peer 字段 → false');
    t.eq(statuses[statuses.length - 1], ZH.idle, '缺 phase 字段 → 退回 NOT CONNECTED');

    // 接收服务没在监听（端口 0）→ 明确告诉用户
    eventsSocket.fire('data', '{"ev":"status","ended":false,"listeningPort":0}\n');
    t.eq(statuses[statuses.length - 1], ZH.receiver_down, '服务没在监听 → RECEIVER NOT RUNNING');

    // 同一文案不重复上传位图（refreshStatus 会被定时器频繁调用）
    var before = statuses.length;
    app.refreshStatus();
    t.eq(statuses.length, before, '文案没变就不重传位图');

    // 已连接 → 收起提示（画面交给视频）
    app.conn.state = 'connected';
    eventsSocket.fire('data', '{"ev":"status","ended":false,"listeningPort":41000}\n');
    t.eq(statuses[statuses.length - 1], null, 'connected 收起提示');
  } finally {
    net.connect = realConnect;
    delete require.cache[require.resolve('../src/app.js')];
  }
};
