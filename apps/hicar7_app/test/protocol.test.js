'use strict';

/** protocol.js 的单元测试：拆行器、编码、注入式 socket 客户端。 */
var protocol = require('../src/protocol.js');
var EventEmitter = require('events').EventEmitter;

/** 假 socket：记录写入，能注入 data/error/close。 */
function FakeSocket() {
  EventEmitter.call(this);
  this.written = [];
  this.ended = false;
}
FakeSocket.prototype = Object.create(EventEmitter.prototype);
FakeSocket.prototype.constructor = FakeSocket;
FakeSocket.prototype.write = function (s) {
  this.written.push(s);
  return true;
};
FakeSocket.prototype.end = function () {
  this.ended = true;
  this.emit('close');
};

module.exports = function (t) {
  t.eq(protocol.encodeMessage({ op: 'start' }), '{"op":"start"}\n', 'encode one line');

  // 拆行：半行、多行、CRLF、空行、坏 JSON
  var d = protocol.createDecoder();
  var r1 = d.push('{"a":1}\n{"b"');
  t.eq(r1.messages, [{ a: 1 }], 'complete line delivered');
  t.eq(r1.malformed, 0, 'no malformed yet');
  t.eq(r1.rest, '{"b"', 'partial line kept');
  var r2 = d.push(':2}\r\n\n{"c":3}\nnope\n');
  t.eq(r2.messages, [{ b: 2 }, { c: 3 }], 'rest completed, CRLF and empty line skipped');
  t.eq(r2.malformed, 1, 'bad JSON counted, not thrown');
  t.eq(d.leftover(), '', 'nothing left');

  // 客户端：连接、发送、收消息、关闭
  var sock = null;
  var client = new protocol.SocketClient(function () {
    sock = new FakeSocket();
    return sock;
  }, '/tmp/events.sock', 'events');
  var got = [];
  var closes = [];
  client.on('message', function (m) {
    got.push(m);
  });
  client.on('close', function (left) {
    closes.push(left);
  });
  t.eq(client.send({ op: 'x' }), false, 'send before connect is refused');
  client.connect();
  t.eq(client.send({ op: 'status' }), true, 'send after connect');
  t.eq(sock.written, ['{"op":"status"}\n'], 'written to socket');
  sock.emit('data', '{"ev":"pin","code":"654321"}\n');
  t.eq(got, [{ ev: 'pin', code: '654321' }], 'message delivered to handler');
  t.eq(client.sent, 1, 'sent counter');
  client.close();
  t.eq(sock.ended, true, 'socket ended');
  t.eq(closes.length, 1, 'close handler ran');
  t.eq(client.connected, false, 'not connected after close');

  // error 事件不抛
  var sock2 = null;
  var client2 = new protocol.SocketClient(function () {
    sock2 = new FakeSocket();
    return sock2;
  }, '/tmp/events.sock');
  var errors = [];
  client2.on('error', function (e) {
    errors.push(e && e.message);
  });
  client2.connect();
  sock2.emit('error', new Error('ENOENT'));
  t.eq(errors, ['ENOENT'], 'error surfaced to handler');

  // 路径常量与工厂
  t.eq(protocol.defaultPaths().control, '/run/hicar7-recv/control.sock', 'default control path');
  t.eq(typeof protocol.netFactory(require('net')), 'function', 'netFactory returns a factory');
};
