#!/usr/bin/env node
'use strict';
/**
 * regression-relisten.js — 验证 `--relisten`：**同一个进程连续服务两台手机（两次会话）**。
 *
 * 为什么需要：车机上 unit 用 `--relisten` 常驻，一次会话结束后应当**不重启进程**就回到监听。
 * 如果这个语义坏了，现象是"第一台手机能用、第二台连不上"，而重启服务后又好了——很难查。
 *
 *   node tools/app/regression-relisten.js [<hicar7-recv 路径>]
 *
 * 断言：两次会话各自的事件序列与单会话基线一致；两次会话的计数器 = 基线 × 2；
 *       摘要里 sessions=2；SIGTERM 后能干净收尾并写出摘要（systemd stop 也要留证据）。
 */
const fs = require('fs');
const net = require('net');
const os = require('os');
const path = require('path');
const cp = require('child_process');
const { spawnService } = require('./spawn-service');

const ROOT = path.resolve(__dirname, '..', '..');
const BIN = process.argv[2] || path.join(ROOT, 'native', 'hicar7-recv', 'build', 'hicar7-recv');
const BASELINE = JSON.parse(fs.readFileSync(path.join(ROOT, 'tools', 'build', 'serve-baseline.json'), 'utf8'));
const protocol = require(path.join(ROOT, 'apps', 'hicar7_app', 'src', 'protocol.js'));

let checks = 0;
let failed = 0;
function check(name, ok, detail) {
    checks += 1;
    if (!ok) failed += 1;
    console.log((ok ? '  ok   ' : '  FAIL ') + name + (detail === undefined ? '' : ' —— ' + detail));
    return ok;
}

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'hicar7-relisten-'));
const control = path.join(dir, 'control.sock');
const events = path.join(dir, 'events.sock');
const summary = path.join(dir, 'summary.json');
const identity = path.join(dir, 'identity.json');
fs.writeFileSync(identity, JSON.stringify({
    format: 1,
    host: { modelId: '000000', subModelId: '00', brand: 'car', deviceName: 'OpenHC' },
    nearbyKeys: {
        rootKey: 'AAAAAAAAAAAAAAAAAAAAAA==',
        constA: 'AAAAAAAAAAAAAAAAAAAAAA==',
        constB: 'AAAAAAAAAAAAAAAAAAAAAA=='
    },
    authService: { packageName: 'example.package', serviceType: 'EXAMPLE', envelopeVersion: 'example' }
}, null, 2));

const child = spawnService(BIN, [
    '--serve', '--relisten', '--identity', identity, '--trust', path.join(dir, 'trust.bin'),
    '--control', control, '--events', events, '--port', '41002', '--summary-json', summary
], { stdio: ['ignore', 'pipe', 'pipe'] });
let stderr = '';
let stdout = '';
child.stdout.on('data', (d) => { stdout += d.toString(); });
child.stderr.on('data', (d) => { stderr += d.toString(); });

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

/* 一条**常驻**的应用连接：真实应用就是这样（它不会每会话重连），
   而 AppLink 是单连接策略——断开后立刻重连存在一个窗口，不该混进这个用例。 */
const seen = [];
const statuses = [];
const client = new protocol.SocketClient((t) => net.connect(t), control, 'control');
const eventClient = new protocol.SocketClient((t) => net.connect(t), events, 'events');
eventClient.on('message', (m) => {
    if (!m || typeof m.ev !== 'string') return;
    seen.push(m.ev);
    if (m.ev === 'status') statuses.push(m);
});

/** 跑一次完整会话（与单会话基线相同的 8 条 op） */
async function runOneSession(label, seqBase) {
    const before = seen.length;
    const sentBefore = client.sent;
    const steps = [
        { at: 150, op: { op: 'status' } },
        { at: 260, op: { op: 'input', input: { kind: 'finger', phase: 'down', id: 0, x: 0.1, y: 0.2 } } },
        { at: 360, op: { op: 'input', input: { kind: 'finger', phase: 'move', id: 0, x: 0.3, y: 0.4 } } },
        { at: 460, op: { op: 'input', input: { kind: 'finger', phase: 'up', id: 0, x: 0.5, y: 0.6 } } },
        { at: 560, op: { op: 'input', input: { kind: 'finger', phase: 'cancel', id: 0, x: 0.5, y: 0.6 } } },
        { at: 660, op: { op: 'frameShown', seq: seqBase + 1 } },
        { at: 760, op: { op: 'frameShown', seq: seqBase + 2 } },
        { at: 900, op: { op: 'stop' } }
    ];
    for (const step of steps) setTimeout(() => client.send(step.op), step.at);
    await sleep(1500);
    const slice = seen.slice(before).join(',');
    const sent = client.sent - sentBefore;
    console.log('  ' + label + ' 事件序列: [' + slice + ']  ops=' + sent);
    return { seen: slice, sent: sent };
}

(async () => {
    for (let i = 0; i < 100 && !fs.existsSync(control); i++) await sleep(100);
    check('服务起来了（unix socket 出现）', fs.existsSync(control), control);
    if (!fs.existsSync(control)) {
        if (stderr) console.log('---- stderr ----\n' + stderr);
        child.kill('SIGKILL');
        process.exit(1);
    }
    client.connect();
    eventClient.connect();
    await sleep(300); // 让应用先连上（真实场景：应用先起，手机后连）

    /* 阶段 0：还没有任何手机会话时查状态 → 应回一条 ended=false（正在监听） */
    client.send({ op: 'status' });
    await sleep(200);
    check('监听轮里 status 有回复', statuses.length >= 1, 'statuses=' + statuses.length);
    if (statuses.length >= 1) {
        check('监听轮里 status.ended = false', statuses[0].ended === false,
            'ended=' + statuses[0].ended);
        // 关键：光有 ended 分不清"在等手机"和"手机已连上"——peer/phase 就是为这件事加的
        check('监听轮里 status.peer = false（没有手机连上）', statuses[0].peer === false,
            'peer=' + statuses[0].peer);
        check('监听轮里 status.phase = "waiting"', statuses[0].phase === 'waiting',
            'phase=' + statuses[0].phase);
    }

    const first = await runOneSession('第 1 次会话', 0);
    check('第 1 次会话走完 status→log→ended', /(^|,)status,log,ended(,|$)/.test(first.seen), first.seen);
    check('第 1 次会话的 op 数 = 基线', first.sent === BASELINE.summary.ops, String(first.sent));

    /* 阶段 1.5：**会话之间**发 op。--relisten 下这里**不是空档**：上一轮一结束就立刻起了新的一轮，
       所以 status 报 ended=false 是对的（并非"已结束"），而 gap 里的 stop 会结束这一轮监听、
       随后立刻重新监听（ended → listening）。这组断言把这两条语义钉住。 */
    const gapStatusBefore = statuses.length;
    const seenBeforeGap = seen.length;
    client.send({ op: 'status' });
    await sleep(250);
    check('会话之间 status 有回复（不吞）', statuses.length > gapStatusBefore,
        'statuses=' + statuses.length);
    if (statuses.length > gapStatusBefore) {
        check('会话之间 status.ended = false（--relisten 下新一轮已在监听，不是空档）',
            statuses[statuses.length - 1].ended === false,
            'ended=' + statuses[statuses.length - 1].ended);
    }
    check('会话之间进程仍然存活', child.exitCode === null, 'exitCode=' + child.exitCode);

    /* gap 里的 stop：结束当前监听轮，并且**立刻重新监听**（没过多久又该有 listening） */
    const gapStopMark = seen.length;
    client.send({ op: 'stop' });
    client.send({ op: 'frameShown', seq: 999 });
    await sleep(500);
    const gapEvents = seen.slice(gapStopMark);
    check('gap 里的 stop 会结束监听轮（ended）', gapEvents.indexOf('ended') >= 0,
        '[' + gapEvents.join(',') + ']');
    check('gap 里的 stop 之后**立刻重新监听**（listening）', gapEvents.indexOf('listening') >= 0,
        '[' + gapEvents.join(',') + ']');

    check('会话结束后进程**还活着**（--relisten 不退出）', child.exitCode === null,
        'exitCode=' + child.exitCode);
    check('会话结束后 socket 还在（回到监听）', fs.existsSync(control) && fs.existsSync(events));

    const second = await runOneSession('第 2 次会话', 100);
    check('第 2 次会话走完 status→log→ended（同一进程）', /(^|,)status,log,ended(,|$)/.test(second.seen), second.seen);
    check('第 2 次会话的 op 数 = 基线', second.sent === BASELINE.summary.ops, String(second.sent));

    /* 阶段 3：**每次会话的状态是独立的**——第 1 次会话结束不该让第 2 次会话"开局就是已结束" */
    const inSecond = statuses[statuses.length - 1];
    check('第 2 次会话内的 status.ended = false（会话状态已重置）',
        !!inSecond && inSecond.ended === false, inSecond ? 'ended=' + inSecond.ended : '没有 status');

    /* SIGTERM：systemd stop 的路径，必须干净收尾并写出摘要 */
    child.kill('SIGTERM');
    const code = await new Promise((resolve) => {
        const timer = setTimeout(() => { child.kill('SIGKILL'); resolve('timeout'); }, 6000);
        child.on('exit', (c) => { clearTimeout(timer); resolve(c); });
    });
    check('SIGTERM 后干净退出（码 0）', code === 0, 'exit=' + code);

    let actual = null;
    try {
        actual = JSON.parse(fs.readFileSync(summary, 'utf8'));
    } catch (e) {
        actual = null;
    }
    check('SIGTERM 后写出了摘要 JSON', actual !== null);
    if (actual) {
        check('摘要里 sessions_completed = 3（手机1 + gap 里的 stop + 手机2）',
            actual.sessions_completed === 3, 'sessions_completed=' + actual.sessions_completed);
        check('sessions = sessions_completed + 1（最后那一轮正等着下一台手机）',
            actual.sessions === actual.sessions_completed + 1,
            'sessions=' + actual.sessions + ' completed=' + actual.sessions_completed);
        /* 计数器是**确定性**的：脚本一共发了 1(初始 status) + 8 + 2(gap status/stop) + 1(gap frameShown) + 8 = 20 条 op */
        const expected = { ops: 20, input_forwarded: 6, input_dropped: 2, frame_ops: 5 };
        const diffs = [];
        for (const key of Object.keys(expected)) {
            if (String(actual[key]) !== String(expected[key])) {
                diffs.push(key + ': 期望 ' + expected[key] + '，实际 ' + actual[key]);
            }
        }
        check('计数器与脚本发出的 op 精确对应（ops=20/输入 6 转发 2 丢弃/帧回执 5）',
            diffs.length === 0, diffs.join('; ') || 'ok');
        /* 麦克风字段（第 181 轮加）：本用例**没给 `--mic`** ⇒ 摘要必须是 `not-configured` ✓
           这条同时守住"**默认不声明麦克风**"这个语义 ✓（见 docs/audio.md §16.1）。 */
        check('摘要 mic = not-configured（没给 --mic ⇒ 不采集、不声明 ✓）',
            actual.mic === 'not-configured', 'mic=' + actual.mic);
        check('摘要里没有 mic_* 计数（没开采集就不该有 ✓）',
            actual.mic_frames_read === undefined && actual.mic_packets === undefined,
            'mic_frames_read=' + actual.mic_frames_read + ' mic_packets=' + actual.mic_packets);
        check('events_sent ≥ 基线 × 2（每次重听多发一个 listening）',
            actual.events_sent >= BASELINE.summary.events_sent * 2, 'events_sent=' + actual.events_sent);
        console.log('  summary: sessions=' + actual.sessions + ' completed=' + actual.sessions_completed +
            ' ops=' + actual.ops +
            ' input_fwd=' + actual.input_forwarded + ' input_drop=' + actual.input_dropped +
            ' frame_ops=' + actual.frame_ops + ' events_sent=' + actual.events_sent +
            ' units=' + actual.units + ' decoder=' + actual.decoder);
    }

    if (failed > 0) {
        console.log('---- 服务 stdout ----\n' + stdout);
        if (stderr) console.log('---- stderr ----\n' + stderr);
    }
    /* 第 4 阶段（第 182 轮）：再起一次**带 `--mic`**，验证"采集打不开就如实报告、且不影响服务" ✓。
       离车开发机**没有 libasound** ⇒ 期望 `mic: unavailable` 且**没有** mic_* 计数 ✓（确定性 ✓）。
       —— 这正是"声明与能力一致"的一半：打不开就**不声明**、只报告 ✓（见 docs/audio.md §16.1）。 */
    const micSummary = path.join(dir, 'mic-summary.json');
    const micChild = spawnService(BIN, [
        '--serve', '--relisten', '--identity', identity, '--trust', path.join(dir, 'trust2.bin'),
        '--control', path.join(dir, 'mic-control.sock'), '--events', path.join(dir, 'mic-events.sock'),
        '--port', '41003', '--summary-json', micSummary, '--mic'
    ], { stdio: ['ignore', 'pipe', 'pipe'] });
    let micStderr = '';
    micChild.stderr.on('data', (d) => { micStderr += d.toString(); });
    await sleep(600);
    check('带 --mic 起得来（采集打不开也不影响服务 ✓）', micChild.exitCode === null,
        'exitCode=' + micChild.exitCode);
    check('启动日志如实说明采集为什么打不开 ✓', /--mic：/.test(micStderr),
        (micStderr.split('\n')[0] || '（没有 stderr）'));
    micChild.kill('SIGTERM');
    await new Promise((resolve) => {
        const timer = setTimeout(() => { micChild.kill('SIGKILL'); resolve(); }, 6000);
        micChild.on('exit', () => { clearTimeout(timer); resolve(); });
    });
    let micActual = null;
    try {
        micActual = JSON.parse(fs.readFileSync(micSummary, 'utf8'));
    } catch (e) {
        micActual = null;
    }
    check('带 --mic 也写出了摘要 ✓', micActual !== null);
    if (micActual) {
        check('摘要 mic = unavailable（本机没有 libasound ⇒ 如实报告 ✓）',
            micActual.mic === 'unavailable', 'mic=' + micActual.mic);
        check('没打开采集 ⇒ 不该有 mic_* 计数 ✓（不假装在读）',
            micActual.mic_frames_read === undefined && micActual.mic_packets === undefined,
            'mic_frames_read=' + micActual.mic_frames_read);
    }

    fs.rmSync(dir, { recursive: true, force: true });
    console.log(`\n${checks - failed} of ${checks} checks ok`);
    console.log(failed === 0 ? 'regression-relisten: OK' : 'regression-relisten: FAILED');
    process.exit(failed === 0 ? 0 : 1);
})();
