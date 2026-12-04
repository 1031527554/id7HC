#!/usr/bin/env node
'use strict';
/**
 * scenario-serve.js — 对 `--serve` 跑一段**固定脚本**（同样的 op、同样的顺序），
 * 把收到的事件序列打印成 JSON。配合 regression-serve.ps1 与 serve-baseline.json 做回归比对：
 * 服务行为一旦变化，事件序列或计数器就会与基线不符。
 *
 *   node tools/app/scenario-serve.js <control> <events>
 *
 * 退出码 0 = 脚本跑完且收到了 ended；其它 = 失败（缺事件/坏 JSON）。
 */
const net = require('net');
const path = require('path');

const controlPath = process.argv[2];
const eventsPath = process.argv[3];
if (!controlPath || !eventsPath) {
    console.error('usage: node scenario-serve.js <control> <events>');
    process.exit(2);
}

const protocol = require(path.join(__dirname, '..', '..', 'apps', 'hicar7_app', 'src', 'protocol.js'));
const factory = function (target) {
    if (target.indexOf('tcp:') === 0) {
        const rest = target.slice(4);
        const idx = rest.lastIndexOf(':');
        return net.connect({ host: rest.slice(0, idx), port: Number(rest.slice(idx + 1)) });
    }
    return net.connect(target);
};

const control = new protocol.SocketClient(factory, controlPath, 'control');
const events = new protocol.SocketClient(factory, eventsPath, 'events');
const seen = [];
let malformed = 0;

events.on('message', (m) => {
    // 只记事件名（字段随时序可能变），坏 JSON 由协议层计数
    if (m && typeof m.ev === 'string') seen.push(m.ev);
});

control.connect();
events.connect();

/* 固定脚本：8 条 op（3 条合法输入 + 1 条必被丢弃的 cancel + 2 条帧回执 + status + stop） */
const steps = [
    { at: 300, op: { op: 'status' } },
    { at: 450, op: { op: 'input', input: { kind: 'finger', phase: 'down', id: 0, x: 0.1, y: 0.2 } } },
    { at: 550, op: { op: 'input', input: { kind: 'finger', phase: 'move', id: 0, x: 0.3, y: 0.4 } } },
    { at: 650, op: { op: 'input', input: { kind: 'finger', phase: 'up', id: 0, x: 0.5, y: 0.6 } } },
    { at: 750, op: { op: 'input', input: { kind: 'finger', phase: 'cancel', id: 0, x: 0.5, y: 0.6 } } },
    { at: 850, op: { op: 'frameShown', seq: 1 } },
    { at: 950, op: { op: 'frameShown', seq: 2 } },
    { at: 1100, op: { op: 'stop' } }
];
for (const step of steps) {
    setTimeout(() => control.send(step.op), step.at);
}

setTimeout(() => {
    malformed = control.malformed + events.malformed;
    const result = {
        events: seen,
        malformed: malformed,
        sent: control.sent
    };
    console.log(JSON.stringify(result));
    const ok = malformed === 0 && seen.indexOf('ended') >= 0 && control.sent === steps.length;
    control.close();
    events.close();
    process.exit(ok ? 0 : 1);
}, 2200);
