'use strict';

/** 离线测试用的日志替身：什么都不输出（连接码等敏感内容本来也不该进日志）。 */
function logger() {
  var noop = function () {};
  return { info: noop, warn: noop, error: noop, debug: noop, trace: noop };
}

module.exports = {
  getLogger: function () {
    return logger();
  }
};
