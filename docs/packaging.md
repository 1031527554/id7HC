# Store 打包骨架与离线验证（M1/M7 交接件）

- 日期：2026-11-26
- 对应里程碑：M7 的**离车部分**（打包形态与字段正确性）；上车安装仍要等 M2 有可用服务后
- 上游依据：mgu-store `docs/PUBLISHING.md`、`deploy/README.md`「Artifacts」、`native/mgu-updater/js/sources.js`（只读引用）

> ⚠️ **现在不要把 hicar7-recv 装到车上**：服务目前只是骨架（无参数时受监控空转，`--selftest` 自检通过），
> 装上去没有实际功能，还会占一个 tool 槽位。`mgu-repo.json` 里已标 `optional: true`。

## 1. 本仓库提供什么

| 文件 | 作用 | 依据 |
|---|---|---|
| [`mgu-repo.json`](../mgu-repo.json) | 源仓库描述（`schema: 1`）：`components[]` 里一条 `tool`（含 `service`）+ 一条 `app`（`build: "unit"`） | `sources.js:442-449` |
| [`native/hicar7-recv/component.json`](../native/hicar7-recv/component.json) | tool kit 清单：`files[]`（`build/hicar7-recv` → `hicar7-recv` 0755）、`check`、`requires`、`mguHmi` | `deploy/README.md:365-372` |
| [`native/hicar7-recv/build-service-zig.sh`](../native/hicar7-recv/build-service-zig.sh) | 构建服务 ELF（车机目标，`-Wl,-s`） | [`target-build.md`](target-build.md) |
| [`apps/hicar7_app/mgu-app.json`](../apps/hicar7_app/mgu-app.json) | 源码包清单：`tree: "package"`、`modules`、`sdk` | `docs/PUBLISHING.md:210-235` |
| `apps/hicar7_app/package/**` | 包树：`package.json`、`rhmiData/application.json`、图标 PNG | 同上 |

两种安装路径都在配置里：

- **分支通道（repo tree）**：车主在 Store 里 `Add source` → `owner/repo` → 选 `Branches`。车机读仓库根的 `mgu-repo.json`；
  `tool` 的单元由 updater 按 `service` 字段**现场合成**（这条路径**不读** `component.json`，`sources.js:467-469`）。
- **发布通道（releases/catalog）**：用 `deploy/hu artifact` 打出 `<id>@<version>.tgz` 工具包，附到 GitHub Release 或写进 `catalog.json`。

## 2. 离线验证：用 mgu-store 自己的工具打包

```powershell
cd hicar-id7\src\mgu-store            # 上游 checkout，只读使用
node deploy/hu artifact C:\...\hicar-id7\native\hicar7-recv --out C:\...\hicar-id7\tools\pack\out
```

原始输出：

```
C:\Users\<本机用户目录>\Documents\deepseek-harness\default-workspace\hicar-id7\tools\pack\out\hicar7-recv@0.1.1.tgz
97bfbe69d2ca8b88489b7c80dca9325055eb9e2fa7ecf729c3accf163070af71
```

产物内容（`tar -tvzf`，与 `deploy/README.md:367-368` 的约定一致）：

```
-rw-r--r-- 0/0     654  component.json
-rw-r--r-- 0/0     583  files/NOTICE
-rwxr-xr-x 0/0  223608  files/hicar7-recv     ← 车机目标 ELF，220 KB，MAX_GLIBC=2.16
```

服务二进制自身的证据（`build-service-zig.sh` 打印）：

```
hicar7-recv 0.1.1
selftest: ok (0.1.0)
size_human: 220K
MAX_GLIBC=GLIBC_2.16
VERDICT: OK（<= GLIBC_2.27）
```

## 3. 字段逐条对照上游校验代码（离线可证）

`service` 字段按 `sources.js:355-373` 的 `checkService` 逐条核过：

| 字段 | 我们的值 | 校验规则（源自 `sources.js`） | 结论 |
|---|---|---|---|
| `exec` | `hicar7-recv` | `FILE_NAME` `^[A-Za-z0-9_][A-Za-z0-9_.-]{0,99}$`（:344） | ✓ |
| `user` | `dynamic` | `root` / `dynamic` / 省略（:360） | ✓ |
| `groups` | `["video","tm_oap_app"]` | `^[a-z_][a-z0-9_-]{0,31}$`（:360） | ✓ |
| `environment` | `{"XDG_RUNTIME_DIR":"/run/wayland"}` | 键 `^[A-Z_][A-Z0-9_]{0,63}$`；值 `WORD`（:350,362） | ✓ |
| `runtimeDirectory` | `hicar7-recv` | `^[a-z0-9][a-z0-9_.-]{0,63}$`（:363） | ✓ |
| `after` | `["winston.service"]` | `UNIT`（:351,364） | ✓ |
| `wantedBy` | `oapcontroller.service` | `UNIT`（:364） | ✓ |
| `args` | 省略 | 省略合法（:356） | ✓ |

`components[]` 条目按 `sources.js:442-449`、`:459-470` 核过：

| 校验 | 规则 | 我们的值 |
|---|---|---|
| `schema === 1` 且有 `components[]` | `:445` | ✓ |
| `id` | `^[a-z0-9][a-z0-9_-]{0,63}$`（`catalog.js:12`） | `hicar7-recv`、`hicar7_app` ✓ |
| `kind` | `app` / `tool`（`:459`） | ✓ |
| `path` | `safeRel`：非空、非绝对、无 `\`、无 `.`/`..`/空段（`:247-250`） | `native/hicar7-recv`、`apps/hicar7_app` ✓ |
| id 唯一 | `:459` | ✓ |
| app 且 `build: "unit"` | 读 `<path>/mgu-app.json`（`:466`） | 文件存在 ✓ |
| tool 且带 `service` | 不读 `component.json`，用 `mgu-repo.json` 条目本身（`:467-469`） | ✓ |

## 4. 还缺什么（必须补，且有明确负责阶段）

| 缺口 | 影响 | 谁来补 |
|---|---|---|
| `package/rhmiData/uiDescriptions/ID7/{application.xml,uiDescription.json}` | 没有它们 app manager 不会注册入口点，**tile 不出现** | M7；这两个是**生成物**（上游同量级约 9 KB / 25 KB），应复用 `idrive7-apps` 的 `kit/tools/build.py` 由 `app.json` 生成，或按我们自己的注册结构生成 |
| `variantGroups/Common/texts`（`SID_HICAR7_TITLE` 等字符串） | 入口点没有标题 | M7（同上，随生成器产出） |
| `insertionStateId` 等菜单插入参数 | 现在是上游示例值 20974，**可能在菜单里插错位置或不可见** | M7，必须在实机确认 |
| 发布通道的 `units[]` | 走 releases/catalog 时单元要写进 tool kit（`deploy/README.md:368`） | M7；现在只走分支通道（`service` 现场合成） |
| `catalog.json`（schema 2） | 给"不想加源"的车主 | M7，用 `release/release.js` 或手写 |
| `npm-shrinkwrap.json` | 缺失时 deploy 会补空的（`deploy/README.md:479-486`） | M7 建议补真实内容 |
| 服务真功能 | 现在只有 `--version`/`--selftest`/空转 | M2 起 |
| **服务必须以 root 运行** | `DynamicUser` 的 uid 既不是应用 uid、也不是 root/`nobody`，**渲染器会拒绝它的视频帧文件**（`mgu-render/PROTOCOL.md:157-163`） | 已改：`mgu-repo.json` 的 `service.user` = `root`（见 [`media-input-path.md`](media-input-path.md) §4.3） |
| **渲染器 ≥0.6.26** | 装机是 0.6.12：缺 NV12(≥0.6.24)、整屏触摸区(≥0.6.25)、多指(≥0.6.21)、控制器分部件(≥0.6.22)、`alive()`(0.6.26) | M3 前用 Store 升级；写进依赖与用户文档 |

## 5. 实机验收路径（等 M2 之后）

1. `Add source` → 我们的仓库 → 选分支 → 组件应列出 `hicar7-recv`（tool）与 `hicar7_app`（app），
   且标注 `ID7`；不是 iDrive 8 的机器上应**列出但不安装**并说明原因。
2. 先只装 `hicar7-recv`，重启后确认：`systemctl status` 里单元存在、进程在跑、
   `mgu-recv --selftest` 返回 0；再确认**车机没有重启循环**（safe mode 名单、crash 名单）。
3. 再装 app：确认 **tile 出现**、能打开入口点、能读到服务的状态。
4. 最后测**任意顺序更新**（mgu-store `AGENTS.md:33-44`）：只更新被改的组件、重启后 Store 有 tile、其余仍可更新。

## 6. 发布布局：`catalog.json` + `dist/`（2026-11-26 已可离线验证）

上面 §1 走的是**分支通道**（车机构建源码包）；这一节补上**发布通道**：预打包的产物 + 目录清单。

```powershell
# 0) 身份文件**打进 tool 包**（2026-12-04 起，上游模型"构建时打进安装包" ✓）：
#    make-dist 从**仓库外**取一份（$env:HICAR7_IDENTITY，默认 ~/.config/hicar7/openhc-identity.json），
#    **暂存**进组件目录 → 打包器把它作为 files/openhc-identity.json（0600）打进包 → finally 里立刻删掉 ✓。
#    ⇒ 仓库里永远没有它；三道守卫：check-repo-layout / check-component-manifest / install-dryrun ✓。
# 1) 生成产物（需要 Windows 侧 node，因为要用 mgu-store 的 deploy/hu artifact）；
#    它会把仓库根的 catalog.json 一并放进 dist/，所以 dist/ 本身就是"可当源"的目录
powershell -ExecutionPolicy Bypass -File tools\pack\make-dist.ps1
# 2) 把第 1 步打印的 size/sha256 **自动**写回 catalog.json，并同步 dist/catalog.json（2026-12-02 加）
node tools/pack/sync-catalog.js
# 3) 用 mgu-store 自己的解析器校验 catalog.json，并核对每个产物的 size/sha256
node tools/pack/validate-catalog.js
# 4) 布局自检：产物与 catalog 并排、schema∈{1,2}、url 就地、size/sha 一致、dist/catalog.json 与根逐字节一致
node tools/pack/check-repo-layout.js
# 只读自检版（不改文件；CI/总闸可用）：node tools/pack/sync-catalog.js --check
```

**为什么不用再"手工跑两遍"**：`catalog.json` 的值来自第 1 步的产物 ⇒ 顺序必然是"先产物、后 catalog" ✓；
而 `dist/catalog.json` 是第 1 步复制的 ⇒ 更新完仓根那份后必须刷新 dist 里那份 ✓。
**2026-12-02 之前这是手工步骤，真的漏过一次** ✗（改了源码、重打了包、根 catalog 手工改对、却忘了刷新 dist 副本 ⇒ 
`check-repo-layout.js` 的"两份逐字节一致"当场 FAIL ✓）。现在由 `tools/pack/sync-catalog.js` **两条一起写** ✓，
它还会核对产物本身的 size/sha256 ⇒ 那一步不再靠人记 ✓；忘了跑也不会静默 ✓：布局检查会红 ✓。

`dist/` 里两个产物：

| 产物 | 形态 | 说明 |
|---|---|---|
| `hicar7-recv@0.1.1.tgz` | tool kit（`component.json` + `files/`） | 由 mgu-store 的 `deploy/hu artifact` 打包，非我们自制格式 |
| `hicar7_app@0.1.1.tgz` | OAP **源码包**（`build: "unit"`） | app 目录原样打包：根上有 `mgu-app.json`、`package/`、`src/`、`lib/` |

> ⚠️ **`package/manifest.json` 是硬要求**（2026-12-08 车上实测）：车机 AppManager 装应用时找它，缺了就
> `No manifest.json found. Abort installation; nothing is installed` ✗ —— 我们此前按"链接器 `unknown: null`"判过
> "不需要它" ✗（**离车干跑用的是链接器、车上却是 AppManager**，两者要求不同）。接口集合取本平台上同类 app 的
> 可用基准（`src/idrive-apps` 的 `robertn_waze_cluster`，MIT）：多列的接口在车上不存在时 deploy 会**自动剔除**
> （`deploy/CHANGELOG.md:270`）⇒ **超集是安全方向** ✓。门禁：`tools/app/check-app-manifest.js` 现在要求
> "文件在 + `package.json` 的 `files[]` 列了它 + `someipManifest` 指到它 + **覆盖参照 app 的接口集合**" ✓。

`catalog.json`（schema 2）列出两个组件，带 `requires`（app→`hicar7-recv`、tool→`mgu-deploy`）、`mguHmi: ["ID7"]`、app 的 `mguNeeds: ["renderer"]` 与 `build: "unit"`。

### 6.1 实测证据（可重跑）

```
catalog ok: schema 2, 2 component(s)
  ok hicar7-recv 0.1.1  kind=tool  hmi=["ID7"]  requires={"mgu-deploy":"0.7.0"}  size=233877
  ok hicar7_app  0.1.0  kind=app   hmi=["ID7"]  requires={"hicar7-recv":"0.1.0"}  build=unit  needs=["renderer"]  size=23738
catalog 与产物一致：OK
```

- 校验用的是**上游自己的 `native/mgu-updater/js/catalog.js`**（不是我们另写一套规则）——它拒绝即代表车机会拒绝。
- **可重复性的准确范围（2026-11-26 修正）**：
  - **app 源码包**是逐字节可重复的——tar 用固定 mtime/所有者/排序、gzip `-n`；同样源码连打两次 sha256 完全相同（实测两次）。
  - **tool kit 里嵌的是编译产物**，所以它的 hash 会随二进制重建而变：同源重建实测出现过 **1 字节差异**（构建路径/时间戳一类因素），因此 tool 的 sha256 **每次发布都要重新生成**——这正是 `validate-catalog.js` 会拦住"忘了更新"的原因，**不要**把 catalog 里的值当成长期常量。
  - 结论：catalog 是**每次发布的产物**，不是手写常量；发布流程 = 先 `make-dist`，再按打印出的值更新 `catalog.json`，最后 `validate-catalog` 必须 OK。

### 6.1b 装机干跑：用**上游真正的装机程序**在我们的产物上跑（`tools/build/install-dryrun.js`）

catalog 校验只证明"哈希对得上"，证明不了"它装得上、也卸得干净"。所以再加一道：把上游的
装机程序 `src/mgu-store/deploy/unit/mgu-deploy.js` 放在一个**假根目录**里跑（`MGU_DEPLOY_FAKE_ROOT=1`
时它对着普通目录干活，不挂载、不真调 systemctl）。

```powershell
node tools\build\install-dryrun.js              # 默认用 dist\hicar7-recv@0.1.1.tgz
```

**实测（Linux/WSL）**：`47 of 47 checks ok`。其中 unit 的 enable 目标是 **`oapcontroller.service`**（iDrive 7 的约定：我们的工具服务挂在应用控制器上，见 mgu-deploy 对自己 mgu-renderd.service 的描述——"enabled for oapcontroller.service"）；挂 `multi-user.target` 会让服务与应用控制器的启动次序脱钩，车上表现为"应用在跑、服务还没起来" —— `install` 退出码 0、三个文件按声明落位且**执行位正确**、
**unit 装到 `etc/systemd/system` 并 enable 到 `multi-user.target.wants`**、**recmgr 白名单加入 `hicar7-recv`**、
`status --json` 里该组件的 `units[0].enabled == "enabled"`、`uninstall` 退出码 0 且**文件/unit/recmgr 条目全部清掉**。

**怎么在这里跑起来**（WSL 没有 node，用一个缓存的便携 node，不动系统包）：
```sh
d=$HOME/.cache/hicar7-node        # 一次性：curl node-v22.12.0-linux-x64.tar.xz 解开到这里
"$d/bin/node" /mnt/c/.../hicar-id7/tools/build/install-dryrun.js
```
> 两个**环境**坑（都不是产物问题，脚本已自己处理）：
> ① 从 Windows 检出的上游 `fake_*.sh` 可能是 **CRLF**，shebang 带 `\r` 会让 `spawnSync` 报 `ENOENT` →
> 脚本会把 helper 复制到原生文件系统、去 CR、置 0755 再用；
> ② 在 **Windows** 上跑会在安装器内部的 `fsync` 处 `EPERM`（做不完 install/uninstall），所以这一步请在 Linux/WSL 里跑。

**这一步当场抓出两个真缺陷（已修）**：
1. **安装会失败**：`mgu-deploy` 执行 `check` 的方式是 `spawnSync(sh, [current/<check[0]>, …])`——**用 sh 跑 check[0]**。
   我们原先写 `"check": ["hicar7-recv", "--selftest"]` 指的是 **ELF 二进制**，sh 解析它必报
   `Syntax error: "(" unexpected` → 安装**回滚**。改成随包发一个 `check.sh`（`exec "$(dirname "$0")/hicar7-recv" --selftest`）✓
2. **装上去也不会跑**：组件原先**没有 systemd unit**（`units` 为空）→ 装完只是把文件摆好，服务永远不会启动。
   现在随包发 `systemd/hicar7-recv.service`（`Type=simple`、`RuntimeDirectory=hicar7-recv`、`Restart=always`
   + `StartLimitBurst=5` 兜住"身份文件不合法就无限重启"），并在 `component.json` 里声明 `units`/`enable`/`recmgr` ✓

> 这两个缺陷只有"真装一次"才会暴露——**catalog 校验和 `check` 都发现不了**（`check` 只看产物格式与元数据）。
- **校验器会抓到"忘了更新 catalog"**：本轮给 app 补上 RHMI 文件后重打包，`validate-catalog.js` 立刻报出两个产物的 size/sha256 与 catalog 不一致（旧值 `165931`/`18532`）——这正是它存在的意义。手动更新 `catalog.json` 后重新校验通过；发布自动化（上游 `release/release.js`）仍是 §6.3 的缺口。

#### 6.1b2 应用侧也要"被真消费者过一遍"：`tools/build/app-link-dryrun.js`

`node tools\build\app-link-dryrun.js` 用**上游真正的 OAP 链接器**（`src/mgu-store/tools/oap_link.js` + 合成 donor）构建我们的应用，断言：清单被接受、每个模块通过它的语法检查、链接产物含 `javascript/app.js` 与 `rhmiData/**`、bundle 里确实有我们的代码（`WAITING FOR PHONE`/`showPin`）、产物是合法 JS。实测 **13/13 ok**。

它当场抓出两个"装到车上会直接失败"的问题：`require('../lib/mgu_render_client.js')`（链接器只认 basename 形式的扁平命名空间）与 `files[]` 里并不存在的 `npm-shrinkwrap.json`。**这两类问题离线单元测试永远发现不了**——只有让真正的构建器跑一遍才会现形。

### 6.1c `mgu-repo.json` 的 `service` 块：**人读的元数据**，必须与随包 unit 一致

上游自己的 `mgu-repo.json`（139 字节）只有 `schema` + `components[{id,kind,path,build}]`，**任何 component.json 都没有 `service` 字段**；真正生效的次序/权限来自**随包的 unit 文件**（装机程序读 `component.json` 的 `units`/`enable`）。所以我们的 `service` 块是**给人读的说明**，它的每一条都必须在 `systemd/hicar7-recv.service` 里能找到对应：

| repo 里的字段 | unit 里的对应 |
|---|---|
| `exec` | `ExecStart=…/current/hicar7-recv` |
| `user: root` | `User=root` |
| `runtimeDirectory` | `RuntimeDirectory=hicar7-recv` |
| `after` | `After=winston.service local-fs.target` |
| `wantedBy` | `[Install] WantedBy=oapcontroller.service` |

**这几行曾经互相矛盾**（repo 说 `oapcontroller.service`、unit 写 `multi-user.target`；repo 说 `after: winston`、unit 写 `network.target`；unit 里还有我编出来的 `Before=oap-mainapp.service`）。现在装机干跑会**直接读装上去的 unit 内容**做断言，再出现这种漂移就会红。

## 6.2 车主怎么用这条布局

- **HTTPS**：`Add source` 里填 catalog 的 https 地址（`url` 相对 catalg 解析）。
- **GitHub**：把 `catalog.json` 与两个 `.tgz` 放到一个名为 `catalog` 的 release 里（此时公开仓库的 `url` 应填该资产的 release 下载地址）。
- **U 盘**：把 `catalog.json` 放在 U 盘根、`mgu-repo/` 或 `mgu-repo/<name>/` 下（`docs/PUBLISHING.md:124-130`）。

### 6.3 这条布局还缺什么

| 缺 | 说明 |
|---|---|
| 图标 | catalog 的 `icon`（PNG ≤128 KiB）与 `iconSha256`；Store 列表用 |
| 多语言 | `texts`（`{"zh-CN": {"title","description"}}` 等） |
| 发布自动化 | 上游用 `release/release.js`（stamp/check/publish）；我们目前是手写 catalog + 脚本 |
| app 的 UI 描述 | 仍是 §4 里那条：`rhmiData/uiDescriptions/ID7/*` 是生成物，未产出前 app 装上也不会有 tile |
