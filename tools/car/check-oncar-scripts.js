// 上车脚本的静态自检（退出码即结论）：把"只有真车才会暴露"的两个坑钉在离车侧 ✗
//
// 为什么需要（2026-12-04 真车实测，两条都是当场上车踩到的）：
//   ① **车机 sh 是 busybox，没有 coreutils 的 `timeout`** ✗ ⇒ 任何裸 `timeout 5 cmd` 在车上会变成
//      `sh: timeout: not found`：命令**根本没跑**。`probe-audio-path.sh` 当初每条命令都是裸 `timeout`
//      ⇒ 整份探针一条数据都没拿到，**却照样打印了 A/B/C 结论**（典型"假通过" ✗✗）。
//      ⇒ 规则：脚本里每一个 `timeout` 用法都必须走兜底（`tmo …` 或 `command -v timeout` / `have timeout`）。
//   ② 脚本进车机要经 `ssh "sh -s"` 喂入 ⇒ **必须 LF**：CRLF 会让 `sh` 把 `\r` 当成命令的一部分 ✗
//      （本项目在其它文件上踩过 `'/usr/bin/env: node\r'`）。同时必须以 `#!/bin/sh` 开头（busybox ash）。
//
// 范围：车机侧脚本套全套规则；`preflight-wireless.sh` 是 **PC/WSL 侧**（跑本机二进制、本地有 coreutils
// timeout）⇒ 只查 shebang 与 LF，不套"无裸 timeout"（下面显式标注理由，避免规则悄悄失效 ✗）。
//
// 跑法：node tools/car/check-oncar-scripts.js
'use strict';

const fs = require('fs');
const path = require('path');

const ROOT = path.resolve(__dirname, '..', '..');

const SCRIPTS = [
  { rel: 'tools/car/probe-readonly.sh', carSide: true },
  { rel: 'tools/car/probe-audio-path.sh', carSide: true },
  { rel: 'tools/car/try-connman-tether.sh', carSide: true },
  { rel: 'tools/car/diagnose-install.sh', carSide: true },
  // PC/WSL 侧：需要本地 coreutils 的 timeout 来给我们的二进制限时；不喂进车机
  { rel: 'tools/car/preflight-wireless.sh', carSide: false },
];

// 裸 `timeout` 的判定：这一行出现 timeout，但不含任何一种"兜底/探测"写法 ⇒ 在车上必然 not found ✗
const GUARDED = /tmo|command -v timeout|have timeout/;
// 带选项的 `ps`：本车 ps 是 **BusyBox 1.27.2**，`-e` / `-o` / `-ef` 全部 `invalid option` ✗
//（2026-12-04 实测：旧探针里的 `ps -eo comm …` **没有任何输出** ⇒ 进程检查是"瞎的"却看不出来）
const PS_WITH_OPTS = /\bps\s+-[A-Za-z]/;
// 消息函数里的**反引号**：shell 会把它当**命令替换**执行掉 ⇒ 句子被静默掏空 ✗
//（2026-12-04 真踩到：`say "…是 \`build: unit\`…"` 打出 `build:: not found`，句子变成"应用包是 ，由…" ✗）
const BACKTICK_IN_MESSAGE = /^(?:say|note|warn|ok|bad|echo)\s+[\s\S]*`/;

const failures = [];
let checks = 0;
const check = (ok, message) => {
  checks += 1;
  if (!ok) failures.push(message);
};

for (const entry of SCRIPTS) {
  const abs = path.join(ROOT, entry.rel);
  if (!fs.existsSync(abs)) {
    check(false, `${entry.rel} 不存在`);
    continue;
  }
  const bytes = fs.readFileSync(abs);
  const text = bytes.toString('utf8');
  const lines = text.split('\n');

  check(lines[0] === '#!/bin/sh', `${entry.rel}:1 必须以 #!/bin/sh 开头（车机是 busybox ash）`);
  check(!bytes.includes(13), `${entry.rel} 含 CR 字节（必须是 LF：脚本经 ssh "sh -s" 喂入）`);

  if (entry.carSide) {
    // 必须真的带兜底：光删掉裸用法不够，否则车机上就没有任何超时保护
    check(GUARDED.test(text), `${entry.rel} 没有 timeout 兜底（车机没有 timeout ⇒ 必须自带 fallback）`);
    lines.forEach((line, i) => {
      if (/^\s*#/.test(line)) return; // 注释里提到 timeout 是说明文字，不算裸用法
      if (/\btimeout\b/.test(line) && !GUARDED.test(line)) {
        check(false, `${entry.rel}:${i + 1} 裸 timeout（车机上 not found，命令根本不会跑）：${line.trim().slice(0, 70)}`);
      }
      if (PS_WITH_OPTS.test(line)) {
        check(false, `${entry.rel}:${i + 1} 带选项的 ps（busybox ps 只认裸 ps，-e/-o/-ef 实测 invalid option ⇒ 会静默无输出）：${line.trim().slice(0, 70)}`);
      }
      if (BACKTICK_IN_MESSAGE.test(line.trim())) {
        check(false, `${entry.rel}:${i + 1} 消息串里有反引号（shell 会当命令替换执行掉 ⇒ 句子被掏空）：${line.trim().slice(0, 70)}`);
      }
    });
  }
}

if (failures.length === 0) {
  console.log(`oncar-scripts: ${checks} checks, 0 failures（${SCRIPTS.length} 个脚本：shebang / LF / 车机侧无裸 timeout + 有兜底）`);
  process.exit(0);
}
console.log(`oncar-scripts: ${failures.length} 处需要修（否则上车会静默失败/假通过）`);
for (const failure of failures) console.log('  - ' + failure);
process.exit(1);
