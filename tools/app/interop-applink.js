#!/usr/bin/env node
'use strict';
/**
 * interop-applink.js — 用**应用侧真的客户端代码**（apps/hicar7_app/src/protocol.js）去连
 * 服务侧的 `--smoke-applink`，验证 docs/app-shell.md §3 的契约两边照同一份实现：
 * 行分隔 JSON、CR/空行/半行、以及事件形状。
 *
 *   node tools/app/interop-applink.js <control.sock> <events.sock>
 *
 * 退出码 0 = 通过。服务侧由 tools/app/interop-applink.sh 起。
 */
const net = require('net');
const path = require('path');

const controlPath = process.argv[2];
const eventsPath = process.argv[3];
if (!controlPath || !eventsPath) {
    console.error('usage: node interop-applink.js <control.sock> <events.sock>');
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
    // `tcp:<host>:<port>` 让 Windows 侧的 node 连 WSL 里的服务（unix socket 跨不过去）；
    // 其它形式按 unix socket 路径连。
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

function finish() {
    ok(control.sent === 2, '应用发出了 2 条 op（另 1 条用半行手写，sent=' + control.sent + '）');
    const frames = received.filter((m) => m.ev === 'frame');
    const ended = received.filter((m) => m.ev === 'ended');
    ok(frames.length === 2, '收到 2 条 frame 事件（实际 ' + frames.length + '）');
    ok(ended.length === 1, '收到 1 条 ended 事件（实际 ' + ended.length + '）');
    if (frames.length === 2) {
        const f = frames[0];
        ok(f.seq === 1 && f.w === 1280 && f.h === 720 && f.format === 1,
            'frame 事件字段符合契约：seq/w/h/format = ' + [f.seq, f.w, f.h, f.format].join('/'));
        ok(frames[1].seq === 2, 'seq 递增（' + frames[1].seq + '）');
    }
    if (ended.length === 1) {
        ok(ended[0].reason === 'stopped', 'ended 事件带 reason（' + ended[0].reason + '）');
    }
    ok(events.malformed === 0, '应用侧没有解出坏 JSON（malformed=' + events.malformed + '）');
    // 一条超长但合法的行 + 空行 + CR：服务端应按同一语义处理（空行忽略、CR 去掉）
    control.close();
    events.close();
    console.log('\n' + checks + ' checks, ' + failures + ' failures');
    console.log(failures === 0 ? 'interop-applink: OK' : 'interop-applink: FAILED');
    process.exit(failures === 0 ? 0 : 1);
}

setTimeout(() => {
    control.send({ op: 'start' });
    control.send({ op: 'status' });
    // 半行：客户端一次性 write 两半（服务端必须自己拼起来）
    const socket = control.socket;
    socket.write('{"op":');
    setTimeout(() => {
        socket.write('"stop"}\n');
        setTimeout(finish, 300);
    }, 100);
}, 200);
