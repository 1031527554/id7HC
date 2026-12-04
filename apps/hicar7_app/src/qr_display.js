/**
 * qr_display.js — 把配对二维码画成**预乘 RGBA 位图**，交给 mgu-render 的 pixmap/imageOp 显示。
 *
 * 与 pin_display.js / text_display.js 同一套约定（与 mgu_render_client.js 的 FORMATS.rgba 一致）：
 * 返回 `{ width, height, data }`，data 是 Buffer、长度 width*height*4、每像素 R,G,B,A 已预乘，
 * 行自上而下、列自左向右。
 *
 * 编码器是 **Nayuki 的 qrcodegen（MIT）**，与本仓库其它应用一样按原样放在 src 下（见 docs/app-shell.md §5）。
 * 扫码配对的载荷由服务给出（status.pairingQr），这里只负责画。
 *
 * 画不出来时返回 null（例如载荷为空、太长超出二维码版本上限）——**由调用方把原因显示成文字**，
 * 不抛异常、不画半张图。
 */
'use strict';

var qrcodegen = require('./qrcodegen.js');

var QUIET_MODULES = 4;    /* 静区：二维码规范要求 4 个模块，少了手机扫不稳 */
var MAX_MODULES = 177;    /* QR 版本 40 = 177×177，再多就没有更大的版本了 */
var DEFAULT_SCALE = 4;    /* 每个模块几个像素 */

/**
 * @param {string} payload 二维码内容（服务给的 hicar:// 深链接）
 * @param {object} [options] { scale, quiet, fg:[r,g,b,a], bg:[r,g,b,a] }
 * @returns {{width:number,height:number,data:Buffer,size:number,scale:number,modules:number}|null}
 */
function renderQr(payload, options) {
  var opts = options || {};
  if (typeof payload !== 'string' || payload.length === 0) return null;

  var scale = Math.floor(opts.scale === undefined ? DEFAULT_SCALE : opts.scale);
  if (!(scale >= 1)) return null;
  var quiet = Math.floor(opts.quiet === undefined ? QUIET_MODULES : opts.quiet);
  if (!(quiet >= 0)) return null;
  var fg = opts.fg || [0, 0, 0, 255];
  var bg = opts.bg || [255, 255, 255, 255];

  var code;
  try {
    code = qrcodegen.QrCode.encodeText(payload, qrcodegen.QrCode.Ecc.MEDIUM);
  } catch (e) {
    return null;                       /* 载荷太长（超出该纠错级别能编码的上限） */
  }
  if (code.size > MAX_MODULES) return null;

  var modules = code.size + quiet * 2;
  var width = modules * scale;
  var height = width;
  var data = Buffer.alloc(width * height * 4, 0);

  /* 先铺底色（含静区），再逐模块画前景色 */
  for (var i = 0; i < width * height; i++) {
    data[i * 4] = bg[0];
    data[i * 4 + 1] = bg[1];
    data[i * 4 + 2] = bg[2];
    data[i * 4 + 3] = bg[3];
  }
  for (var my = 0; my < code.size; my++) {
    for (var mx = 0; mx < code.size; mx++) {
      if (!code.getModule(mx, my)) continue;
      var px0 = (mx + quiet) * scale;
      var py0 = (my + quiet) * scale;
      for (var dy = 0; dy < scale; dy++) {
        for (var dx = 0; dx < scale; dx++) {
          var at = ((py0 + dy) * width + (px0 + dx)) * 4;
          data[at] = fg[0];
          data[at + 1] = fg[1];
          data[at + 2] = fg[2];
          data[at + 3] = fg[3];
        }
      }
    }
  }
  return {
    width: width,
    height: height,
    data: data,
    size: code.size,
    scale: scale,
    modules: modules
  };
}

module.exports = {
  renderQr: renderQr,
  QUIET_MODULES: QUIET_MODULES,
  MAX_MODULES: MAX_MODULES,
  DEFAULT_SCALE: DEFAULT_SCALE
};
