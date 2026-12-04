// SPDX-License-Identifier: GPL-3.0-only
// 只读校验：二维码位图模块（qr_display.js）——尺寸、静区、定位图案、以及"画不出来时返回 null"。
// **退出码是判据**：0 = 通过。用法： node tools/app/check-qr-display.js
const path = require('path');
const qr = require(path.join(__dirname, '..', '..', 'apps', 'hicar7_app', 'src', 'qr_display.js'));

const checks = [];
function ok(name, condition, extra) {
  checks.push({ name, ok: !!condition, extra: extra === undefined ? '' : String(extra) });
}

const PAYLOAD = 'hicar://car/connect?devicename=MGU&mac=AA:BB:CC:DD:EE:FF&moduleid=A1B2C3' +
                '&submoduleid=4D&pin=123456&ability=4';

/* ① 基本尺寸与结构 */
const bmp = qr.renderQr(PAYLOAD);
ok('能画出位图', bmp !== null);
if (bmp !== null) {
  ok('尺寸 = (模块数 + 2×静区) × 缩放',
     bmp.width === (bmp.size + 2 * qr.QUIET_MODULES) * bmp.scale,
     'width=' + bmp.width + ' size=' + bmp.size + ' scale=' + bmp.scale);
  ok('数据长度 = 宽×高×4', bmp.data.length === bmp.width * bmp.height * 4,
     bmp.data.length + ' vs ' + bmp.width * bmp.height * 4);
  ok('宽高相等（二维码是正方形）', bmp.width === bmp.height);

  /* ② 静区必须是底色（不透明白） */
  const at = (x, y) => {
    const p = (y * bmp.width + x) * 4;
    return [bmp.data[p], bmp.data[p + 1], bmp.data[p + 2], bmp.data[p + 3]];
  };
  const corner = at(0, 0);
  ok('左上角静区是白底不透明', corner[0] === 255 && corner[1] === 255 && corner[2] === 255 && corner[3] === 255,
     corner.join(','));

  /* ③ 三个角上的定位图案：静区之后 7×7，左上角那格必须是黑的 */
  const quietPx = qr.QUIET_MODULES * bmp.scale;
  const finder = at(quietPx, quietPx);
  ok('左上定位图案起点是黑的', finder[0] === 0 && finder[1] === 0 && finder[2] === 0 && finder[3] === 255,
     finder.join(','));
  /* 定位图案内部第 1 圈是白的（7×7 里的 (1,1) 相对位置） */
  const ring = at(quietPx + bmp.scale, quietPx + bmp.scale);
  ok('定位图案内圈是白的', ring[0] === 255 && ring[1] === 255 && ring[2] === 255, ring.join(','));
  /* 三个角都要有定位图案：左上 / **右上 / 左下**（右下是数据区，没有定位图案） */
  const sizePx = bmp.size * bmp.scale;
  const topRight = at(quietPx + sizePx - bmp.scale, quietPx);
  const bottomLeft = at(quietPx, quietPx + sizePx - bmp.scale);
  ok('右上/左下也各有一个定位图案（黑）', topRight[0] === 0 && bottomLeft[0] === 0,
     topRight.join(',') + ' / ' + bottomLeft.join(','));
}

/* ④ 同一载荷两次渲染必须逐字节一致（确定性） */
const again = qr.renderQr(PAYLOAD);
ok('两次渲染逐字节一致', again !== null && bmp !== null && again.data.equals(bmp.data));

/* ⑤ 缩放与静区可调 */
const small = qr.renderQr(PAYLOAD, { scale: 2, quiet: 0 });
ok('scale/quiet 可调', small !== null && small.width === small.size * 2 && small.scale === 2,
   small === null ? 'null' : 'width=' + small.width);

/* ⑥ 画不出来时必须返回 null（而不是抛异常或画半张） */
ok('空载荷 → null', qr.renderQr('') === null);
ok('非字符串 → null', qr.renderQr(null) === null && qr.renderQr(undefined) === null);
ok('超出容量 → null', qr.renderQr(new Array(4000).join('x')) === null);
ok('非法缩放 → null', qr.renderQr(PAYLOAD, { scale: 0 }) === null);

for (const c of checks) {
  console.log((c.ok ? 'ok   ' : 'FAIL ') + c.name + (c.extra ? ' —— ' + c.extra : ''));
}
const failed = checks.filter((c) => !c.ok).length;
console.log((checks.length - failed) + ' of ' + checks.length + ' checks ok');
process.exit(failed === 0 ? 0 : 1);
