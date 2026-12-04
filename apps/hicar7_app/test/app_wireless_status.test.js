'use strict';

/**
 * 无线三态在**运行期**的渲染测试（此前只有静态一致性检查 ✓，跑不到这里 ✗）。
 *
 * 为什么这条特别重要：屏幕字体**能不能画**由 src/text_display.js 判定 ✓ —— 
 * 3×5 ASCII 字模 + 16×16 中文字模（tools/app/gen-cjk-glyphs.py 生成）✓；
 * **同一行不能混排**，缺字模会抛 ✓。所以"三态文案画得出来"这件事，只有**运行时**驱动
 * `handleServiceEvent({ev:'status'})` 才能证明 ✓（2026-12-02 起文案默认简体中文 ✓）。
 */
var mod = require('../src/app.js');
var textDisplay = require('../src/text_display.js');
var ZH = require('../src/strings.zh.js');
var App = mod.HiCar7App || mod.App || mod;

function makeRig() {
  var statusTexts = [];
  var shown = { pin: 0, qr: 0, hidePin: 0, hideQr: 0 };
  var renderer = {
    /* 与真实渲染器一致：text_display 说画不出来就抛 ✓（ASCII 与中文各自有字模 ✓）*/
    showStatus: function (text) {
      if (!textDisplay.supports(text)) throw new Error('renderer: cannot draw: ' + text);
      return true;
    },
    hideStatus: function () {},
    showPin: function () { shown.pin += 1; },
    hidePin: function () { shown.hidePin += 1; },
    showQr: function () { shown.qr += 1; return true; },
    hideQr: function () { shown.hideQr += 1; },
    frame: function () {}
  };
  var self = {
    receiverStatus: null,
    renderer: renderer,
    statusText: null,
    log: { info: function () {}, warn: function () {}, error: function () {} },
    setStatusText: function (text) {
      /* 真实实现会把文字交给渲染器画；这里照样"画"，于是非 ASCII 会在这里抛 ✓ */
      if (text !== null && text !== undefined) renderer.showStatus(text);
      statusTexts.push(text);
      this.statusText = text;
    },
    refreshStatus: function () {}
  };
  return { self: self, texts: statusTexts, shown: shown };
}

function drive(rig, ev) {
  App.prototype.handleServiceEvent.call(rig.self, ev);
  return rig.texts[rig.texts.length - 1];
}

module.exports = function (t) {
  t.ok(typeof App.prototype.handleServiceEvent === 'function', 'app.js 导出里有 handleServiceEvent');

  /* ① 接管中 + 后端名：屏幕上应出现"无线接管中"（中文 ✓），后端名只进日志 ✓ */
  var a = makeRig();
  var takeover = drive(a, { ev: 'status', wirelessMode: 'takeover', wirelessBackend: 'connmanctl' });
  t.eq(takeover, ZH.wireless_takeover, '接管中的屏幕文案（中文 ✓；后端名进日志，不与中文同行混排 ✗）');
  t.eq(textDisplay.supports(takeover), true, '文案画得出来（字模覆盖 ✓）');

  /* ② 无线（未接管） */
  var b = makeRig();
  var plain = drive(b, { ev: 'status', wirelessMode: 'wireless', wirelessBackend: 'busctl' });
  t.eq(plain, ZH.wireless_plain, '未接管的屏幕文案（中文 ✓）');

  /* ③ 起网被拒：**短码优先**（先告诉用户为什么不能用，不被三态文案盖掉） */
  var c = makeRig();
  var refused = drive(c, {
    ev: 'status', wirelessErrorCode: 'WIFI BUSY', wirelessMode: 'takeover', wirelessBackend: 'busctl'
  });
  t.eq(refused, 'WIFI BUSY', '短码优先于三态文案');

  /* ④ 有线（wired / 字段缺失）：不显示无线文案（短码消失时会清掉旧提示） */
  var d = makeRig();
  var wired = drive(d, { ev: 'status', wirelessMode: 'wired' });
  /* 有线时不产生无线文案：可能是"没调用 setStatusText"（undefined），也可能是显式清空（null）——两者都算对 ✓ */
  t.ok(wired === undefined || wired === null, '有线时不显示无线状态文案（实际 ' + wired + '）');
};
