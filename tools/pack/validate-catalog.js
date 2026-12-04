#!/usr/bin/env node
'use strict';
/**
 * validate-catalog.js — 用 **mgu-store 自己的 catalog.js** 校验我们的 catalog.json，
 * 并逐个核对 dist/ 里产物的大小与 sha256（catalog 装包前会校验这两项）。
 *
 *   node tools/pack/validate-catalog.js [catalog.json] [dist 目录]
 *
 * 退出码 0 = 通过。校验器来自上游（不是我们另写一套规则），所以它拒绝即代表车机会拒绝。
 */
const fs = require('fs');
const path = require('path');
const crypto = require('crypto');

const root = path.resolve(__dirname, '..', '..');
const mguStore = process.env.MGU_STORE || path.join(root, 'src', 'mgu-store');
const catalogLib = require(path.join(mguStore, 'native', 'mgu-updater', 'js', 'catalog.js'));

const catalogPath = process.argv[2] || path.join(root, 'catalog.json');
const distDir = process.argv[3] || path.join(root, 'dist');

let parsed;
try {
    parsed = catalogLib.parse(fs.readFileSync(catalogPath, 'utf8'));
} catch (e) {
    console.error('FAIL catalog 未通过 mgu-store 校验: ' + e.message);
    process.exit(1);
}
console.log('catalog ok: schema 2, ' + parsed.components.length + ' component(s)');
console.log('commit: ' + (parsed.commit === null ? '(none)' : parsed.commit));

let bad = 0;
for (const c of parsed.components) {
    const file = path.join(distDir, c.artifact.name);
    if (!fs.existsSync(file)) {
        console.error('FAIL 缺少产物: ' + c.artifact.name);
        bad += 1;
        continue;
    }
    const bytes = fs.readFileSync(file);
    const sha = crypto.createHash('sha256').update(bytes).digest('hex');
    if (bytes.length !== c.artifact.size) {
        console.error('FAIL ' + c.id + ': size ' + bytes.length + ' ≠ catalog 的 ' + c.artifact.size);
        bad += 1;
        continue;
    }
    if (sha !== c.artifact.sha256) {
        console.error('FAIL ' + c.id + ': sha256 ' + sha + ' ≠ catalog 的 ' + c.artifact.sha256);
        bad += 1;
        continue;
    }
    console.log('  ok ' + c.id + ' ' + c.version + '  kind=' + c.kind +
        '  hmi=' + JSON.stringify(c.mguHmi) +
        '  requires=' + JSON.stringify(c.requires) +
        (c.build ? '  build=' + c.build : '') +
        (c.mguNeeds ? '  needs=' + JSON.stringify(c.mguNeeds) : '') +
        '  size=' + bytes.length);
}

// 反向检查：dist 里有产物没在 catalog 里列出（发布时会漏）
for (const f of fs.readdirSync(distDir).filter((n) => n.endsWith('.tgz'))) {
    if (!parsed.components.some((c) => c.artifact.name === f)) {
        console.error('FAIL dist 里的 ' + f + ' 没有在 catalog 里列出');
        bad += 1;
    }
}

if (bad === 0) console.log('catalog 与产物一致：OK');
process.exit(bad === 0 ? 0 : 1);
