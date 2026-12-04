'use strict';
/**
 * Writes hicar7_app's iDrive 7 RHMI files from the tables below, so the XML and the JSON
 * can't drift apart (the same approach as the Store's own tools/gen_rhmi.js):
 *
 *   package/rhmiData/uiDescriptions/ID7/application.xml
 *   package/rhmiData/uiDescriptions/ID7/uiDescription.json
 *   package/rhmiData/variantGroups/Common/texts/<locale>.json
 *
 * The screen is the one shown while mgu-render is not there: a title, the receiver's
 * state and what to do next. Input handling (every step of connecting a phone) comes with
 * the interactive UI, so every component here is a non-focusable label.
 *
 * While the generator runs on the build machine, its output is plain JSON/XML read by the
 * head unit; keep this file Node 8 compatible (the app itself runs on Node 8.16.2 there).
 *
 *   node tools/gen_rhmi.js && node tools/test_rhmi.js
 */
const fs = require('fs');
const path = require('path');

const APP_DIR = path.join(__dirname, '..');
const RHMI = path.join(APP_DIR, 'package', 'rhmiData');
const DIR = path.join(RHMI, 'uiDescriptions', 'ID7');
const TEXTS = path.join(RHMI, 'variantGroups', 'Common', 'texts');
const APPLICATION = path.join(RHMI, 'application.json');

/* iDrive 7 widgets, by kind (the names the Store's screens use). */
const WIDGETS = {
    title: { type: 'title', widget: null, cells: ['Text'] },
    label: { type: 'label', widget: 'LT_Label_1Row', cells: ['Text'] },
    text: { type: 'label', widget: 'LT_Label_4Row_1TextDyn', cells: ['Text'] }
};
const STATE_WIDGET = 'LT_State_Wide';

/* The entry state's id and focus id must match application.json (checked in check()). */
const STATE_ID = 20974;
const STATE_NAME = 'hicar7Main';
const TITLE_ID = 2;
const TITLE_SID = 'SID_HICAR7_TITLE';

/* Everything on the screen. ids are unique across containers, layout groups and components. */
const COMPONENTS = [
    { id: 3, kind: 'label', name: 'hicar7Status', sid: 'SID_HICAR7_STATUS' },
    { id: 4, kind: 'text', name: 'hicar7Hint', sid: 'SID_HICAR7_HINT' }
];

/* Titlebar and List layout groups: 100 + 2*state and 101 + 2*state, as in the Store's screens. */
const TITLEBAR_ID = 100 + 2 * STATE_ID;
const LIST_ID = 101 + 2 * STATE_ID;

/* Every shipped locale: the tile's and the screen's words. */
// 文本包来自 tools/locales.js（37 个 locale，覆盖上游真实应用使用的语言集合；见该文件头的翻译状态说明）
const LOCALES = require('./locales.js').LOCALES;

/* application.json is the authority for the entry state and the tile's text. */
function check() {
    const app = JSON.parse(fs.readFileSync(APPLICATION, 'utf8')).application;
    const entry = app.entryPoints[0];
    if (entry.insertionStateId !== STATE_ID) {
        throw new Error(`application.json insertionStateId ${entry.insertionStateId} != ${STATE_ID}`);
    }
    if (entry.insertionFocusId !== TITLE_ID) {
        throw new Error(`application.json insertionFocusId ${entry.insertionFocusId} != ${TITLE_ID}`);
    }
    if (entry.textId !== TITLE_SID) {
        throw new Error(`application.json textId ${entry.textId} != ${TITLE_SID}`);
    }
    const hmi = app.uiDescriptions.map((u) => u.hmi.join()).join();
    if (hmi !== 'ID7') throw new Error(`application.json names ${hmi}, expected ID7`);
    if (entry.icon !== 'hicar7_icon.png') throw new Error(`tile icon ${entry.icon}`);
}

function sidOf(component) {
    return component.kind === 'title' ? TITLE_SID : component.sid;
}

function xml() {
    const lines = ['<?xml version="1.0" encoding="UTF-8"?>', '<application>'];
    lines.push(`    <container id="${STATE_ID}" type="state" widget="${STATE_WIDGET}">`);
    lines.push(`        <layoutGroup id="${TITLEBAR_ID}" name="Titlebar">`);
    lines.push(`            <component id="${TITLE_ID}" type="title">`);
    lines.push('                <property id="2" value="1"/>');
    lines.push('            </component>');
    lines.push('        </layoutGroup>');
    lines.push(`        <layoutGroup id="${LIST_ID}" name="List">`);
    lines.push('            <property id="3" value="1"/>');
    COMPONENTS.forEach((c) => {
        const w = WIDGETS[c.kind];
        lines.push(`            <component id="${c.id}" type="${w.type}" widget="${w.widget}">`);
        lines.push('                <property id="2" value="1"/>');
        lines.push('                <property id="3" value="0"/>');
        lines.push('            </component>');
    });
    lines.push('        </layoutGroup>');
    lines.push('    </container>');
    lines.push('</application>', '');
    return lines.join('\n');
}

function row(cells) {
    const out = {};
    Object.keys(cells).forEach((k) => { out[k] = { value: cells[k], type: 'StringId' }; });
    return out;
}

function uiDescription() {
    const components = {};
    components[TITLE_ID] = {
        type: 'title',
        name: `${STATE_NAME}_Title`,
        properties: { Visible: { value: 1, type: 'UInt' } },
        rows: [row({ Text: TITLE_SID })]
    };
    COMPONENTS.forEach((c) => {
        components[c.id] = {
            type: WIDGETS[c.kind].type,
            name: c.name,
            properties: { Visible: { value: 1, type: 'UInt' }, Focusable: { value: 0, type: 'UInt' } },
            rows: [row({ Text: c.sid })]
        };
    });
    const containers = {};
    containers[STATE_ID] = { type: 'state', name: STATE_NAME, components };
    return { schemaVersion: '1.3.0', containers };
}

function write() {
    check();
    fs.mkdirSync(DIR, { recursive: true });
    fs.mkdirSync(TEXTS, { recursive: true });
    // 图标也由生成器产出（140×140 RGBA）——见 tools/make_icon.js：格式（带透明）这件事必须可断言、可重放
    require('./make_icon.js').writeIcon(path.join(RHMI, 'variantGroups', 'Common', 'images', 'hicar7_icon.png'));
    fs.writeFileSync(path.join(DIR, 'application.xml'), xml());
    fs.writeFileSync(path.join(DIR, 'uiDescription.json'), JSON.stringify(uiDescription(), null, 2) + '\n');
    Object.keys(LOCALES).forEach((locale) => {
        fs.writeFileSync(path.join(TEXTS, `${locale}.json`), JSON.stringify(LOCALES[locale], null, 2) + '\n');
    });
    return { states: 1, components: COMPONENTS.length + 1, locales: Object.keys(LOCALES).length };
}

if (require.main === module) {
    const written = write();
    console.log(`wrote rhmiData/uiDescriptions/ID7/{application.xml,uiDescription.json}: ` +
        `${written.states} state, ${written.components} components`);
    console.log(`wrote rhmiData/variantGroups/Common/texts: ${written.locales} locales`);
}

module.exports = { write, xml, uiDescription, check, WIDGETS, STATE_WIDGET, STATE_ID, STATE_NAME,
    TITLE_ID, TITLE_SID, COMPONENTS, LOCALES, TITLEBAR_ID, LIST_ID, DIR, TEXTS };
