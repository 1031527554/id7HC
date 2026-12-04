#!/usr/bin/env node
'use strict';
/**
 * soak-serve.js — 持续向 `--serve` 查询状态，用来做"长时间运行"回归：
 *   · 每 200 ms 发一次 {"op":"status"}，统计回包数；
 *   · 结束时报"回复率"与最后一次的计数；
 *   · 回复率 < 95% 或一次都没回 → 退出码 1。
 * 与 soak-serve.ps1 配合：脚本负责起服务、采样 RSS、断言不增长。
 *
 *   node tools/app/soak-serve.js <control> <events> <seconds>
 */
const net = require('net');
const path = require('path');

const controlPath = process.argv[2];
const eventsPath = process.argv[3];
const seconds = Number(process.argv[4] || 20);
// status（默认）：只轮询状态；waiting：模拟"应用连着、手机始终不来"——同时断言**绝不会**收到 ended，
// 且每次 status 都如实说"在等手机"（peer=false / phase=waiting）。
const mode = process.argv[5] || 'status';
if (!controlPath || !eventsPath) {
    console.error('usage: node soak-serve.js <control> <events> <seconds> [status|waiting]');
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
let replies = 0;
let sent = 0;
let lastStatus = null;
let malformed = 0;
let badFrames = 0;
let endedEvents = 0;
let badPhase = 0;

events.on('message', (m) => {
    if (m.ev === 'status') {
        replies += 1;
        lastStatus = m;
        if (mode === 'waiting') {
            // 没手机时服务应当一直说"在等手机"；出现 ended 或别的 phase 都算异常
            if (m.ended !== false || m.peer !== false || m.phase !== 'waiting') badPhase += 1;
        }
    } else if (m.ev === 'ended') {
        endedEvents += 1;
    } else if (m.ev === 'frame') {
        // soak 期间不会有真画面（没有解码器）；真来了也算异常，记下来
        const w = Number(m.w);
        const h = Number(m.h);
        if (!(w > 0) || !(h > 0)) badFrames += 1;
    }
});

control.connect();
events.connect();

let inputs = 0;
const interval = setInterval(() => {
    sent += 1;
    control.send({ op: 'status' });
    if (mode === 'waiting' && sent % 5 === 0) {
        // 手机没来时应用仍可能点来点去：这些输入不该把服务搞乱（会话层会按"未投影"处理）
        inputs += 1;
        control.send({ op: 'input', input: { kind: 'finger', phase: 'down', id: 0, x: 0.5, y: 0.5 } });
    }
}, 200);

setTimeout(() => {
    clearInterval(interval);
    malformed = control.malformed + events.malformed;
    const rate = sent === 0 ? 0 : replies / sent;
    console.log('  sent=' + sent + ' replies=' + replies + ' rate=' + (rate * 100).toFixed(1) + '%' +
        ' malformed=' + malformed + ' bad_frames=' + badFrames +
        ' ended=' + endedEvents + ' bad_phase=' + badPhase + ' inputs=' + inputs);
    if (lastStatus) {
        console.log('  last status: ended=' + lastStatus.ended + ' peer=' + lastStatus.peer +
            ' phase=' + lastStatus.phase + ' listeningPort=' + lastStatus.listeningPort +
            ' units=' + lastStatus.units + ' frames=' + lastStatus.frames + ' ops=' + lastStatus.ops);
    }
    const ok = sent > 0 && rate >= 0.95 && malformed === 0 && badFrames === 0 &&
        (mode !== 'waiting' || (endedEvents === 0 && badPhase === 0));
    console.log(ok ? 'soak-serve: OK' : 'soak-serve: FAILED');
    control.close();
    events.close();
    process.exit(ok ? 0 : 1);
}, Math.max(1000, seconds * 1000));
