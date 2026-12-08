#!/usr/bin/env node
'use strict';
/**
 * check-logs-op.js — 端到端验证应用的 `{"op":"logs"}`：**服务真的能把最近日志交给应用**。
 *
 * 为什么需要：应用侧的"查看日志"浮层（左上角长按 2 秒）全靠这个 op。它坏了的话，症状是
 * "屏幕上看不到日志"，而车机上没法像离车这样调试 ⇒ 必须有**真起服务 + 真走 socket** 的判据。
 *
 *   node tools/app/check-logs-op.js [<hicar7-recv 路径>]
 *
 * 断言（全部走真进程、真 unix socket）：
 *   · 回包 `ev=logs`；`lines` 是字符串数组；`count === lines.length` 且不超过要的数量；
 *   · 至少一行含 `serving on`（证明环形缓冲真的抓到了服务启动日志，而不是空表）；
 *   · 行首带 `HH:MM:SS ` 前缀；`capacity = 256`；`evicted/truncated` 是非负数字；
 *   · `max` 边界：`0` 至少回 1 行、`99999` 不超过 200 行、**坏值（字符串）不致命**（回默认，不崩）。
 */
const fs = require('fs');
const net = require('net');
const os = require('os');
const path = require('path');
const cp = require('child_process');
const { spawnService } = require('./spawn-service');

const ROOT = path.resolve(__dirname, '..', '..');
const BIN = process.argv[2] || path.join(ROOT, 'native', 'hicar7-recv', 'build', 'hicar7-recv');
const protocol = require(path.join(ROOT, 'apps', 'hicar7_app', 'src', 'protocol.js'));

let checks = 0;
let failed = 0;
function check(name, ok, detail) {
  checks += 1;
  if (!ok) failed += 1;
  console.log((ok ? '  ok   ' : '  FAIL ') + name + (detail === undefined ? '' : ' —— ' + detail));
  return ok;
}

const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'hicar7-logsop-'));
const control = path.join(dir, 'control.sock');
const events = path.join(dir, 'events.sock');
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
  '--serve', '--identity', identity, '--trust', path.join(dir, 'trust.bin'),
  '--control', control, '--events', events, '--port', '41004'
], { stdio: ['ignore', 'pipe', 'pipe'] });
let stdout = '';
let stderr = '';
child.stdout.on('data', (d) => { stdout += d.toString(); });
child.stderr.on('data', (d) => { stderr += d.toString(); });

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

const logEvents = [];
const client = new protocol.SocketClient((t) => net.connect(t), control, 'control');
const eventClient = new protocol.SocketClient((t) => net.connect(t), events, 'events');
eventClient.on('message', (m) => {
  if (m && m.ev === 'logs') logEvents.push(m);
});

/** 发一条 op 并等一条新的 logs 回包（服务没回就返回 null —— 断言会如实报出来）。 */
async function askLogs(op, timeoutMs) {
  const before = logEvents.length;
  client.send(op);
  const deadline = Date.now() + (timeoutMs || 3000);
  while (Date.now() < deadline) {
    if (logEvents.length > before) return logEvents[logEvents.length - 1];
    await sleep(25);
  }
  return null;
}

(async () => {
  try {
    // 等服务把两个 socket 建起来（不探活：探活会顶掉应用连接，见 serve.md 的教训）
    let ready = false;
    for (let i = 0; i < 100; i++) {
      if (fs.existsSync(control) && fs.existsSync(events)) { ready = true; break; }
      await sleep(50);
    }
    check('服务起来了（control/events socket 出现）', ready, dir);
    // 必须显式 connect（SocketClient 不会自己连；见 regression-relisten.js 同样的写法）
    client.connect();
    eventClient.connect();
    await sleep(150);

    const first = await askLogs({ op: 'logs', max: 5 });
    check('`{"op":"logs","max":5}` 有回包', first !== null);
    if (first) {
      check('回包 ev = logs', first.ev === 'logs');
      check('lines 是数组', Array.isArray(first.lines));
      const lines = Array.isArray(first.lines) ? first.lines : [];
      check('lines 全是字符串', lines.every((l) => typeof l === 'string'),
        'types=' + lines.map((l) => typeof l).join(','));
      check('count === lines.length', first.count === lines.length,
        'count=' + first.count + ' len=' + lines.length);
      check('max=5 被遵守（1..5 行）', lines.length >= 1 && lines.length <= 5, 'len=' + lines.length);
      check('至少一行是服务启动日志（serving on）',
        lines.some((l) => l.indexOf('serving on') !== -1),
        JSON.stringify(lines.slice(-2)));
      check('行首带 HH:MM:SS 前缀', lines.every((l) => /^\d{2}:\d{2}:\d{2} /.test(l)),
        JSON.stringify(lines[0] || ''));
      check('capacity = 256', first.capacity === 256, 'capacity=' + first.capacity);
      check('evicted / truncated 是非负数字',
        typeof first.evicted === 'number' && first.evicted >= 0 &&
        typeof first.truncated === 'number' && first.truncated >= 0,
        'evicted=' + first.evicted + ' truncated=' + first.truncated);
    }

    const zero = await askLogs({ op: 'logs', max: 0 });
    check('max=0 至少回 1 行（0 被钳到 1）',
      zero !== null && Array.isArray(zero.lines) && zero.lines.length >= 1,
      zero === null ? 'no reply' : 'len=' + zero.lines.length);

    const huge = await askLogs({ op: 'logs', max: 99999 });
    check('max=99999 被钳到 ≤200 行',
      huge !== null && Array.isArray(huge.lines) && huge.lines.length <= 200,
      huge === null ? 'no reply' : 'len=' + huge.lines.length);

    const bad = await askLogs({ op: 'logs', max: 'not-a-number' });
    check('坏值 max 不致命（回默认，服务不崩）',
      bad !== null && Array.isArray(bad.lines) && bad.lines.length >= 1,
      bad === null ? 'no reply' : 'len=' + bad.lines.length);
    check('坏值之后进程仍存活', child.exitCode === null, 'exitCode=' + child.exitCode);

    // 服务在监听 stdout 上仍然照旧打印（日志收口没有改动标准输出）
    check('标准输出仍有 serving on（harness 依赖的原文没变）',
      stdout.indexOf('serving on') !== -1, JSON.stringify(stdout.split('\n')[0] || ''));
  } catch (err) {
    check('用例自身没有抛异常', false, String(err && err.message));
  } finally {
    try { child.kill('SIGTERM'); } catch (e) { /* 收尾失败不影响判据 */ }
    await sleep(300);
    try { if (child.exitCode === null) child.kill('SIGKILL'); } catch (e) { /* 同上 */ }
    try { fs.rmSync(dir, { recursive: true, force: true }); } catch (e) { /* 同上 */ }
  }

  console.log('');
  console.log('check-logs-op: ' + checks + ' checks, ' + failed + ' failures');
  if (failed > 0 && stderr) console.log('  stderr(末尾 200 字): ' + stderr.slice(-200));
  process.exit(failed === 0 ? 0 : 1);
})();
