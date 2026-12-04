/**
 * protocol.js — 与原生服务之间的行分隔 JSON 协议（纯逻辑 + 可注入的 socket）
 *
 * 车机上是 Node 8.16.2：不能用可选链、??、BigInt、catch 无绑定 等。
 * 编码与拆行是纯函数，便于离线单测；socket 由外部注入（`factory`），测试里给假实现。
 */
'use strict';

var os = require('os');

var DEFAULT_CONTROL = '/run/hicar7-recv/control.sock';
var DEFAULT_EVENTS = '/run/hicar7-recv/events.sock';

/** 一行一条 JSON，行尾 \n；对象必须可序列化。 */
function encodeMessage(obj) {
  return JSON.stringify(obj) + '\n';
}

/**
 * 增量拆行器：TCP 上可能出现半行或一次多行。
 * 返回 {lines, rest}；空行与 CR 被忽略；**坏 JSON 不抛**，作为 {error} 计数返回（协议错误不应打死应用）。
 */
function createDecoder() {
  var buffer = '';
  return {
    push: function (chunk) {
      buffer += String(chunk);
      var out = [];
      var bad = 0;
      var idx = buffer.indexOf('\n');
      while (idx >= 0) {
        var line = buffer.slice(0, idx);
        buffer = buffer.slice(idx + 1);
        if (line.length && line.charAt(line.length - 1) === '\r') {
          line = line.slice(0, -1);
        }
        if (line.length) {
          try {
            out.push(JSON.parse(line));
          } catch (e) {
            bad += 1;
          }
        }
        idx = buffer.indexOf('\n');
      }
      return { messages: out, malformed: bad, rest: buffer };
    },
    /** 连接关闭时残留的半行（通常说明对端被截断）。 */
    leftover: function () {
      return buffer;
    }
  };
}

/**
 * 控制/事件 socket 客户端。
 * factory(path) 返回一个类 net.Socket 的对象：on('data'|'error'|'close', fn)、write(str)、end()。
 */
function SocketClient(factory, path, kind) {
  this.factory = factory;
  this.path = path;
  this.kind = kind || 'control';
  this.socket = null;
  this.decoder = createDecoder();
  this.handlers = { message: [], error: [], close: [] };
  this.connected = false;
  this.malformed = 0;
  this.sent = 0;
}

SocketClient.prototype.on = function (name, fn) {
  if (this.handlers[name]) this.handlers[name].push(fn);
  return this;
};

SocketClient.prototype._emit = function (name, a, b) {
  var list = this.handlers[name] || [];
  for (var i = 0; i < list.length; i++) list[i](a, b);
};

SocketClient.prototype.connect = function () {
  var self = this;
  this.socket = this.factory(this.path);
  this.socket.on('data', function (chunk) {
    var r = self.decoder.push(chunk);
    self.malformed += r.malformed;
    for (var i = 0; i < r.messages.length; i++) self._emit('message', r.messages[i]);
  });
  this.socket.on('error', function (err) {
    self._emit('error', err);
  });
  this.socket.on('close', function () {
    self.connected = false;
    self._emit('close', self.decoder.leftover());
  });
  this.connected = true;
  return this;
};

/** 发一条消息；未连接时返回 false（不排队：状态由服务侧的重连/查询补齐）。 */
SocketClient.prototype.send = function (obj) {
  if (!this.socket || !this.connected) return false;
  this.socket.write(encodeMessage(obj));
  this.sent += 1;
  return true;
};

SocketClient.prototype.close = function () {
  if (this.socket) this.socket.end();
  this.connected = false;
};

function defaultPaths() {
  return { control: DEFAULT_CONTROL, events: DEFAULT_EVENTS };
}

/** 便捷工厂：把 net 模块包成 factory（生产路径用；测试不调它）。 */
function netFactory(net) {
  return function (path) {
    return net.connect(path);
  };
}

module.exports = {
  DEFAULT_CONTROL: DEFAULT_CONTROL,
  DEFAULT_EVENTS: DEFAULT_EVENTS,
  encodeMessage: encodeMessage,
  createDecoder: createDecoder,
  SocketClient: SocketClient,
  defaultPaths: defaultPaths,
  netFactory: netFactory,
  EOL: os.EOL
};
