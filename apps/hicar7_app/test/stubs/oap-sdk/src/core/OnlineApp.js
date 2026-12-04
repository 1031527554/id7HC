'use strict';

/**
 * 离线测试用的 oap-sdk 替身（**只在 test/stubs 下**，不会被车机打包：mgu-app.json 的 modules 不含它）。
 * 车机上真正的 OnlineApp 由 donor bundle 提供；这里只实现 app.js 用到的事件接口。
 */
var EventEmitter = require('events').EventEmitter;

function OnlineApp() {
  EventEmitter.call(this);
}
OnlineApp.prototype = Object.create(EventEmitter.prototype);
OnlineApp.prototype.constructor = OnlineApp;

module.exports = OnlineApp;
