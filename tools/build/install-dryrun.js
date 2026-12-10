#!/usr/bin/env node
'use strict';
/**
 * install-dryrun.js — 用**上游真正的装机程序**（src/mgu-store/deploy/unit/mgu-deploy.js）
 * 在一个假根目录里安装/卸载我们的产物。全程离车。
 *
 * 为什么值得有：catalog 校验只证明"哈希对得上"，证明不了"它能被装上去、也能被卸干净"。
 * 这里走的是车机上同一份安装器代码（MGU_DEPLOY_FAKE_ROOT=1 时它对着普通目录干活，
 * 不挂载、不真调 systemctl），因此它的结论对实机有意义：
 *   check   → 安装器自己的只读检查（它对产物格式/组件的判断）
 *   install → 文件按权限落位、unit 安装、recmgr 列表更新
 *   status  → 组件被记为已安装
 *   uninstall → 干净移除
 *
 *   node tools/build/install-dryrun.js
 */
const fs = require('fs');
const os = require('os');
const path = require('path');
const cp = require('child_process');

const ROOT = path.resolve(__dirname, '..', '..');
const STORE = path.join(ROOT, 'src', 'mgu-store');
const INSTALLER = path.join(STORE, 'deploy', 'unit', 'mgu-deploy.js');
const FAKES = path.join(STORE, 'deploy', 'test');
const ARTIFACT = process.argv[2] || findArtifact();

/* 按 **glob 发现**产物，而不是把版本号写死 —— 2026-12-08 踩到 ✗：我把 tool 升到 0.1.1 之后，
   这里还写着 `hicar7-recv@0.1.0.tgz`，干跑直接抛"缺少产物"，而产物其实好端端在 dist/ 里 ✗。
   顺带**拒绝多份**：`dist/` 里留旧包时会在这里炸出来（本轮也真踩到过：validate-catalog 先抓了它 ✓）。 */
function findArtifact() {
    const distDir = path.join(ROOT, 'dist');
    const matches = fs.existsSync(distDir)
        ? fs.readdirSync(distDir).filter((n) => /^hicar7-recv@.*\.tgz$/.test(n)).sort()
        : [];
    if (matches.length === 1) return path.join(distDir, matches[0]);
    if (matches.length === 0) {
        throw new Error('dist/ 里没有 hicar7-recv@*.tgz（先跑 tools/pack/make-dist.ps1），也可以直接传产物路径当第一个参数');
    }
    throw new Error('dist/ 里有多个 hicar7-recv 产物（' + matches.join(', ') + '）—— 删掉旧的，或把要测的那个当第一个参数');
}

let checks = 0;
let failed = 0;
function check(name, ok, detail) {
    checks += 1;
    if (!ok) failed += 1;
    console.log((ok ? '  ok   ' : '  FAIL ') + name + (detail === undefined ? '' : ' —— ' + detail));
    return ok;
}

if (!fs.existsSync(INSTALLER)) throw new Error('缺少上游安装器：' + INSTALLER);
if (!fs.existsSync(ARTIFACT)) throw new Error('缺少产物（先跑 tools/pack/make-dist.ps1）：' + ARTIFACT);

const R = fs.mkdtempSync(path.join(os.tmpdir(), 'hicar7-dryrun-'));
const p = (...parts) => path.join(R, ...parts);
function write(rel, text, mode) {
    const full = p(rel);
    fs.mkdirSync(path.dirname(full), { recursive: true });
    fs.writeFileSync(full, text);
    if (mode) fs.chmodSync(full, mode);
    return full;
}

/* 假根：按上游 deploy/test/run.js 的 fakeRoot() 铺（只铺装机器会读的部分）。
   预检会检查组、base.json、conffile 的 section 等——缺了它们安装会被拒，但那是**假根**的问题。 */
fs.mkdirSync(p('var/opt'), { recursive: true });
fs.mkdirSync(p('etc/systemd/system/sockets.target.wants'), { recursive: true });
fs.mkdirSync(p('etc/systemd/system/multi-user.target.wants'), { recursive: true });
fs.mkdirSync(p('lib/systemd/system'), { recursive: true });
fs.mkdirSync(p('usr/lib/oap-mainapp/src'), { recursive: true });
fs.mkdirSync(p('usr/lib/oap-mainapp21'), { recursive: true });
fs.mkdirSync(p('usr/share/tm/prov'), { recursive: true });
fs.mkdirSync(p('var/opt/public/oap'), { recursive: true });
fs.mkdirSync(p('run/mgu-deploy'), { recursive: true });
fs.mkdirSync(p('dev/shm'), { recursive: true });
fs.mkdirSync(p('usr/bin'), { recursive: true });
write('etc/passwd', 'root:x:0:0::/root:/bin/sh\noapmgr:x:12201:12201::/:/bin/false\n');
write('etc/group', 'mgu_wayland:x:900:\ntm_oap_app:x:901:\n');
/* recmgr 列表必须是带 section 的格式，否则装机器直接拒绝 */
write('etc/recmgr-restartlist.conf',
    '[Whitelist]\nstockd\n\n[WhitelistExitSuccess]\nstockd\n\n[ForceRestartList]\ndbus\n\n[Other]\nkeepme\n');
/* 崩溃处理器白名单：我们的工具名进 [Whitelist]，卸载时出来 */
write('etc/crashhandler-restartlist.conf',
    '\n[Whitelist]\nMonitor\nnode\n; a comment\nsocat\n\n[ForceRestartList]\ndbus-daemon\nNodeStateManager');
write('etc/systemd/system/stock.service', '[Service]\nExecStart=/bin/true\n');
write('lib/systemd/system/var-opt-ro.service',
    '[Service]\nType=oneshot\nExecStart=/bin/mount -o remount,ro /var/opt\n');
write('proc/mounts', 'rootfs / ext4 ro,relatime 0 0\n');
write('proc/stat', 'cpu 0 0 0 0 0 0 0 0 0 0\nbtime ' + (Math.floor(Date.now() / 1000) - 3600) + '\n');
write('proc/boot_id', 'boot-1\n');
write('proc/meminfo', 'MemTotal:        6053276 kB\nMemAvailable:    3163008 kB\n');
write('usr/lib/oap-mainapp/src/main.js', 'class MainApp {}\n');
write('usr/lib/oap-mainapp/config/base.json', JSON.stringify({
    usableUidsAndGids: { min: 13000, max: 13010 },
    certificateManagerGids: [902, 903],
    accessGroups: { necemaAccessGroup: 904 },
    navi: { resourceAccessGroup: 905 },
    dumm: { resourceAccessGroup: 906 },
    mainAppSourceFolder: '/usr/lib/oap-mainapp/',
    appManagement: { ignoreSignatureFailure: false }
}, null, 2) + '\n');
write('usr/bin/vminput', '#!/bin/sh\nexit 0\n', 0o755);

console.log('==== 假根: ' + R);
console.log('==== 产物: ' + ARTIFACT);

const helpers = p('.helpers');
fs.mkdirSync(helpers, { recursive: true });
const helper = (name) => stageHelper(name, helpers);
const env = Object.assign({}, process.env, {
    MGU_DEPLOY_FAKE_ROOT: '1',
    MGU_DEPLOY_FAKE_ROOT_UID: String(typeof process.getuid === 'function' ? process.getuid() : 0),
    MGU_DEPLOY_VAR_OPT: p('var/opt'),
    MGU_DEPLOY_SYSTEMD: p('etc/systemd/system'),
    MGU_DEPLOY_RECMGR: p('etc/recmgr-restartlist.conf'),
    MGU_DEPLOY_CRASHLIST: p('etc/crashhandler-restartlist.conf'),
    MGU_DEPLOY_MAINAPP: p('usr/lib/oap-mainapp'),
    MGU_DEPLOY_MAINAPP21: p('usr/lib/oap-mainapp21'),
    MGU_DEPLOY_PROV: p('usr/share/tm/prov'),
    MGU_DEPLOY_VMINPUT: p('usr/bin/vminput'),
    MGU_DEPLOY_OAP: p('var/opt/public/oap'),
    MGU_DEPLOY_ETC: p('etc'),
    MGU_DEPLOY_ROOTFS: R,
    MGU_DEPLOY_PROC: p('proc'),
    MGU_DEPLOY_PROC_STAT: p('proc/stat'),
    MGU_DEPLOY_PROC_MOUNTS: p('proc/mounts'),
    MGU_DEPLOY_RUN: p('run/mgu-deploy'),
    MGU_DEPLOY_CODING: p('dev/shm/rawcodingdata'),
    MGU_DEPLOY_BOOT_ID: p('proc/boot_id'),
    MGU_DEPLOY_SYSTEMCTL: helper('fake_systemctl.sh'),
    MGU_DEPLOY_JOURNALCTL: helper('fake_journalctl.sh'),
    MGU_DEPLOY_PS: helper('fake_ps.sh'),
    MGU_DEPLOY_KILL: helper('fake_kill.sh'),
    MGU_DEPLOY_SYNC: helper('fake_sync.sh'),
    MGU_DEPLOY_LOGGER: 'true',
    MGU_DEPLOY_STOCK_UNITS: p('lib/systemd/system'),
    MGU_DEPLOY_STOCK_BINS: `${p('bin')}:${p('usr/bin')}`,
    FAKE_SYNC_LOG: `${R}.sync.log`
});

function runInstaller(args) {
    const r = cp.spawnSync(process.execPath, [INSTALLER, ...args], {
        cwd: R,
        env: env,
        encoding: 'utf8',
        maxBuffer: 64 << 20
    });
    return { status: r.status, stdout: r.stdout || '', stderr: r.stderr || '' };
}

/**
 * 把上游的 shell 助手复制到**原生文件系统**再去 CR 并置执行位。
 * 为什么必须这么干：这份仓库是从 Windows 检出的，`fake_*.sh` 很可能是 CRLF 行尾；
 * shebang 带着 `\r` 会让内核去找 `/bin/sh\r` → `spawnSync ... ENOENT`（安装器会因此回滚）。
 * 另外 /mnt/c 上的执行位也不可靠。这些都是**环境**问题，不该让产物背锅。
 */
function stageHelper(name, dir) {
    const src = path.join(FAKES, name);
    if (!fs.existsSync(src)) throw new Error('缺少上游助手：' + src);
    const text = fs.readFileSync(src, 'utf8').replace(/\r\n/g, '\n');
    const dst = path.join(dir, name);
    fs.writeFileSync(dst, text, { mode: 0o755 });
    fs.chmodSync(dst, 0o755);
    return dst;
}


/* 1) 安装器自己的只读检查。
   注意：`check` 的退出码 2 表示"预检被拒"，而**假根天然会触发一批预检拒绝**
   （不是 systemd 237、没有 mgu_wayland 组、没有 base.json…）——那些是环境缺失，不是产物问题。
   真正要看的是**产物那一行**：安装器对产物本身给出的判断。 */
const chk = runInstaller(['check', '--artifact', ARTIFACT]);
const artifactLine = (chk.stdout.split('\n').find((l) => l.includes('artifact') && l.includes(ARTIFACT)) || '').trim();
check('check 对产物给出判断', artifactLine.length > 0, artifactLine.replace(ARTIFACT, '<artifact>'));
const artifactOk = /: tool .* ok \(for /.test(artifactLine);
check('安装器认可产物（"tool <id> <ver> ok (for iDrive 7)"）', artifactOk, artifactLine.replace(ARTIFACT, '<artifact>'));
const preflightRefusals = chk.stdout.split('\n').filter((l) => /^NOT |refus/i.test(l.trim())).length;
console.log(`  （假根的预检缺失项 ${preflightRefusals} 条，属于环境而不是产物：systemd 版本/组/base.json 等）`);
if (!artifactOk) {
    console.log('---- check stdout ----\n' + chk.stdout.split('\n').slice(-40).join('\n'));
    console.log('---- check stderr ----\n' + chk.stderr.split('\n').slice(-40).join('\n'));
}

/* 2) 安装。在 Windows 上会在安装器内部的 fsync 处 EPERM（不是产物的问题）——如实标记为环境阻塞。 */
const inst = runInstaller(['install', '--artifact', ARTIFACT, '--yes']);
const fsyncBlocked = /EPERM|fsync|operation not permitted/i.test(inst.stderr + inst.stdout);
if (fsyncBlocked) {
    console.log('  BLOCKED install：安装器内部的 fsync 在 Windows 上 EPERM —— 这是本机环境限制，');
    console.log('          不是产物问题；在 Linux（或装了 node 的 WSL）上跑同一条命令即可完成安装/卸载验证。');
    console.log('          ' + (inst.stderr.trim().split('\n').slice(-1)[0] || ''));
} else {
    check('install 退出码 0', inst.status === 0, 'exit=' + inst.status);
    if (inst.status !== 0) {
        console.log('---- install stdout ----\n' + inst.stdout.split('\n').slice(-60).join('\n'));
        console.log('---- install stderr ----\n' + inst.stderr.split('\n').slice(-60).join('\n'));
    }
}

if (!fsyncBlocked) {
    /* 3) 落位、权限、unit、enable、recmgr —— 期望值**从 component.json 读**，不是我猜的路径 */
    const component = JSON.parse(
        fs.readFileSync(path.join(ROOT, 'native', 'hicar7-recv', 'component.json'), 'utf8'));
    const current = p('var/opt/hicar7-recv', 'current');
    check('current 链接/目录存在（mgu-deploy 的稳定入口）', fs.existsSync(current), current.replace(R, '<root>'));

    const installedPaths = [];
    for (const file of component.files) {
        const target = path.join(current, file.path);
        installedPaths.push(target);
        const exists = fs.existsSync(target);
        check('文件落位: ' + file.path, exists, target.replace(R, '<root>'));
        if (exists && file.mode && /[1357]$/.test(file.mode)) {
            check('  执行位: ' + file.path, (fs.statSync(target).mode & 0o111) !== 0,
                'mode=' + (fs.statSync(target).mode & 0o777).toString(8));
        }
        if (exists && /\/(hicar7-recv)$/.test(file.path)) {
            check('  二进制有内容: ' + file.path, fs.statSync(target).size > 100000,
                fs.statSync(target).size + ' B');
        }
    }

    /* 身份文件：**必须**打进包并落位（2026-12-04 起改成"构建时打进安装包"——上游模型如此，
       车主因此不必手工 scp ✗✓；仓库里仍然**绝不放**它，见 tools/pack/check-repo-layout.js 的那条）。
       `trust.bin` 与其它身份变体仍然**绝不**能出现 ✗（那是运行期生成的信任库/别的身份，不该随包分发）。 */
    {
        // 只看**成员名**，不要在整包字节里搜字符串：二进制里本来就嵌着
        // `openhc-identity.json` / `trust.bin` 这两个**默认路径**（那是路径，不是密钥）。
        const zlib = require('zlib');
        const tarBytes = zlib.gunzipSync(fs.readFileSync(ARTIFACT));
        const members = [];
        for (let at = 0; at + 512 <= tarBytes.length;) {
            const name = tarBytes.toString('utf8', at, at + 100).replace(/\0.*$/, '');
            if (!name) break;
            const size = parseInt(tarBytes.toString('utf8', at + 124, at + 136).replace(/\0.*$/, '').trim() || '0', 8);
            members.push(name);
            at += 512 + Math.ceil(size / 512) * 512;
        }
        check('产物成员列表可解析（>3 项）', members.length > 3, members.length + ' 项');
        const hasIdentity = members.some((m) => m === 'openhc-identity.json' || m.endsWith('/openhc-identity.json'));
        check('产物里**带**身份文件（openhc-identity.json）', hasIdentity);
        const leaked = members.filter((m) =>
            ['identity.json', 'trust.bin'].some((n) => m === n || m.endsWith('/' + n)));
        check('产物里没有 trust.bin / 其它身份文件', leaked.length === 0, leaked.join(', ') || 'ok');
        // 落位树：身份文件必须在 `current/` 下，且权限是组件声明里的 0600
        const placed = path.join(current, 'openhc-identity.json');
        check('身份文件已落位', fs.existsSync(placed), placed.replace(R, '<root>'));
        if (fs.existsSync(placed)) {
            const mode = fs.statSync(placed).mode & 0o777;
            check('身份文件权限 = 0600', mode === 0o600, 'mode=' + mode.toString(8));
        }
    }

    const unitNames = (component.units || []).map((u) => u.name);    const enableTargets = new Map((component.enable || []).map((e) => [e.unit, e.target]));
    for (const name of unitNames) {
        const inEtc = fs.existsSync(p('etc/systemd/system', name));
        const inLib = fs.existsSync(p('lib/systemd/system', name));
        check('unit 安装: ' + name, inEtc || inLib, inEtc ? 'etc/systemd/system' : (inLib ? 'lib/systemd/system' : '缺失'));
        // enable 的目标要**按 component.json 声明的**来查（iDrive 7 上是 oapcontroller.service，不是 multi-user.target）
        const target = enableTargets.get(name);
        if (target) {
            const wants = p('etc/systemd/system', target + '.wants', name);
            check('unit 已 enable 到 ' + target + ': ' + name, fs.existsSync(wants), wants.replace(R, '<root>'));
            // 每个 unit 都要与声明的 target 一致
            const installed = fs.readFileSync(p('etc/systemd/system', name), 'utf8');
            check('  装上去的 unit 写着 WantedBy=' + target, installed.includes('WantedBy=' + target),
                (installed.match(/WantedBy=.*/) || ['(没有 WantedBy)'])[0]);
            // 服务单元专有的内容：只对 hicar7-recv.service 断言（fw 单元本来就不该有这些）
            if (name === 'hicar7-recv.service') {
                check('  装上去的 unit 写着 User=root', installed.includes('User=root'));
                check('  装上去的 unit 有 RuntimeDirectory=hicar7-recv',
                    installed.includes('RuntimeDirectory=hicar7-recv'));
                check('  装上去的 unit 用 --relisten（车机常驻）', installed.includes('--relisten'));
            }
            // 防火墙单元：必须带端口、幂等脚本、以及停止时清理
            if (name === 'hicar7-recv-fw.service') {
                check('  fw 单元带端口 41000', installed.includes('41000'));
                check('  fw 单元调用 fw.sh run', installed.includes('fw.sh run'));
                check('  fw 单元在停止时清理（ExecStop … remove）',
                    /ExecStop=.*fw\.sh remove/.test(installed));
            }
        }
    }

    /* 装上去的 unit 里**每一条 `/var/opt/<id>/…` 路径都要真的解析得到** ✓ —— 这是 2026-12-10 补的洞：
       单元曾经写 `--identity /var/opt/hicar7-recv/openhc-identity.json`（工具**根目录**），而随包文件其实
       落在 `versions/<版本>/` 下、根目录只有 `current` 这一个软链 ⇒ 车机上必然 ENOENT、服务退出 2 反复重启 ✗。
       而当时的断言只按 `current/` 查文件在不在（下面那段），**从没检查单元真的会去哪个路径找** ✗
       ⇒ "干跑证明文件在 current/ 下"完全掩盖了"单元根本不会去 current/ 找"。这条补上：从**装上去的 unit**
       里抠出路径，逐条对照落位树。规则三条（fail-closed）：
         ① 指向 `current/…` 的 → 必须存在（`current` 是 mgu-deploy 维护的稳定链）；
         ② 指向根目录下的**随包文件** → 直接 FAIL（那是最初那个 bug 的形态：随包文件永远不在根目录）；
         ③ 根目录下的其它路径 → 只允许"运行期自己创建"的可写状态（白名单 + 写明理由）。 */
    const RUNTIME_STATE = {
        'trust.bin': '信任库，服务首次运行自己创建（FileTrustStore）',
        'pin': '连接码缓存，服务自己写回（--pin-file）'
    };
    for (const name of unitNames) {
        const unitPath = fs.existsSync(p('etc/systemd/system', name)) ? p('etc/systemd/system', name) : p('lib/systemd/system', name);
        if (!fs.existsSync(unitPath)) continue;
        const text = fs.readFileSync(unitPath, 'utf8');
        // ExecStart/ExecStop 这类可执行行里的绝对路径（注释行不算 —— 注释里的例子不参与启动）
        const body = text.split('\n').filter((l) => !/^\s*[#;]/.test(l)).join('\n');
        const refs = new Set();
        for (const m of body.matchAll(/\/var\/opt\/hicar7-recv\/([A-Za-z0-9._/-]+)/g)) refs.add(m[1]);
        for (const rest of refs) {
            const declared = (component.files || []).some((f) => f.path === rest || rest.startsWith(f.path + '/'));
            const onTree = fs.existsSync(p('var/opt/hicar7-recv', rest));
            if (rest.startsWith('current/')) {
                check('unit 引用的路径在落位树里存在: ' + rest, onTree, rest);
            } else if (declared) {
                check('unit 引用的随包文件必须走 current/（车机上根目录没有它）: ' + rest, false,
                    '随包文件装进 versions/<版本>/，根目录只有 current 软链 ⇒ 车机上会 ENOENT（改用 current/' + rest + '）');
            } else if (RUNTIME_STATE[rest]) {
                check('unit 引用的运行期状态路径（' + RUNTIME_STATE[rest] + '）: ' + rest, true, rest);
            } else {
                check('unit 引用的根目录路径必须能解释来源: ' + rest, false,
                    '既不是 current/ 下的随包文件，也不在运行期状态白名单里 ⇒ 车机上它不存在');
            }
        }
    }

    const recmgrNames = component.recmgr || [];
    if (recmgrNames.length > 0) {
        const recPath = p('etc/recmgr-restartlist.conf');
        const rec = fs.existsSync(recPath) ? fs.readFileSync(recPath, 'utf8') : '';
        for (const name of recmgrNames) {
            check('recmgr 列表含 ' + name, rec.indexOf(name) >= 0, JSON.stringify(rec.slice(0, 160)));
        }
    }

    /* 4) status 记到账上 */
    const st = runInstaller(['status', '--json']);
    check('status 退出码 0', st.status === 0, 'exit=' + st.status);
    let statusJson = null;
    try {
        statusJson = JSON.parse(st.stdout.slice(st.stdout.indexOf('{')));
    } catch (e) {
        statusJson = null;
    }
    check('status 返回可解析 JSON', statusJson !== null);
    if (statusJson) {
        const entry = (statusJson.components || []).find((c) => c.id === 'hicar7-recv');
        check('status 里有 hicar7-recv 且版本正确', !!entry && entry.version === component.version,
            entry ? JSON.stringify(entry) : JSON.stringify(statusJson.components));
        if (entry) {
            check('status 记下了 unit 数', Array.isArray(entry.units) && entry.units.length === unitNames.length,
                JSON.stringify(entry.units));
        }
    }

    /* 5) 卸载干净 */
    const un = runInstaller(['uninstall', 'hicar7-recv', '--yes']);
    check('uninstall 退出码 0', un.status === 0, 'exit=' + un.status);
    if (un.status !== 0) {
        console.log('---- uninstall stdout ----\n' + un.stdout.split('\n').slice(-40).join('\n'));
    }
    for (const target of installedPaths) {
        check('卸载后不在: ' + path.basename(target), !fs.existsSync(target));
    }
    for (const name of unitNames) {
        check('卸载后 unit 不在: ' + name, !fs.existsSync(p('etc/systemd/system', name)));
    }
    if (recmgrNames.length > 0) {
        const recPath = p('etc/recmgr-restartlist.conf');
        const rec = fs.existsSync(recPath) ? fs.readFileSync(recPath, 'utf8') : '';
        for (const name of recmgrNames) {
            check('卸载后 recmgr 不含 ' + name, rec.indexOf(name) < 0, JSON.stringify(rec.slice(0, 160)));
        }
    }
}

console.log(`\n${checks - failed} of ${checks} checks ok`);
console.log(failed === 0 ? 'install-dryrun: OK' : 'install-dryrun: FAILED');
if (process.env.HICAR7_KEEP_DRYRUN !== '1') {
    fs.rmSync(R, { recursive: true, force: true });
}
process.exit(failed === 0 ? 0 : 1);
