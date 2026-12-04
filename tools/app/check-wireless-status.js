// 无线三态在"服务端 ↔ 应用"两侧的一致性自检（退出码即结论）。
// 为什么需要：屏幕上的"无线（未接管）/ 无线接管中（CarPlay 暂停）"必须与 native 侧
// serve.cpp 真的会发的字段名与取值一致；打字打错或改名而不同步，屏幕就会永远不显示状态。
// 用法：node tools/app/check-wireless-status.js
'use strict';

const fs = require('fs');
const path = require('path');

const root = path.resolve(__dirname, '..', '..');
const appJs = fs.readFileSync(path.join(root, 'apps', 'hicar7_app', 'src', 'app.js'), 'utf8');
const serveCpp = fs.readFileSync(
  path.join(root, 'native', 'hicar7-recv', 'src', 'service', 'serve.cpp'), 'utf8');

let checks = 0;
let failures = 0;
function ok(name, condition, detail) {
  checks += 1;
  if (condition) {
    console.log('ok   ' + name);
  } else {
    failures += 1;
    console.log('FAIL ' + name + (detail ? '  —— ' + detail : ''));
  }
}

/* 1) 服务端必须发这两个字段 */
ok('serve.cpp 发出 status.wirelessMode', /status\.put\("wirelessMode"/.test(serveCpp));
ok('serve.cpp 发出 status.wirelessBackend', /status\.put\("wirelessBackend"/.test(serveCpp));

/* 2) 服务端的三态取值：wired / wireless / takeover */
for (const mode of ['wired', 'wireless', 'takeover']) {
  ok('serve.cpp 里有取值 "' + mode + '"', serveCpp.includes('"' + mode + '"'));
}
ok('serve.cpp 默认是 wired（没进无线分支就说明退回了有线）',
  /std::string wireless_mode = "wired";/.test(serveCpp));

/* 3) 后端名三种：hostapd / connmanctl / busctl */
for (const backend of ['hostapd', 'connmanctl', 'busctl']) {
  ok('serve.cpp 里的后端名 "' + backend + '"', serveCpp.includes('"' + backend + '"'));
}

/* 4) 应用端必须读这两个字段，并且**只认服务端会发的取值** */
ok('app.js 读 ev.wirelessMode', /ev\.wirelessMode/.test(appJs));
ok('app.js 读 ev.wirelessBackend', /ev\.wirelessBackend/.test(appJs));
ok('app.js 有 WIRELESS_MODES 映射', /WIRELESS_MODES\s*=/.test(appJs));
const modesInApp = (appJs.match(/WIRELESS_MODES\s*=\s*\{([^}]*)\}/) || [])[1] || '';
for (const mode of ['wireless', 'takeover']) {
  ok('app.js 的映射里有 "' + mode + '"', modesInApp.includes(mode + ':'));
}
ok('app.js 不认 "wired"（有线的表现是不显示无线状态，而不是显示"有线"）',
  !modesInApp.includes('wired:'));

/* 5) 起网被拒时，短码优先（不能被无线状态文案盖掉） */
const wifiCodeFirst = /if \(wifiCode\) \{[\s\S]{0,120}?\} else if \(WIRELESS_MODES\[wirelessMode\]\)/.test(appJs);
ok('app.js 里短码优先于无线三态文案', wifiCodeFirst);

/* 6) 后端名会被显示出来（否则"走的哪条路"还是看不到），且分隔符必须是 **ASCII**：
      `·`(U+00B7) 是非 ASCII，渲染器画不出会**抛** ✗ —— 这种字符在 diff 里几乎看不出来 ✗（真踩过）。 */
/* 2026-12-02 起：屏幕文案默认**中文** ⇒ 后端名**不再**拼进状态文本 ✓
      （中文 16×16 与 ASCII 3×5 字模高度不同，同行混排会抛 ✗），改为只进日志 ✓。 */
ok('app.js 把后端名写进日志（不再拼进状态文案）',
  /无线起网后端/.test(appJs) && !/wirelessBackend \? ' - '/.test(appJs));
ok('状态文案里不含非 ASCII 分隔符 ·', !/['"]\s*·\s*['"]/.test(appJs));

console.log('\n' + checks + ' checks, ' + failures + ' failures');
process.exit(failures === 0 ? 0 : 1);
