// 用**我们自己的** apps/hicar7_app/src/qr_display.js 生成真实二维码位图（RGBA），供 tools/app/gen-effect-images.py 合成示意图。
//
// 为什么要这个：`docs/images/*.png` 里的二维码**不是画上去的** ✗，而是走应用真正用的那条渲染路径
// （`src/qr_display.js` → `qrcodegen`）算出来的位图 ✓ ⇒ 图上二维码的模块、静区都是真的 ✓
// （载荷里的 MAC / PIN / 车型编号是**示例值** ✗，真车上是车机自己的值 ✓）。
//
// 跑法：node tools/app/render-qr-bitmap.js
'use strict';

const fs = require('fs');
const path = require('path');

const root = path.resolve(__dirname, '..', '..');
// 中间产物放**仓库内**的 build/（与 C++ 构建同处 ✓）—— 因为出图是两步：
// node 可能跑在 WSL、python 跑在 Windows 侧，用系统临时目录会**各写各的** ✗（实测踩过 ✓）。
const outDir = path.join(root, 'build', 'effect-images');
const qrDisplay = require(path.join(root, 'apps', 'hicar7_app', 'src', 'qr_display.js'));

// 字段顺序取自 native/hicar7-recv/src/nearby/pairing_qr_code.h 的前缀与字段说明 ✓
const payload =
  'hicar://car/connect?devicename=MGU&mac=AA:BB:CC:DD:EE:FF' +
  '&moduleid=A1B2C3&submoduleid=4D&pin=123456&ability=6';

const bitmap = qrDisplay.renderQr(payload, { scale: 8 });
if (!bitmap) {
  console.error('renderQr 返回 null ✗');
  process.exit(1);
}

fs.mkdirSync(outDir, { recursive: true });
fs.writeFileSync(path.join(outDir, 'qr.rgba'), bitmap.data);
fs.writeFileSync(
  path.join(outDir, 'qr.meta.json'),
  JSON.stringify(
    {
      width: bitmap.width,
      height: bitmap.height,
      size: bitmap.size,
      modules: bitmap.modules,
      scale: bitmap.scale,
      payload_bytes: payload.length,
      payload_is_example: true,
    },
    null,
    2
  )
);
console.log(
  'QR 位图: ' + bitmap.width + 'x' + bitmap.height + ' px；模块 ' + bitmap.size +
    '；含静区共 ' + bitmap.modules + '；载荷 ' + payload.length + ' 字节（示例值 ✗）'
);
console.log('写到 ' + outDir);
