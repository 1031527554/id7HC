// SPDX-License-Identifier: GPL-3.0-only
// 只读校验：服务向应用报告的 `status` 里必须带**配对二维码载荷**与"给不出时的原因"。
// 用法： node tools/app/check-pairing-status.js <身份文件> [额外参数...]
//   不带额外参数时用 --pin 123456 --bluetooth AA:BB:CC:DD:EE:FF（应当**给得出**载荷）；
//   传 --no-pin 时不给 --pin（应当**给不出**并说明原因）。
// 退出码是判据：0 = 通过。
const net = require('net');
const os = require('os');
const path = require('path');
const fs = require('fs');
const { spawnService } = require('./spawn-service');

const identityPath = process.argv[2];
const bare = process.argv.includes('--no-pin');
if (!identityPath) {
  console.error('用法: node check-pairing-status.js <身份文件> [--no-pin]');
  process.exit(2);
}

const repo = path.resolve(__dirname, '..', '..');
const binary = path.join(repo, 'native', 'hicar7-recv', 'build', 'hicar7-recv');
const control = path.join(os.tmpdir(), 'hicar7-qr-' + process.pid + '.sock');
const events = path.join(os.tmpdir(), 'hicar7-qr-' + process.pid + '.events.sock');
for (const p of [control, events]) {
  try { fs.unlinkSync(p); } catch (e) { /* 不存在就算了 */ }
}

const args = ['--serve', '--relisten', '--port', '41000', '--identity', identityPath,
              '--control', control, '--events', events];
if (!bare) {
  args.push('--pin', '123456', '--bluetooth', 'AA:BB:CC:DD:EE:FF');
}
const child = spawnService(binary, args, { cwd: repo, stdio: ['ignore', 'pipe', 'pipe'] });
let stderr = '';
child.stderr.on('data', (d) => { stderr += String(d); });

const checks = [];
function ok(name, condition, extra) {
  checks.push({ name: name, ok: !!condition, extra: extra === undefined ? '' : String(extra) });
}

let status = null;
let attempts = 0;
let buffer = Buffer.alloc(0);

function consume(chunk) {
  buffer = Buffer.concat([buffer, chunk]);
  let at;
  while ((at = buffer.indexOf(0x0a)) >= 0) {
    const line = buffer.slice(0, at).toString('utf8');
    buffer = buffer.slice(at + 1);
    if (!line.trim()) continue;
    let message = null;
    try { message = JSON.parse(line); } catch (e) { continue; }
    if (message && message.ev === 'status' && status === null) status = message;
  }
}

/* 服务可能比我们慢一步：连不上就重试（最多 ~4 秒），别把"还没起来"当成失败 */
function tryConnect() {
  const socket = net.connect(control);
  socket.on('error', () => {
    socket.destroy();
    if (++attempts < 40) {
      setTimeout(tryConnect, 100);
    } else {
      ok('能连上控制 socket', false, '重试 ' + attempts + ' 次仍未连上：' + control);
      finish();
    }
  });
  socket.on('connect', () => {
    ok('能连上控制 socket', true);
    socket.write(JSON.stringify({ op: 'status' }) + '\n');
    /* 服务把状态/事件发在 events 连接上：两个 socket 都听，谁先来算谁 */
    const watcher = net.connect(events);
    watcher.on('error', () => watcher.destroy());
    watcher.on('data', consume);
  });
  socket.on('data', consume);
  activeSocket = socket;
}
let activeSocket = null;
tryConnect();

function finish() {
  child.kill('SIGTERM');
  for (const c of checks) {
    console.log((c.ok ? 'ok   ' : 'FAIL ') + c.name + (c.extra ? ' —— ' + c.extra : ''));
  }
  const failed = checks.filter((c) => !c.ok).length;
  console.log(checks.length - failed + ' of ' + checks.length + ' checks ok');
  process.exit(failed === 0 ? 0 : 1);
}

setTimeout(() => {
  ok('拿到 status 报文', status !== null);
  if (status !== null) {
    ok('status 带 pairingQr 字段', typeof status.pairingQr === 'string');
    ok('status 带 pairingQrReason 字段', typeof status.pairingQrReason === 'string');
    if (bare) {
      ok('没给连接码时给不出载荷', status.pairingQr === '');
      ok('没给连接码时说明原因', status.pairingQrReason.indexOf('连接码') >= 0, status.pairingQrReason);
    } else {
      ok('给了地址与连接码时给出载荷', status.pairingQr.length > 0);
      ok('载荷是 hicar:// 深链接且带 mac/pin/ability',
         status.pairingQr.indexOf('hicar://car/connect?') === 0 &&
         status.pairingQr.indexOf('&mac=AA:BB:CC:DD:EE:FF') > 0 &&
         status.pairingQr.indexOf('&pin=123456') > 0 &&
         status.pairingQr.indexOf('&ability=4') > 0, status.pairingQr);
      ok('给得出时没有原因', status.pairingQrReason === '');
    }
  }
  if (stderr.trim()) console.log('--- 服务 stderr ---\n' + stderr.trim());
  if (activeSocket) activeSocket.destroy();
  finish();
}, 1200);
