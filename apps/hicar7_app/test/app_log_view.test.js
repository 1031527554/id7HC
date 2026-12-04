'use strict';

/**
 * app.js 里"查看日志浮层"的测试：
 *   · 左上角**长按 2 秒**开关（短按不触发、热点外长按不触发、松手取消）；
 *   · 打开期间**触摸不回传手机**（绝不调 forwardInput），滑动只用来滚窗口；
 *   · `ev=logs` 的坏字段被丢弃、单条超长截断、环形数组最多 256 行、快照不重复堆叠；
 *   · 每秒轮询**只发 control**（events 方向的入站字节会被服务丢弃）；
 *   · 服务一直不回 logs 时显示 ASCII 提示（不是空白）。
 *
 * 长按判定挂在 tickAlive（250 ms 心跳）上，所以这里不需要等真实时间：把候选的
 * 时间戳往前拨再调 tickAlive 即可，测的就是真实阈值（LOG_HOLD_MS = 2000）。
 */
var protocol = require('../src/protocol.js');
var logDisplay = require('../src/log_display.js');

var HOLD_MS = 2000;

/** 假渲染器：记录 showLog/hideLog 的次数与最后一次位图。 */
function makeRenderer() {
  return {
    screen: { w: 640, h: 360 },
    shown: [],
    hidden: 0,
    showLog: function (bmp) { this.shown.push(bmp); return true; },
    hideLog: function () { this.hidden += 1; return true; },
    showPin: function () { return true; },
    hidePin: function () { return true; },
    showQr: function () { return true; },
    hideQr: function () { return true; },
    showStatus: function () { return true; },
    hideStatus: function () { return true; },
    frame: function () { return true; },
    alive: function () { return true; },
    close: function () {}
  };
}

function makeControl() {
  return {
    connected: true,
    sent: [],
    send: function (obj) { this.sent.push(obj); return true; },
    close: function () {}
  };
}

module.exports = function (t) {
  var HiCar7App = require('../src/app.js');
  var quiet = { info: function () {}, warn: function () {}, error: function () {} };

  function freshApp() {
    var app = new HiCar7App();
    app.log = quiet;
    app.renderer = makeRenderer();
    app.control = makeControl();
    return app;
  }

  function inputs(app) {
    return app.control.sent.filter(function (o) { return o.op === 'input'; });
  }
  function logQueries(app) {
    return app.control.sent.filter(function (o) { return o.op === 'logs'; });
  }
  /** 模拟长按：按下 → 把候选时间往前拨 → 走一次心跳（250 ms 心跳就是判定点）。 */
  function holdLong(app, x, y) {
    app.onRendererInput({ kind: 'finger', phase: 'down', id: 0, x: x, y: y });
    if (app.logHold) app.logHold.at = Date.now() - (HOLD_MS + 100);
    app.tickAlive();
  }

  /* ---------------- 长按开关 ---------------- */
  var app = freshApp();
  t.eq(typeof app.onRendererInput, 'function', 'app.js 有 onRendererInput');
  t.eq(app.logOpen, false, '初始不显示浮层');

  /* 短按：down + up，再走心跳 —— 不能开 */
  app.onRendererInput({ kind: 'finger', phase: 'down', id: 0, x: 10, y: 10 });
  app.onRendererInput({ kind: 'finger', phase: 'up', id: 0, x: 10, y: 10 });
  app.tickAlive();
  t.eq(app.logOpen, false, '短按不打开浮层');
  t.eq(logQueries(app).length, 0, '没打开就不要日志');
  t.eq(inputs(app).length, 2, '浮层关着时触摸照常回传手机');

  /* 按下但还没到 2 秒：不能开 */
  app.onRendererInput({ kind: 'finger', phase: 'down', id: 0, x: 10, y: 10 });
  app.tickAlive();
  t.eq(app.logOpen, false, '按下不足 2 秒不打开');
  app.onRendererInput({ kind: 'finger', phase: 'up', id: 0, x: 10, y: 10 });

  /* 长按 2 秒：开 */
  holdLong(app, 10, 10);
  t.eq(app.logOpen, true, '左上角长按 2 秒打开浮层');
  t.eq(logQueries(app).length, 1, '打开时立刻要了一次日志');
  t.eq(logQueries(app)[0].max, 200, '每次要 200 条');
  t.ok(app.logTimer !== null, '打开期间起了轮询定时器');
  t.eq(app.renderer.shown.length, 1, '打开时画了一屏');
  t.eq(app.renderer.shown[0].data.length, app.renderer.shown[0].width * app.renderer.shown[0].height * 4,
       '画的是一张合法位图');

  /* 再长按一次：关 */
  holdLong(app, 10, 10);
  t.eq(app.logOpen, false, '再长按一次关闭浮层');
  t.ok(app.logTimer === null, '关闭时停掉轮询');
  t.eq(app.renderer.hidden, 1, '关闭时收起位图');

  /* 热点之外长按：不开（用相对区域判定：640×0.18 / 360×0.18） */
  holdLong(app, 400, 300);
  t.eq(app.logOpen, false, '左上角热点之外长按不打开');
  t.eq(app.logHold, null, '判定后清掉候选');

  /* 只按出热点、再移进来也不算（down 的位置决定） */
  app.onRendererInput({ kind: 'finger', phase: 'down', id: 0, x: 400, y: 300 });
  app.onRendererInput({ kind: 'finger', phase: 'move', id: 0, x: 5, y: 5 });
  app.onRendererInput({ kind: 'finger', phase: 'up', id: 0, x: 5, y: 5 });
  app.tickAlive();
  t.eq(app.logOpen, false, '按住后移进热点不算长按（判定看 down 的位置）');

  /* ---------------- 打开期间：触摸不回传、滑动滚窗口 ---------------- */
  var app2 = freshApp();
  for (var i = 0; i < 20; i++) app2.logLines.push('L' + i);
  holdLong(app2, 10, 10);
  t.eq(app2.logOpen, true, '第二组：浮层已打开');
  app2.control.sent.length = 0;

  app2.onRendererInput({ kind: 'finger', phase: 'down', id: 0, x: 300, y: 200 });
  app2.onRendererInput({ kind: 'finger', phase: 'move', id: 0, x: 300, y: 220 });
  app2.onRendererInput({ kind: 'finger', phase: 'up', id: 0, x: 300, y: 220 });
  app2.onRendererInput({ kind: 'touch', phase: 'down', x: 100, y: 100 });
  app2.onRendererInput({ kind: 'touch', phase: 'up', x: 100, y: 100 });
  t.eq(inputs(app2).length, 0, '浮层打开期间触摸**不回传手机**');
  t.eq(app2.logOpen, true, '滑动不会把浮层关掉');

  var rows = app2.logLayout().rows;
  t.ok(rows >= 1, '浮层正文行数按屏幕算出来（' + rows + ' 行）');
  var beforeWindow = app2.logWindow(rows);
  var beforeShown = app2.renderer.shown.length;
  app2.onRendererInput({ kind: 'finger', phase: 'down', id: 0, x: 300, y: 300 });
  app2.onRendererInput({ kind: 'finger', phase: 'move', id: 0, x: 300, y: 300 + 3 * 40 });  /* 往下拖 120px */
  var afterWindow = app2.logWindow(rows);
  t.eq(app2.logScroll, 3, '往下拖 120px 滚 3 行（每行 40px）');
  t.ok(afterWindow[afterWindow.length - 1] !== beforeWindow[beforeWindow.length - 1],
       '滑动后可见窗口变了（最新一行让位给更旧的）');
  t.eq(afterWindow[afterWindow.length - 1], beforeWindow[beforeWindow.length - 1 - 3],
       '窗口整体往回滚 3 行');
  t.ok(app2.renderer.shown.length > beforeShown, '滑动后重画了位图');

  /* 往回拖（手指向上）滚回最新 */
  app2.onRendererInput({ kind: 'finger', phase: 'move', id: 0, x: 300, y: 300 + 3 * 40 - 3 * 40 });
  t.eq(app2.logScroll, 0, '反向滑动滚回最新');

  /* 边界：滚不出范围 */
  t.eq(app2.scrollLog(-5), 0, '往前滚不低于 0');
  t.eq(app2.scrollLog(9999), app2.logLines.length - 1, '往后滚不超过日志条数-1');

  app2.closeLog();
  t.ok(app2.logTimer === null, '测试后清掉定时器（不留后台 interval）');

  /* ---------------- ev=logs：校验、截断、环形数组、快照去重 ---------------- */
  var app3 = freshApp();
  t.eq(app3.handleServiceEvent({ ev: 'logs' }), undefined, '缺 lines 的事件什么都不做（也不抛）');
  t.eq(app3.logLines.length, 0, '缺字段不写入');
  t.eq(app3.logMeta.seen, false, '缺字段不算"服务支持日志"');

  app3.onServiceEvent({ ev: 'logs', lines: 'not-an-array', count: 3 });
  t.eq(app3.logLines.length, 0, 'lines 不是数组时什么都不做');

  app3.onServiceEvent({ ev: 'logs', lines: [1, null, {}, 'ok', true], count: 5, capacity: 512, evicted: 2 });
  t.eq(app3.logLines.length, 1, '非字符串条目被丢弃，只留字符串');
  t.eq(app3.logLines[0], 'ok', '留下的是那条字符串');
  t.eq(app3.logMeta.count, 5, '记下 count');
  t.eq(app3.logMeta.capacity, 512, '记下 capacity');
  t.eq(app3.logMeta.evicted, 2, '记下 evicted');
  t.eq(app3.logHeaderText(), '5/512', '表头后缀 = count/capacity');

  app3.onServiceEvent({ ev: 'logs', lines: ['x'.repeat(1000)], count: 6, capacity: 512 });
  var longLine = app3.logLines[app3.logLines.length - 1];
  t.eq(longLine.length, 400, '单条超长日志截断到 400 字符');
  t.eq(longLine.charAt(0), 'x', '截断保留开头');

  /* 最多取 200 条 */
  var many = [];
  for (var n = 0; n < 300; n++) many.push('line ' + n);
  var app4 = freshApp();
  app4.onServiceEvent({ ev: 'logs', lines: many, count: 300, capacity: 256 });
  t.eq(app4.logLines.length, 200, '一次最多取 200 条');
  t.eq(app4.logLines[0], 'line 0', '取的是窗口前 200 条');
  t.eq(app4.logLines[199], 'line 199', '第 200 条在');

  /* 环形数组上限 256：多次不同窗口也不会无限增长 */
  var app5 = freshApp();
  for (var r = 0; r < 5; r++) {
    var win = [];
    for (var q = 0; q < 200; q++) win.push('w' + r + '-' + q);
    app5.onServiceEvent({ ev: 'logs', lines: win, count: 1000 + r, capacity: 1000 });
  }
  t.eq(app5.logLines.length, 256, '应用侧环形数组最多 256 行');
  t.eq(app5.logLines[255], 'w4-199', '保留的是最新的行');

  /* 服务每秒回同一批快照：不能重复堆叠 */
  var app6 = freshApp();
  var snap = ['a', 'b', 'c'];
  app6.onServiceEvent({ ev: 'logs', lines: snap, count: 3, capacity: 256 });
  app6.onServiceEvent({ ev: 'logs', lines: snap, count: 3, capacity: 256 });
  app6.onServiceEvent({ ev: 'logs', lines: snap, count: 3, capacity: 256 });
  t.eq(app6.logLines.length, 3, '重复的快照不会被反复堆叠');
  /* 窗口往前推进：只追加新出现的尾部 */
  app6.onServiceEvent({ ev: 'logs', lines: ['b', 'c', 'd'], count: 4, capacity: 256 });
  t.eq(app6.logLines.length, 4, '重叠窗口只追加新行');
  t.eq(app6.logLines[3], 'd', '新行在最后');
  /* 完全对不上的窗口（服务重启）：整体追加，不丢历史 */
  app6.onServiceEvent({ ev: 'logs', lines: ['x', 'y'], count: 2, capacity: 256 });
  t.eq(app6.logLines.length, 6, '找不到重叠时整体追加');

  /* 坏事件绝不抛（沿用 onServiceEvent 的兜底） */
  var badEvents = [
    { ev: 'logs', lines: [] },
    { ev: 'logs', lines: [undefined, NaN, function () {}] },
    { ev: 'logs', lines: null, count: {}, capacity: [] },
    { ev: 'logs', lines: ['ok'], count: 'x', capacity: null, evicted: -5 }
  ];
  var threw = null;
  for (var b = 0; b < badEvents.length; b++) {
    try {
      app6.onServiceEvent(badEvents[b]);
    } catch (e) {
      threw = { at: b, message: e && e.message };
      break;
    }
  }
  t.eq(threw, null, '坏 logs 事件不得抛（' + (threw ? '第 ' + threw.at + ' 条：' + threw.message : 'ok') + '）');
  t.eq(app6.logMeta.count, 6, 'count 解析不出来时退回已存行数（不写 NaN）');
  t.eq(app6.logMeta.evicted, 0, 'evicted 负数被夹到 0');

  /* ---------------- 服务不回 logs：显示 ASCII 提示 ---------------- */
  var app7 = freshApp();
  app7.openLog();
  var box7 = app7.logLayout();
  var expected = logDisplay.renderLines(['NO LOGS FROM SERVICE'], {
    width: box7.width, rows: box7.rows, header: '', scale: 1
  });
  var drawn = app7.renderer.shown[app7.renderer.shown.length - 1];
  t.ok(drawn.data.equals(expected.data), '服务不回日志时画出 "NO LOGS FROM SERVICE"（不是空白）');
  t.eq(app7.logHeaderText(), '', '服务没回过 logs 时表头只有 BETA LOG');

  /* 服务回过 logs 但是空的：换成 "NO LOG LINES" */
  app7.onServiceEvent({ ev: 'logs', lines: [], count: 0, capacity: 256 });
  var box7b = app7.logLayout();
  var expected2 = logDisplay.renderLines(['NO LOG LINES'], {
    width: box7b.width, rows: box7b.rows, header: '0/256', scale: 1
  });
  t.ok(app7.renderer.shown[app7.renderer.shown.length - 1].data.equals(expected2.data),
       '服务报空日志时画出 "NO LOG LINES" 与 BETA 表头');

  /* 有日志时画的就是窗口内容（表头带 count/capacity） */
  app7.onServiceEvent({ ev: 'logs', lines: ['hello', '中文行'], count: 2, capacity: 256 });
  var box7c = app7.logLayout();
  var expected3 = logDisplay.renderLines(['hello', '中文行'], {
    width: box7c.width, rows: box7c.rows, header: '2/256', scale: 1
  });
  t.ok(app7.renderer.shown[app7.renderer.shown.length - 1].data.equals(expected3.data),
       '有日志时画窗口内容（中英混排 + BETA 表头）');
  app7.closeLog();

  /* 内容没变就不重传位图（renderLines 是确定性的：同样窗口同样字节） */
  var app9 = freshApp();
  app9.openLog();
  var drawnNoLogs = app9.renderer.shown.length;
  t.eq(drawnNoLogs, 1, '打开时画了一次 "NO LOGS FROM SERVICE"');
  app9.onServiceEvent({ ev: 'logs', lines: ['same'], count: 1, capacity: 256 });
  var afterFirst = app9.renderer.shown.length;
  t.ok(afterFirst > drawnNoLogs, '来了第一批日志就重画');
  app9.onServiceEvent({ ev: 'logs', lines: ['same'], count: 1, capacity: 256 });
  app9.onServiceEvent({ ev: 'logs', lines: ['same'], count: 1, capacity: 256 });
  t.eq(app9.renderer.shown.length, afterFirst, '同一批快照重复回来时不重传位图');
  app9.closeLog();
  app9.openLog();
  t.ok(app9.renderer.shown.length > afterFirst, '重开一次仍然重新画（收起时位图没了）');
  app9.closeLog();

  /* ---------------- 浮层不因状态刷新而消失 ---------------- */
  var app8 = freshApp();
  app8.openLog();
  var hiddenBefore = app8.renderer.hidden;
  app8.conn.apply('start');
  app8.refreshStatus();
  app8.receiverStatus = { ended: false, peer: false, phase: 'waiting', listeningPort: 41000 };
  app8.refreshStatus();
  app8.conn.state = 'connected';
  app8.refreshStatus();
  app8.tickAlive();
  t.eq(app8.renderer.hidden, hiddenBefore, '状态刷新不会收起日志浮层');
  t.eq(app8.logOpen, true, '刷新后浮层仍是打开的');

  /* ---------------- 关闭应用：清定时器、收浮层 ---------------- */
  app8.onShutdown('test');
  t.ok(app8.logTimer === null, '关闭应用时停掉日志轮询');
  t.eq(app8.logOpen, false, '关闭应用时浮层关掉');
  t.ok(app8.renderer.hidden > hiddenBefore, '关闭应用时收起位图');

  /* ---------------- 每秒轮询只发 control（用假 socket 看真实写入路径） ---------------- */
  var net = require('net');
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
  FakeSocket.prototype.write = function (text) { writes.push({ path: this.path, text: text }); return true; };
  FakeSocket.prototype.end = function () {};
  net.connect = function (path) {
    var socket = new FakeSocket(path);
    opened.push({ path: path, socket: socket });
    return socket;
  };
  try {
    delete require.cache[require.resolve('../src/app.js')];
    var FreshApp = require('../src/app.js');
    var live = new FreshApp();
    live.log = quiet;
    live.connectControl();
    var paths = protocol.defaultPaths();
    t.eq(opened.length, 2, '连了两条 socket（control + events）');

    writes.length = 0;
    live.openLog();                                   /* 打开时立刻发一次 logs */
    t.ok(live.logTimer !== null, '轮询定时器已起');
    var controlWrites = writes.filter(function (w) { return w.path === paths.control; });
    var eventWrites = writes.filter(function (w) { return w.path === paths.events; });
    t.eq(controlWrites.length, 1, '打开时在 control 上发了一条 op');
    t.eq(JSON.parse(controlWrites[0].text).op, 'logs', '发的是 logs 查询');
    t.eq(JSON.parse(controlWrites[0].text).max, 200, '带 max=200');
    t.eq(eventWrites.length, 0, '**没有**把 logs 发到 events（服务会丢弃）');

    writes.length = 0;
    live.pollLogs();                                  /* 定时器每秒做的就是这一下 */
    var polled = writes.filter(function (w) { return w.path === paths.control; });
    t.eq(polled.length, 1, '每秒轮询发一条 op');
    t.eq(JSON.parse(polled[0].text).op, 'logs', '轮询还是 logs');
    t.eq(writes.filter(function (w) { return w.path === paths.events; }).length, 0,
         '轮询期间 events 上一个字节都没写');

    live.closeLog();
    t.ok(live.logTimer === null, '关闭后不再轮询');
  } finally {
    net.connect = realConnect;
    delete require.cache[require.resolve('../src/app.js')];
  }
};
