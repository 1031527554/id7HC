#!/usr/bin/env node
'use strict';
/**
 * regression-unix.js — 用**真实部署的传输**（unix socket，而不是联调时的 tcp）跑同一套回归基线。
 *
 * 为什么单独要有它：车机上应用连的是 `/run/hicar7-recv/{control,events}.sock`，而我们此前所有
 * 端到端验证都走 `tcp:`（因为 Windows↔WSL 的边界）。两者在权限、路径、残留 socket、umask 上
 * 完全不同 —— 这组用例就是补这一块，并且**在车机上也能直接跑**（不依赖 PowerShell）。
 *
 *   node tools/app/regression-unix.js [<hicar7-recv 路径>]
 *
 * 断言：socket 出现且权限 = 0666（否则另一个 uid 的应用连不上）、事件序列与计数器与
 * tools/build/serve-baseline.json 完全一致、结束退出码 0。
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

if (!fs.existsSync(BIN)) throw new Error('缺少服务二进制：' + BIN);

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'hicar7-unix-'));
const control = path.join(dir, 'control.sock');
const events = path.join(dir, 'events.sock');
const trust = path.join(dir, 'trust.bin');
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

console.log('==== unix socket 回归: ' + dir);
const child = spawnService(BIN, [
    '--serve', '--identity', identity, '--trust', trust,
    '--control', control, '--events', events, '--port', '41001',
    '--summary-json', summary
], { stdio: ['ignore', 'pipe', 'pipe'] });
let stderr = '';
child.stderr.on('data', (d) => { stderr += d.toString(); });

function waitFor(predicate, ms, what) {
    const deadline = Date.now() + ms;
    while (Date.now() < deadline) {
        if (predicate()) return true;
        cp.spawnSync(process.execPath, ['-e', 'setTimeout(()=>{},50)']); // 50ms（避免忙等）
    }
    console.log('  等待超时: ' + what);
    return false;
}

(async () => {
    const up = waitFor(() => fs.existsSync(control) && fs.existsSync(events), 10000, '两个 unix socket 出现');
    check('两个 unix socket 出现（/run 风格的路径）', up, control);
    if (!up) {
        if (stderr) console.log('---- stderr ----\n' + stderr);
        child.kill('SIGKILL');
        process.exit(1);
    }

    /* 权限：不是 0666 的话，另一个 uid 的应用连不上（这是我们踩过的坑） */
    const mode = fs.statSync(control).mode & 0o7777;
    check('control socket 权限 = 0666（别的 uid 也能连）', mode === 0o666, 'mode=' + mode.toString(8));

    /* 跑与 tcp 基线相同的 8 条 op */
    const seen = [];
    const client = new protocol.SocketClient(
        (target) => net.connect(target), control, 'control');
    const eventClient = new protocol.SocketClient(
        (target) => net.connect(target), events, 'events');
    eventClient.on('message', (m) => { if (m && typeof m.ev === 'string') seen.push(m.ev); });
    client.connect();
    eventClient.connect();

    const steps = [
        { at: 200, op: { op: 'status' } },
        { at: 320, op: { op: 'input', input: { kind: 'finger', phase: 'down', id: 0, x: 0.1, y: 0.2 } } },
        { at: 420, op: { op: 'input', input: { kind: 'finger', phase: 'move', id: 0, x: 0.3, y: 0.4 } } },
        { at: 520, op: { op: 'input', input: { kind: 'finger', phase: 'up', id: 0, x: 0.5, y: 0.6 } } },
        { at: 620, op: { op: 'input', input: { kind: 'finger', phase: 'cancel', id: 0, x: 0.5, y: 0.6 } } },
        { at: 720, op: { op: 'frameShown', seq: 1 } },
        { at: 820, op: { op: 'frameShown', seq: 2 } },
        { at: 1000, op: { op: 'stop' } }
    ];
    for (const step of steps) setTimeout(() => client.send(step.op), step.at);

    const exitCode = await new Promise((resolve) => {
        const timer = setTimeout(() => { child.kill('SIGKILL'); resolve('timeout'); }, 8000);
        child.on('exit', (code) => { clearTimeout(timer); resolve(code); });
    });

    check('服务在 stop 之后自行退出（退出码 0）', exitCode === 0, 'exit=' + exitCode);
    check('应用侧没有解出坏 JSON', client.malformed === 0 && eventClient.malformed === 0);
    check('事件序列与基线一致（' + BASELINE.events.join(',') + '）',
        seen.join(',') === BASELINE.events.join(','), '[' + seen.join(',') + ']');
    check('发出的 op 数 = 基线', client.sent === BASELINE.summary.ops, client.sent + ' vs ' + BASELINE.summary.ops);

    let actual = null;
    try {
        actual = JSON.parse(fs.readFileSync(summary, 'utf8'));
    } catch (e) {
        actual = null;
    }
    check('服务写出了摘要 JSON', actual !== null);
    if (actual) {
        const diffs = [];
        for (const key of Object.keys(BASELINE.summary)) {
            if (String(actual[key]) !== String(BASELINE.summary[key])) {
                diffs.push(key + ': 期望 ' + BASELINE.summary[key] + '，实际 ' + actual[key]);
            }
        }
        check('计数器与基线逐字段一致', diffs.length === 0, diffs.join('; ') || 'ok');
        console.log('  summary: ops=' + actual.ops + ' input_fwd=' + actual.input_forwarded +
            ' input_drop=' + actual.input_dropped + ' frame_ops=' + actual.frame_ops +
            ' events_sent=' + actual.events_sent + ' decoder=' + actual.decoder);
    }

    if (failed > 0 && stderr) console.log('---- stderr ----\n' + stderr);
    fs.rmSync(dir, { recursive: true, force: true });
    console.log(`\n${checks - failed} of ${checks} checks ok`);
    console.log(failed === 0 ? 'regression-unix: OK' : 'regression-unix: FAILED');
    process.exit(failed === 0 ? 0 : 1);
})();
