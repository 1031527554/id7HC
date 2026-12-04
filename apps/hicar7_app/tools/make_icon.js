#!/usr/bin/env node
'use strict';
/**
 * make_icon.js — 生成 RHMI 磁贴图标（140×140、**RGBA/colorType 6**，与上游真实应用一致）。
 *
 * 为什么要生成而不是塞一个二进制进仓库：
 *   · 上游 app 的图标是 **140×140 RGBA**（colorType 6，带透明）；我们原先那张是 RGB（colorType 2），
 *     在按主题合成的磁贴上会是一块**不透明方块**。格式这件事必须能被断言，而不是"看着像就行"。
 *   · 生成器可重放：改配色/字形不用手工做图，也不会有人往仓库里丢一张来路不明的 PNG。
 *
 * 用法：node tools/make_icon.js   （gen_rhmi.js 也会调用它）
 */
const fs = require('fs');
const path = require('path');
const zlib = require('zlib');

const SIZE = 140;
const RADIUS = 28;      // 圆角半径
const PLATE = [0x1f, 0x6f, 0xeb]; // 品牌蓝（占位配色，后续按实际品牌替换）
const GLYPH = '#ffffff';

/* 5×7 的 "H"（放到 140×140 中央） */
const H = [
    '10001',
    '10001',
    '10001',
    '11111',
    '10001',
    '10001',
    '10001'
];

function crc32(buf) {
    let table = crc32.table;
    if (!table) {
        table = crc32.table = new Int32Array(256);
        for (let n = 0; n < 256; n++) {
            let c = n;
            for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
            table[n] = c;
        }
    }
    let crc = -1;
    for (let i = 0; i < buf.length; i++) crc = (crc >>> 8) ^ table[(crc ^ buf[i]) & 0xff];
    return (crc ^ -1) >>> 0;
}

function chunk(type, data) {
    const len = Buffer.alloc(4);
    len.writeUInt32BE(data.length, 0);
    const body = Buffer.concat([Buffer.from(type, 'ascii'), data]);
    const crc = Buffer.alloc(4);
    crc.writeUInt32BE(crc32(body), 0);
    return Buffer.concat([len, body, crc]);
}

/** 圆角方形内？ */
function insideRounded(x, y) {
    const r = RADIUS;
    if (x >= r && x < SIZE - r) return true;
    if (y >= r && y < SIZE - r) return true;
    const cx = x < r ? r : SIZE - 1 - r;
    const cy = y < r ? r : SIZE - 1 - r;
    const dx = x - cx;
    const dy = y - cy;
    return dx * dx + dy * dy <= r * r;
}

function build() {
    const raw = Buffer.alloc((SIZE * 4 + 1) * SIZE); // 每行前面 1 字节 filter=0
    const glyphScale = 14;
    const glyphW = 5 * glyphScale;
    const glyphH = 7 * glyphScale;
    const glyphX = Math.floor((SIZE - glyphW) / 2);
    const glyphY = Math.floor((SIZE - glyphH) / 2);

    for (let y = 0; y < SIZE; y++) {
        raw[y * (SIZE * 4 + 1)] = 0;
        for (let x = 0; x < SIZE; x++) {
            const at = y * (SIZE * 4 + 1) + 1 + x * 4;
            const inPlate = insideRounded(x, y);
            let r = 0, g = 0, b = 0, a = 0;
            if (inPlate) {
                r = PLATE[0]; g = PLATE[1]; b = PLATE[2]; a = 255;
            }
            /* 字形：把 5×7 点阵放大后盖在盘面上 */
            if (inPlate && x >= glyphX && x < glyphX + glyphW && y >= glyphY && y < glyphY + glyphH) {
                const gx = Math.floor((x - glyphX) / glyphScale);
                const gy = Math.floor((y - glyphY) / glyphScale);
                if (H[gy] && H[gy][gx] === '1') {
                    r = 0xff; g = 0xff; b = 0xff;
                }
            }
            raw[at] = r; raw[at + 1] = g; raw[at + 2] = b; raw[at + 3] = a;
        }
    }

    const ihdr = Buffer.alloc(13);
    ihdr.writeUInt32BE(SIZE, 0);
    ihdr.writeUInt32BE(SIZE, 4);
    ihdr[8] = 8;   // bit depth
    ihdr[9] = 6;   // color type 6 = RGBA（与上游 app 的图标一致）
    ihdr[10] = 0;  // compression
    ihdr[11] = 0;  // filter
    ihdr[12] = 0;  // interlace
    return Buffer.concat([
        Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]),
        chunk('IHDR', ihdr),
        chunk('IDAT', zlib.deflateSync(raw, { level: 9 })),
        chunk('IEND', Buffer.alloc(0))
    ]);
}

function writeIcon(file) {
    const png = build();
    fs.mkdirSync(path.dirname(file), { recursive: true });
    fs.writeFileSync(file, png);
    return png;
}

if (require.main === module) {
    const out = process.argv[2] || path.join(__dirname, '..', 'package', 'rhmiData',
        'variantGroups', 'Common', 'images', 'hicar7_icon.png');
    const png = writeIcon(out);
    console.log('wrote ' + out + ' (' + png.length + ' B, ' + SIZE + 'x' + SIZE + ' RGBA)');
}

module.exports = { build: build, writeIcon: writeIcon, SIZE: SIZE };
