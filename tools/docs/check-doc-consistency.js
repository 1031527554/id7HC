// 文档与代码一致性自检（退出码即结论）：防止两类静默漂移 ✗
//   A) "XX 还没做/未移植"这类断言在代码做完之后**留在文档里** ✗；
//   B) **同一个基线在两个入口写成两个数** ✗ —— 2026-12-04 实测：README 写 `25031 checks / 673 用例`、
//      handoff 写 `25066 / 678`，而当时的 R4 只查"**单文件内部**唯一" ⇒ 跨文件不一致**照样退出 0** ✗✗。
//      这次把 R4 改成真的跨文件（R4a/R4b）+ 对产物尺寸做**真值**比对（R4c）。
//
// 规则（每条失败都带规则号与 file:line）：
//   R1  禁用词：未移植 / 尚未移植 / 还没移植 / 尚未实现 —— 除非该行本身说明它是**有意/确实**未做
//       （文件分享确实没做 ✓、或"当时未做、现已实现"这类历史说明 ✓）。
//   R2  麦克风状态：同一行出现「麦克风」且出现「未做/未移植」⇒ 必须同时提到「无线」
//       （无线路径确实暂不支持 ✓，见 docs/audio.md §16.5；其余说法都过期 ✗）。
//   R2b 段感知：在"明确未做/不要期待/已知限制"标题下，**只写名词**的麦克风条目也算过期 ✗。
//   R3  正向检查：README.md 必须**明确写出麦克风已实现且默认关闭** ✓（防止它被静默删掉 ✗）。
//   R4a **跨文件**一致：C++ 基线「N checks / M 用例」（含 `N checks, 0 failures, M cases`）在
//       「当前基线文档」里只能有**一个**取值 —— 旧实现只查单文件内部唯一 ✗，跨文件漂移照样放过 ✗。
//   R4b **跨文件**一致：应用套件计数（`应用…NNN checks` 或 `run-tests.js … NNN checks`）只能有一个取值。
//   R4c **真值**检查：文档里写的产物尺寸（`catalog ↔ 产物` 那行）必须等于磁盘 `dist/*.tgz` 的**实际**字节数
//       （只让文档彼此一致不够 ✗ —— 产物会随每次重新打包变大）。
//   R4d **与实测基线核对**：文档里的 C++/应用计数必须等于 `tools/build/baseline.json`（总闸用**本次真跑**的值核对它）。
//       R4a/R4b 只保证"文档之间一致" ⇒ **两边一起写错照样绿** ✗ —— 2026-12-04 真踩到（日志功能加用例后
//       C++ 25066→25106、应用 280→457，文档没跟上，而门禁全绿 ✗）。
//   R5  "明确未做"清单必须两处一致（README.md 与 docs/handoff.md）。
//   ＋  每次运行**先跑自检**：用临时目录造"应红/应绿"的样例，证明上面这些规则真的会响。
//       规则失效 ⇒ 自检红 ⇒ 退出 1（"检查器自己没牙"必须先被抓住 ✗）。
//
// 跑法：node tools/docs/check-doc-consistency.js [--dir <仓库根>]
'use strict';

const fs = require('fs');
const os = require('os');
const path = require('path');

const args = process.argv.slice(2);
const dirIndex = args.indexOf('--dir');
const root = dirIndex >= 0 && args[dirIndex + 1]
  ? path.resolve(args[dirIndex + 1])
  : path.resolve(__dirname, '..', '..');

// 台账（porting-notes.md）是**历史记录** ✓：它按时间写"当时还没做"，翻旧账没有意义 ✗。
const SKIP_FILES = new Set(['porting-notes.md']);

const FORBIDDEN = /未移植|尚未移植|还没移植|尚未实现/;
// 允许：明确的"确实/有意未做"、历史说明（当时未做/现已实现）、或列表标题。
const ALLOWED_CONTEXT = /文件分享|有意|确实未做|当时未做|现已实现|明确清单|还没做（明确清单）/;

// 「当前基线」文档：写的是"现在是多少"⇒ 必须彼此一致（R4a/R4b）、且与磁盘产物一致（R4c）。
// **历史切片文档**（audio.md / receiver-session.md 等里的"本切片实测 N checks"）故意不在其内 ✓ ——
// 那是当时的证据，改了就是伪造证据 ✗。
const CURRENT_DOCS = [
  'README.md',
  'docs/handoff.md',
  'docs/verification-status.md',
  'docs/on-car-runbook.md',
];

const LIMITATION_KEYWORDS = [
  '跨路混音',
  'DIRECT/P2P',
  'USB 有线',
  '文件分享',
  'H.264 特例',
];

function toRel(base, file) {
  return path.relative(base, file).split(path.sep).join('/');
}

function listMarkdown(dir) {
  const out = [];
  const walk = (current) => {
    for (const entry of fs.readdirSync(current, { withFileTypes: true })) {
      const full = path.join(current, entry.name);
      if (entry.isDirectory()) {
        walk(full);
      } else if (entry.isFile() && entry.name.endsWith('.md') && !SKIP_FILES.has(entry.name)) {
        out.push(full);
      }
    }
  };
  walk(dir);
  return out;
}

function addTo(map, key, at) {
  if (!map.has(key)) map.set(key, []);
  map.get(key).push(at);
}

// 基线取证：把「当前基线文档」里的三类口径抓出来。
// 注意 C++ 有**两种**书写风格，都要认：
//   `25066 checks / 678 用例`  与  `23962 checks, 0 failures, 494 cases`
// C++ 基线的两种书写（R4a 与 R4d **共用同一份规则** ⇒ 两处规则不会各自漂移 ✗）
const CPP_SHAPES = [
  /(\d{4,6})\s*checks?\s*\/\s*(\d{2,6})\s*(?:用例|cases)/g,
  /(\d{4,6})\s*checks?,\s*0\s*failures,\s*(\d{2,6})\s*(?:用例|cases)/g,
];

/** 一行里出现的所有 C++ 基线（每次重置 lastIndex ✓） */
function cppBaselinesInLine(line) {
  const out = [];
  for (const shape of CPP_SHAPES) {
    shape.lastIndex = 0;
    let match;
    while ((match = shape.exec(line)) !== null) {
      out.push({ checks: Number(match[1]), cases: Number(match[2]), text: `${match[1]}/${match[2]}` });
    }
  }
  return out;
}

/** 一行的"应用套件计数"；没有就返回 null。
 *  三个必须的护栏（都是实测踩出来的）：
 *   ① 先剥掉 `N of N checks ok` 这类**干跑结论句** ⇒ 不会把 `应用构建 … 13 of 13 checks ok` 的 13 当计数 ✗；
 *   ② `\b` ⇒ 不会把 `25066 checks` 里的 `5066` 当数 ✗；
 *   ③ **计数必须出现在"应用 / run-tests.js"附近 40 字符内** ⇒ 散文行里"顺带提到别的 checks 数"
 *      不会被误当成应用套件计数 ✗（2026-12-04 实测：我在 handoff 一行里写了"应用…预期 10 checks"，
 *      宽松匹配就把 10 当成了应用套件计数 ⇒ R4b/R4d 双双假红 ✗）。 */
function appSuitCountInLine(line) {
  const stripped = line.replace(/\b\d+\s+of\s+\d+\s+checks\s+ok\b/g, '');
  for (const anchor of [/应用/g, /run-tests\.js/g]) {
    anchor.lastIndex = 0;
    let m;
    while ((m = anchor.exec(stripped)) !== null) {
      const tail = stripped.slice(m.index, m.index + 40);
      const found = /\b(\d{2,4})\s*checks\b/.exec(tail);
      if (found) return Number(found[1]);
    }
  }
  return null;
}

function collectCurrentNumbers(root) {
  const cpp = new Map();    // "checks/用例" -> ["file:line", ...]
  const app = new Map();    // "checks"      -> ["file:line", ...]
  const sizes = [];         // { kind:'app'|'tool', value:Number, at }

  for (const rel of CURRENT_DOCS) {
    const abs = path.join(root, rel);
    if (!fs.existsSync(abs)) continue;
    const lines = fs.readFileSync(abs, 'utf8').split(/\r?\n/);
    lines.forEach((line, index) => {
      const at = `${rel}:${index + 1}`;
      for (const item of cppBaselinesInLine(line)) addTo(cpp, item.text, at);
      const appCount = appSuitCountInLine(line);
      if (appCount !== null) addTo(app, String(appCount), at);
      // 产物尺寸：`catalog ↔ 产物` 那行里的 `app **83,472 B**` / `tool **934,501 B**`
      if (/catalog/.test(line) && /产物/.test(line)) {
        const appMatch = /app\s*\**\s*([\d,]+)\s*B/.exec(line);
        const toolMatch = /tool\s*\**\s*([\d,]+)\s*B/.exec(line);
        if (appMatch) sizes.push({ kind: 'app', value: Number(appMatch[1].replace(/,/g, '')), at });
        if (toolMatch) sizes.push({ kind: 'tool', value: Number(toolMatch[1].replace(/,/g, '')), at });
      }
    });
  }
  return { cpp, app, sizes };
}

function analyze(root) {
  const files = [];
  const docsDir = path.join(root, 'docs');
  if (fs.existsSync(docsDir)) files.push(...listMarkdown(docsDir));
  const readme = path.join(root, 'README.md');
  if (fs.existsSync(readme)) files.push(readme);

  const failures = [];
  const fail = (rule, at, message) => failures.push({ rule, at, message });

  // ── R1 / R2 / R2b：逐行（带段感知）
  for (const file of files) {
    const rel = toRel(root, file);
    const lines = fs.readFileSync(file, 'utf8').split(/\r?\n/);
    // "## 6. 明确未做（不要期待）"这类**标题**下的条目，行内往往只写名词 ✓
    //（例："- **麦克风**采集通路；"✗）⇒ 逐行规则看不到 ✗，必须记住当前标题 ✓。
    let limitationSection = false;
    lines.forEach((line, index) => {
      const at = `${rel}:${index + 1}`;
      if (/^#{1,6}\s/.test(line)) {
        limitationSection = /明确未做|不要期待|已知限制|还没做（明确清单）/.test(line);
      }
      if (FORBIDDEN.test(line) && !ALLOWED_CONTEXT.test(line)) {
        fail('R1', at, `出现禁用词（未移植/尚未实现）：${line.trim().slice(0, 90)}`);
      }
      const micSaysDone = /已实现|默认关闭|无线|当时未做/.test(line);
      if (line.includes('麦克风') && /未做|未移植/.test(line) && !micSaysDone &&
          !ALLOWED_CONTEXT.test(line)) {
        fail('R2', at, `说"麦克风未做"但没提无线路径（若确已实现请改）：${line.trim().slice(0, 80)}`);
      }
      if (limitationSection && line.includes('麦克风') && !micSaysDone && !/文件分享/.test(line)) {
        fail('R2b', at, `在"明确未做/不要期待"标题下列了麦克风（现已实现 ✓ 默认关 ✓）：${line.trim().slice(0, 80)}`);
      }
    });
  }

  // ── R3：README 必须写明麦克风已实现且默认关闭。
  const readmeAbs = path.join(root, 'README.md');
  if (fs.existsSync(readmeAbs)) {
    const micOk = fs.readFileSync(readmeAbs, 'utf8')
      .split(/\r?\n/)
      .some((line) => line.includes('麦克风') && (line.includes('已实现') || line.includes('默认关闭')));
    if (!micOk) fail('R3', 'README.md', '没有写明"麦克风已实现且默认关闭"（防止被静默删掉 ✗）');
  }

  // ── R4a / R4b：**跨文件**基线一致（旧实现只查单文件内部唯一 ⇒ 跨文件漂移照样放过 ✗）
  const nums = collectCurrentNumbers(root);
  const reportUnique = (rule, map, label) => {
    if (map.size <= 1) return;
    const detail = [...map.entries()]
      .map(([value, ats]) => `${value} @ ${ats.join('、')}`)
      .join('；');
    fail(rule, '（跨文件）', `${label}不唯一：${detail} —— 当前基线文档之间必须写同一个数`);
  };
  reportUnique('R4a', nums.cpp, 'C++ 基线（N checks / M 用例）');
  reportUnique('R4b', nums.app, '应用套件计数（N checks）');

  // ── R4d：**与实测基线核对**（R4a/R4b 只保证"文档之间"一致 ⇒ 两边一起写错它照样绿 ✗；
  //    这是本轮真踩到的：日志功能加了用例（C++ 25066→25106、应用 280→457），文档没跟上 ✗）
  const baselinePath = path.join(root, 'tools', 'build', 'baseline.json');
  if (!fs.existsSync(baselinePath)) {
    fail('R4d', '（基线文件）', '缺少 tools/build/baseline.json —— R4d 无法核对文档数字（跑总闸会给出实测值）');
  } else {
    const baseline = JSON.parse(fs.readFileSync(baselinePath, 'utf8'));
    for (const rel of CURRENT_DOCS) {
      const abs = path.join(root, rel);
      if (!fs.existsSync(abs)) continue;
      const lines = fs.readFileSync(abs, 'utf8').split(/\r?\n/);
      lines.forEach((line, index) => {
        const at = `${rel}:${index + 1}`;
        for (const item of cppBaselinesInLine(line)) {
          if (item.checks !== baseline.cpp_checks || item.cases !== baseline.cpp_cases) {
            fail('R4d', at, `C++ 基线与实测不一致：文档写 ${item.text}，基线是 ${baseline.cpp_checks}/${baseline.cpp_cases}`);
          }
        }
        const appCount = appSuitCountInLine(line);
        if (appCount !== null && appCount !== baseline.app_checks) {
          fail('R4d', at, `应用套件计数与实测不一致：文档写 ${appCount}，基线是 ${baseline.app_checks}`);
        }
        // 干跑计数：`45 of 45` / `45/45`（一行里可能同时出现装机与链接两个 ⇒ 先收齐所有 N/M 对，
        // 再要求"该行提到的那个干跑的计数**在集合里**" ✓ —— 避免"两个计数谁属于谁"的歧义误报 ✗）
        const pairs = [];
        const pairRe = /\b(\d{2,4})\s*(?:of|\/)\s*(\d{2,4})(?:\s*checks\s*ok)?/g;
        let pm;
        while ((pm = pairRe.exec(line)) !== null) pairs.push(`${pm[1]}/${pm[2]}`);
        if (/装机干跑|install-dryrun/.test(line) &&
            pairs.length > 0 && !pairs.includes(`${baseline.install_dryrun_checks}/${baseline.install_dryrun_checks}`)) {
          fail('R4d', at, `装机干跑计数与实测不一致：文档写 ${pairs.join('、')}，基线是 ${baseline.install_dryrun_checks}/${baseline.install_dryrun_checks}`);
        }
        if (/链接干跑|app-link-dryrun/.test(line) &&
            pairs.length > 0 && !pairs.includes(`${baseline.app_link_checks}/${baseline.app_link_checks}`)) {
          fail('R4d', at, `链接干跑计数与实测不一致：文档写 ${pairs.join('、')}，基线是 ${baseline.app_link_checks}/${baseline.app_link_checks}`);
        }
      });
    }
  }

  // ── R4c：产物尺寸必须等于 dist/ 里**真实**的字节数（不只是文档彼此一致 ✓）
  const distDir = path.join(root, 'dist');
  const sizeOf = (prefix) => {
    if (!fs.existsSync(distDir)) return null;
    const hit = fs.readdirSync(distDir).find((name) => name.startsWith(prefix) && name.endsWith('.tgz'));
    return hit ? fs.statSync(path.join(distDir, hit)).size : null;
  };
  const actualSize = { app: sizeOf('hicar7_app@'), tool: sizeOf('hicar7-recv@') };
  for (const claim of nums.sizes) {
    const real = actualSize[claim.kind];
    if (real === null) continue; // 没有产物可比（门禁第 4 步另有 catalog↔产物 检查 ✓）
    if (real !== claim.value) {
      fail('R4c', claim.at,
        `产物尺寸与 dist/ 不一致：文档写 ${claim.kind} ${claim.value} B，磁盘上是 ${real} B`);
    }
  }

  // ── R5：**"明确未做"清单必须两处一致** ✓（README 与 handoff.md 是给不同人的两个入口，
  //        只改一处就会出现"一个说没做、一个说做了" ✗）。
  for (const name of ['README.md', 'docs/handoff.md']) {
    const file = path.join(root, name);
    if (!fs.existsSync(file)) continue;
    const text = fs.readFileSync(file, 'utf8');
    const missing = LIMITATION_KEYWORDS.filter((item) => !text.includes(item));
    if (missing.length > 0) {
      fail('R5', name, `"明确未做"清单缺项：${missing.join('、')} —— 两处入口必须一致 ✗`);
    }
  }

  return { fileCount: files.length, failures };
}

// ── 自检：用临时目录造"应红/应绿"的样例，证明规则真的会响（规则失效必须先被抓住 ✗）。
// 只造最小骨架：README + docs/{handoff,verification-status,on-car-runbook}.md + dist/ 两个产物。
function buildFixture(opts) {
  const base = fs.mkdtempSync(path.join(os.tmpdir(), 'doc-consistency-'));
  const docs = path.join(base, 'docs');
  fs.mkdirSync(docs, { recursive: true });
  fs.mkdirSync(path.join(base, 'dist'), { recursive: true });

  const limits = `明确未做：${LIMITATION_KEYWORDS.join(' / ')}`;
  const readme = [
    '# fixture',
    '麦克风已实现且默认关闭。',
    `C++：${opts.readmeCppChecks} checks / ${opts.readmeCppCases} 用例`,
    `wsl -d Ubuntu-22.04 -- bash -lc 'node tools/app/run-tests.js'   # ${opts.readmeApp} checks, 0 failures`,
    limits,
    '',
  ].join('\n');
  const handoff = [
    '# fixture handoff',
    `| C++ | ${opts.handoffCppChecks} checks / ${opts.handoffCppCases} 用例 |`,
    `| 应用套件 | ${opts.handoffApp} checks / 0 失败 |`,
    `| catalog ↔ 产物 | OK（app **${opts.claimApp} B**、tool **${opts.claimTool} B**） |`,
    limits,
    opts.extraLine || '',
    '',
  ].join('\n');

  fs.writeFileSync(path.join(base, 'README.md'), readme);
  fs.writeFileSync(path.join(docs, 'handoff.md'), handoff);
  // 基线文件：R4d 用它核对文档里的 C++/应用/两个干跑的计数（样例里的数字与上面的文案一致 ✓）
  fs.mkdirSync(path.join(base, 'tools', 'build'), { recursive: true });
  fs.writeFileSync(path.join(base, 'tools', 'build', 'baseline.json'), JSON.stringify({
    cpp_checks: opts.baselineCppChecks, cpp_cases: opts.baselineCppCases, app_checks: opts.baselineApp,
    install_dryrun_checks: opts.baselineInstall, app_link_checks: opts.baselineLink,
  }, null, 2) + '\n');
  // 这行是**假的阳性诱饵**：`N of N checks ok` 是干跑结论句，绝不能被当成"应用套件计数" ✗
  // （2026-12-04 实测：第一版 R4b 就是这么误报的 —— 现在由"全绿样例"守住）
  fs.writeFileSync(path.join(docs, 'verification-status.md'),
    '# stub\n| 应用构建 | `node tools/build/app-link-dryrun.js` | `13 of 13 checks ok` |\n');
  fs.writeFileSync(path.join(docs, 'on-car-runbook.md'), '# stub\n');
  fs.writeFileSync(path.join(base, 'dist', 'hicar7_app@0.1.0.tgz'), Buffer.alloc(opts.distApp, 0));
  fs.writeFileSync(path.join(base, 'dist', 'hicar7-recv@0.1.0.tgz'), Buffer.alloc(opts.distTool, 0));
  return base;
}

function runSelfTest() {
  const problems = [];
  const baseOpts = {
    readmeCppChecks: 10000, readmeCppCases: 500, handoffCppChecks: 10000, handoffCppCases: 500,
    readmeApp: 200, handoffApp: 200,
    claimApp: 1000, claimTool: 2000, distApp: 1000, distTool: 2000,
    baselineCppChecks: 10000, baselineCppCases: 500, baselineApp: 200, baselineInstall: 45, baselineLink: 13,
    extraLine: '',
  };
  const expect = (name, override, rule, want) => {
    const opts = Object.assign({}, baseOpts, override);
    const fixture = buildFixture(opts);
    try {
      const { failures } = analyze(fixture);
      const hit = failures.some((f) => f.rule === rule);
      if (want === 'clean') {
        if (failures.length > 0) {
          problems.push(`样例[${name}] 期望全绿，实际报 ${failures.length} 项（例：[${failures[0].rule}] ${failures[0].message}）`);
        }
      } else if (want === 'hit' && !hit) {
        problems.push(`样例[${name}] 期望 ${rule} 报红，实际没报 —— 规则失效 ✗`);
      }
    } finally {
      fs.rmSync(fixture, { recursive: true, force: true });
    }
  };

  expect('全绿（含 `N of N checks ok` 干跑结论句诱饵）', {}, null, 'clean');
  expect('C++ 跨文件不一致', { handoffCppChecks: 10001 }, 'R4a', 'hit');
  expect('应用套件跨文件不一致', { handoffApp: 201 }, 'R4b', 'hit');
  expect('产物尺寸与 dist 不一致', { claimApp: 1001 }, 'R4c', 'hit');
  expect('文档数字与实测基线不一致', { baselineCppChecks: 9999 }, 'R4d', 'hit');
  expect('禁用词仍在', { extraLine: 'hisight 层未移植。' }, 'R1', 'hit');

  return problems;
}

// ── 主流程：先自检，再扫真实仓库。
const selfProblems = runSelfTest();
if (selfProblems.length > 0) {
  console.log('doc-consistency: 自检失败（规则失效，先修规则）');
  for (const problem of selfProblems) console.log('  - ' + problem);
  process.exit(1);
}
console.log('doc-consistency: 自检 ok（6 个临时样例：全绿 0 误报；R1/R4a/R4b/R4c/R4d 各命中一次）');

const result = analyze(root);
if (result.failures.length === 0) {
  // 计数格式与门禁 `js_check` 认的一致（`N checks, 0 failures`）⇒ 门禁那行不会出现空括号 ✓
  console.log(`doc-consistency: ${result.fileCount} checks, 0 failures（${result.fileCount} 份文档，0 处过期断言；R4a/R4b 跨文件一致、R4c 与产物一致）`);
  process.exit(0);
}
console.log(`doc-consistency: ${result.failures.length} 处需要修（过期断言/基线不一致）`);
for (const failure of result.failures) {
  console.log(`  - [${failure.rule}] ${failure.at} ${failure.message}`);
}
process.exit(1);
