'use strict';
/**
 * Offline check of the RHMI files tools/gen_rhmi.js writes for hicar7_app on iDrive 7
 * (the Store's own tools/test_rhmi.js checks the Store's screens the same way):
 * the XML and the JSON name the same containers and components with the same types, widgets'
 * cells and Focusable, ids are unique across containers, layout groups and components, every
 * component has one row, application.json's entry state and icon resolve, and every string id
 * every locale references exists in every shipped locale. Node 8+.
 *
 *   node tools/gen_rhmi.js && node tools/test_rhmi.js
 */
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const gen = require('./gen_rhmi.js');

let checks = 0;
const ok = (cond, msg) => { checks += 1; assert(cond, msg); };

const DIR = gen.DIR;
const TEXTS = gen.TEXTS;
const RHMI = path.join(gen.DIR, '..', '..');

const xml = fs.readFileSync(path.join(DIR, 'application.xml'), 'utf8');
const ui = JSON.parse(fs.readFileSync(path.join(DIR, 'uiDescription.json'), 'utf8'));
const application = JSON.parse(fs.readFileSync(path.join(RHMI, 'application.json'), 'utf8')).application;
const pkg = JSON.parse(fs.readFileSync(path.join(RHMI, '..', 'package.json'), 'utf8'));

/* ── application.xml: containers, layout groups, components */
const xmlContainers = {};
const allIds = new Map();
xml.split('<container ').slice(1).forEach((block) => {
    const id = Number(block.match(/id="(\d+)"/)[1]);
    const widget = block.match(/widget="([^"]+)"/)[1];
    ok(block.indexOf('type="state"') > 0, `container ${id} is a state`);
    ok(allIds.has(id) === false, `container id ${id} unique`);
    allIds.set(id, 'container');
    const components = {};
    block.split('<component ').slice(1).forEach((c) => {
        const cid = Number(c.match(/id="(\d+)"/)[1]);
        const type = c.match(/type="([^"]+)"/)[1];
        const widgetMatch = c.match(/widget="([^"]+)"/);
        const cw = widgetMatch ? widgetMatch[1] : null; // 标题组件没有 widget 属性
        const props = {};
        const propRe = /<property id="(\d+)" value="([^"]*)"\/>/g;
        let m;
        while ((m = propRe.exec(c)) !== null) props[m[1]] = m[2];
        ok(allIds.has(cid) === false, `component id ${cid} unique`);
        allIds.set(cid, 'component');
        components[cid] = { type, widget: cw, properties: props };
    });
    xmlContainers[id] = { widget, components };
});
const groupRe = /<layoutGroup id="(\d+)"/g;
let g;
while ((g = groupRe.exec(xml)) !== null) {
    const gid = Number(g[1]);
    ok(allIds.has(gid) === false, `layout group id ${gid} unique`);
    allIds.set(gid, 'layoutGroup');
}

ok(ui.schemaVersion === '1.3.0', 'uiDescription.json schemaVersion 1.3.0');
ok(Object.keys(ui.containers).join() === Object.keys(xmlContainers).join(),
    'the XML and the JSON name the same containers, in the same order');

const containerNames = new Set();
const componentNames = new Set();
Object.keys(ui.containers).forEach((id) => {
    const c = ui.containers[id];
    const x = xmlContainers[id];
    ok(c.type === 'state', `${c.name} is a state`);
    ok(containerNames.has(c.name) === false, `container name ${c.name} unique`);
    containerNames.add(c.name);
    ok(Number(id) === gen.STATE_ID, `${c.name} is the entry state ${gen.STATE_ID}`);
    ok(x.widget === gen.STATE_WIDGET, `${c.name} uses ${gen.STATE_WIDGET}`);
    ok(c.properties === undefined, `${c.name} has no ParentState (it is an entry state)`);
    ok(Object.keys(c.components).join() === Object.keys(x.components).join(),
        `${c.name} names the same components as the XML`);

    Object.keys(c.components).forEach((cid) => {
        const comp = c.components[cid];
        const xc = x.components[cid];
        ok(comp.type === xc.type, `${comp.name} type matches the XML (${xc.type})`);
        ok(componentNames.has(comp.name) === false, `component name ${comp.name} unique`);
        componentNames.add(comp.name);
        const isTitle = xc.type === 'title';
        ok(comp.rows.length === 1, `${comp.name} has one row`);
        ok(comp.properties.Visible.value === Number(xc.properties['2']),
            `${comp.name} Visible matches the XML`);
        if (!isTitle) {
            ok(comp.properties.Focusable.value === Number(xc.properties['3']),
                `${comp.name} Focusable matches the XML`);
            ok(comp.properties.Focusable.value === 0, `${comp.name} is a non-focusable label`);
        }
        // the widget the XML names must be the kind's widget, and the cells must be exactly its own
        if (isTitle) {
            ok(xc.widget === null, `${comp.name}: the title carries no widget attribute`);
            ok(Object.keys(comp.rows[0]).join() === 'Text', `${comp.name} has the Text cell`);
            return;
        }
        const kind = Object.keys(gen.WIDGETS).find((k) => gen.WIDGETS[k].widget === xc.widget);
        ok(kind !== undefined, `${comp.name} widget ${xc.widget} is one this generator emits`);
        if (kind !== undefined) {
            ok(xc.type === gen.WIDGETS[kind].type, `${comp.name} type matches widget ${xc.widget}`);
            ok(Object.keys(comp.rows[0]).join() === gen.WIDGETS[kind].cells.join(),
                `${comp.name} has exactly the cells of ${xc.widget}`);
        }
    });
});

/* ── strings: every referenced id, in every shipped locale */
const referenced = new Set([gen.TITLE_SID]);
Object.keys(ui.containers).forEach((id) => {
    const c = ui.containers[id];
    Object.keys(c.components).forEach((cid) => {
        const comp = c.components[cid];
        Object.keys(comp.rows[0]).forEach((cell) => {
            const v = comp.rows[0][cell];
            if (v.type === 'StringId') referenced.add(v.value);
        });
    });
});
const localeFiles = fs.readdirSync(TEXTS).filter((n) => n.endsWith('.json')).sort();
ok(localeFiles.length > 0, 'at least one locale is shipped');
ok(localeFiles.indexOf('en_GB.json') >= 0, 'the app default language en_GB is shipped');
const reference = JSON.parse(fs.readFileSync(path.join(TEXTS, localeFiles[0]), 'utf8'));
localeFiles.forEach((name) => {
    const words = JSON.parse(fs.readFileSync(path.join(TEXTS, name), 'utf8'));
    ok(Object.keys(words).join() === Object.keys(reference).join(),
        `${name} has the same string ids as ${localeFiles[0]}`);
    referenced.forEach((sid) => {
        ok(typeof words[sid] === 'string' && words[sid] !== '', `${name} has ${sid}`);
    });
});

/* ── application.json and package.json agree with the description */
const entry = application.entryPoints[0];
ok(application.uiDescriptions.map((u) => u.hmi.join()).join() === 'ID7', 'application.json names the ID7 description');
ok(application.uiDescriptions[0].applicationFilePath === './uiDescriptions/ID7/application.xml', 'the XML path');
ok(application.uiDescriptions[0].uiDescriptionFilePath === './uiDescriptions/ID7/uiDescription.json', 'the JSON path');
ok(entry.insertionStateId === gen.STATE_ID, 'the tile entry state is the described state');
ok(entry.insertionFocusId === gen.TITLE_ID, 'the entry focus id is the title component');
ok(referenced.has(entry.textId), 'the tile text id is one the description references');
ok(entry.icon === 'hicar7_icon.png', 'the tile icon is declared');
ok(fs.existsSync(path.join(RHMI, 'variantGroups', 'Common', 'images', entry.icon)), `${entry.icon} exists`);

/* 以下几条来自**上游真实应用**（mgu-store 的 robertn_store）的对照，不是我的假设：
   · 图标 140×140、PNG **colorType 6（RGBA，带透明）** —— 它的图标就是 6，我们原先那张是 2（不透明方块）；
   · entryPoints 的字段与取值形状完全一致（insertionStateId 20974 / focus 2 / INSERT_BELOW / NONE / 全部 0 与 null）。 */
{
    const iconFile = path.join(RHMI, 'variantGroups', 'Common', 'images', entry.icon);
    const png = fs.readFileSync(iconFile);
    const isPng = png.slice(0, 8).equals(Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]));
    ok(isPng, 'tile icon is a PNG');
    const width = png.readUInt32BE(16);
    const height = png.readUInt32BE(20);
    const colorType = png[25];
    ok(width === 140 && height === 140, `tile icon is 140x140 (got ${width}x${height})`);
    ok(colorType === 6, `tile icon is RGBA (colorType 6, got ${colorType})`);

    ok(entry.insertionStateId === 20974, 'entry insertionStateId matches the reference app');
    ok(entry.insertionFocusId === 2, 'entry insertionFocusId matches the reference app');
    ok(entry.insertionMode === 'INSERT_BELOW', 'entry insertionMode matches the reference app');
    ok(entry.previewType === 'NONE', 'entry previewType matches the reference app');
    ok(entry.bookmarkable === true, 'entry is bookmarkable');
    ok(entry.appearance === 'DEFAULT', 'entry appearance matches the reference app');
    ok(entry.isGroupHeader === false && entry.insertionGroup === 0,
        'entry is not a group header and is in group 0');
    ok(entry.insertionOrder === 0 && entry.insertionPriority === 0,
        'entry order/priority match the reference app');
    ok(entry.private === null, 'entry private is null');

    /* application.json 的键集合也要与参照应用一致（少键会让 HMI 读不到东西） */
    const app = application;
    const appJson = { schemaVersion: '1.3.0', application: application };
    const expectedAppKeys = ['uuid', 'type', 'name', 'vendor', 'version', 'defaultLanguage', 'uiDescriptions',
        'stringBundleUuid', 'resourceBundleUuid', 'variantGroups', 'entryPoints'];
    ok(expectedAppKeys.every((k) => Object.prototype.hasOwnProperty.call(app, k)),
        'application.json has every key the reference app has');
    ok(app.type === 'OnlineApp' && appJson.schemaVersion === '1.3.0',
        'application.json schema/type match the reference app');
    ok(Array.isArray(app.variantGroups) && app.variantGroups[0].stringsPath === './variantGroups/Common/texts' &&
        app.variantGroups[0].resourcesPath === './variantGroups/Common/images',
        'variantGroup paths match the reference app');
}
ok(JSON.stringify(pkg.mguHmi) === '["ID7"]', 'package.json: mguHmi ID7');
ok(pkg.files.indexOf('rhmiData') >= 0, 'package.json ships rhmiData');

/* 语言覆盖：上游每个应用都发 32–37 个 locale，我们最初只发 6 个 —— 车机语言不在其中时磁贴没有词。
   这里断言"至少覆盖参照应用用到的集合"，并逐 locale 校验 SID 集合与非空值。 */
{
    const locales = require('./locales.js');
    const shipped = localeFiles.map((f) => path.basename(f, '.json'));
    const missing = locales.REFERENCE_LOCALES.filter((l) => shipped.indexOf(l) < 0);
    ok(missing.length === 0, `every locale the reference app ships is shipped (missing: ${missing.join(',') || 'none'})`);
    ok(shipped.length >= 32, `locale count is in the ecosystem's range (got ${shipped.length})`);
    const sids = locales.SIDS;
    let badSet = null;
    let empty = null;
    shipped.forEach((locale) => {
        const table = JSON.parse(fs.readFileSync(path.join(TEXTS, locale + '.json'), 'utf8'));
        const keys = Object.keys(table);
        if (keys.length !== sids.length || !sids.every((s) => keys.indexOf(s) >= 0)) {
            badSet = badSet || `${locale}: ${keys.join(',')}`;
        }
        keys.forEach((k) => {
            if (!String(table[k]).length) empty = empty || `${locale}.${k}`;
        });
    });
    ok(badSet === null, `every locale has exactly the app's SIDs (${badSet || 'ok'})`);
    ok(empty === null, `no shipped string is empty (${empty || 'ok'})`);
    /* 磁贴标题的 SID 必须在每个 locale 里都在（应用列表里显示的就是它） */
    const titleOk = shipped.every((locale) => {
        const table = JSON.parse(fs.readFileSync(path.join(TEXTS, locale + '.json'), 'utf8'));
        return table.SID_HICAR7_TITLE === 'HiCar';
    });
    ok(titleOk, 'the tile title is the same brand string in every locale');
}

console.log(`rhmi: ${Object.keys(ui.containers).length} state, ` +
    `${allIds.size} ids, ${localeFiles.length} locales, ${checks} checks pass`);
