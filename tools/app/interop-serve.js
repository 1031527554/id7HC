#!/usr/bin/env node
'use strict';
/**
 * interop-serve.js — 用应用侧真的 protocol.js 客户端连**正式模式** `--serve`，验证：
 *   ① 服务起来后编排器真的开了控制监听（应用收到 ev=listening）
 *   ② {"op":"status"} 得到状态报文（含 units/frames 计数）
 *   ③ {"op":"stop"} 让会话按协议收尾（应用收到 ev=ended，且带 reason）
 *
 *   node tools/app/interop-serve.js <control> <events>     # 端点可写 tcp:host:port 或 unix 路径
 */
const net = require('net');
const path = require('path');

const controlPath = process.argv[2];
const eventsPath = process.argv[3];
if (!controlPath || !eventsPath) {
    console.error('usage: node interop-serve.js <control> <events>');
    process.exit(2);
}

const protocol = require(path.join(__dirname, '..', '..', 'apps', 'hicar7_app', 'src', 'protocol.js'));

let checks = 0;
let failures = 0;
const ok = (cond, msg) => {
    checks += 1;
    if (cond) {
        console.log('  ok   ' + msg);
    } else {
        failures += 1;
        console.log('  FAIL ' + msg);
    }
};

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
const received = [];
events.on('message', (m) => received.push(m));

control.connect();
events.connect();

const state = { status_seen: null, ended_seen: null, listening: null };

function finish() {
    // 瞬时事件（listening）可能被后连上来的应用错过——所以判据是"事件或状态查询任一证明监听已开"。
    // 这正是 app-shell §3 里 "状态由服务侧的重连/查询补齐" 的落地方式。
    const statusPort = state.status_seen && Number(state.status_seen.listeningPort);
    const eventPort = state.listening && Number(state.listening.port);
    ok((statusPort > 0) || (eventPort > 0),
        '编排器开了控制监听（事件或 status.listeningPort；事件=' + eventPort + ', status=' + statusPort + '）');
    ok(statusPort > 0, 'status 报文带回监听端口（后连上来的应用也能查到）');
    ok(state.status_seen !== null, '{"op":"status"} 得到状态报文');
    if (state.status_seen !== null) {
        ok(state.status_seen.ev === 'status' && state.status_seen.ended === false,
            'status 报文说会话还没结束');
        ok(state.status_seen.units !== undefined && state.status_seen.frames !== undefined,
            'status 带 units/frames 计数（units=' + state.status_seen.units + ', frames=' +
            state.status_seen.frames + '）');
    }
    ok(state.ended_seen !== null, '{"op":"stop"} 之后会话按协议收尾（收到 ev=ended）');
    if (state.ended_seen !== null) {
        ok(typeof state.ended_seen.reason === 'string' && state.ended_seen.reason.length > 0,
            'ended 带原因（' + state.ended_seen.reason + '）');
    }
    // 输入通路：合法输入被转发（不打扰界面）；cancel 必须被丢弃并给出原因
    const cancelLogs = received.filter((m) => m.ev === 'log' && /cancel/i.test(m.text || ''));
    ok(cancelLogs.length === 1, 'cancel 输入被丢弃并回一条原因（收到 ' + cancelLogs.length + ' 条）');
    const inputLogs = received.filter((m) => m.ev === 'log' && /输入/.test(m.text || '') && !/cancel/i.test(m.text || ''));
    ok(inputLogs.length === 0, '合法输入不打扰界面（没有额外的输入 log）');
    ok(events.malformed === 0, '应用侧没有解出坏 JSON');
    // 事件里绝不能出现连接码之外的密钥字样（这里只做一个粗检查：不应含 16 进制长串）
    const dump = JSON.stringify(received);
    ok(!/[0-9a-f]{40,}/i.test(dump), '事件里没有长十六进制串（不像密钥外泄）');

    console.log('\n' + checks + ' checks, ' + failures + ' failures');
    console.log(failures === 0 ? 'interop-serve: OK' : 'interop-serve: FAILED');
    control.close();
    events.close();
    process.exit(failures === 0 ? 0 : 1);
}

setTimeout(() => control.send({ op: 'status' }), 400);
setTimeout(() => {
    // 合法输入：应被转发（本机没有手机，所以层会静默丢掉，但不该打扰界面）
    control.send({ op: 'input', input: { kind: 'finger', phase: 'move', id: 0, x: 0.4, y: 0.6 } });
}, 600);
setTimeout(() => {
    // 契约要求：cancel 必须丢弃，并如实回一条原因
    control.send({ op: 'input', input: { kind: 'finger', phase: 'cancel', id: 0, x: 0.4, y: 0.6 } });
}, 800);
setTimeout(() => {
    control.send({ op: 'stop' });
}, 1100);

const deadline = Date.now() + 12000;
(function watch() {
    for (const m of received) {
        if (m.ev === 'listening' && state.listening === null) state.listening = m;
        if (m.ev === 'status' && state.status_seen === null) state.status_seen = m;
        if (m.ev === 'ended' && state.ended_seen === null) state.ended_seen = m;
    }
    if (state.ended_seen !== null) return finish();
    if (Date.now() > deadline) return finish();
    setTimeout(watch, 100);
})();
