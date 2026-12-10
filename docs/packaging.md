# Store 打包骨架与离线验证（M1/M7 交接件）

- 日期：2026-11-26（**2026-12-10 复核更新**：产物/版本/计数与当前代码对齐）
- 对应里程碑：M7 的**离车部分**（打包形态与字段正确性）；**上车安装与验收仍未做**（见 [`on-car-runbook.md`](on-car-runbook.md)）
- 上游依据：mgu-store `docs/PUBLISHING.md`、`deploy/README.md`「Artifacts」、`native/mgu-updater/js/sources.js`（只读引用）

> ⚠️ **服务已经不只是骨架了**（2026-12-10 更正）：正文第 1 节曾写"现在不要把 hicar7-recv 装到车上（服务只是骨架）"✗ ——
> 那是 M2 之前的判断，早已过期：服务现在有真协议栈/硬解/音频/无线与 `--serve` 长驻入口，`--selftest` 只是它的一种模式。
> **当前真正的门槛是"还没在真车上验收"** ✓，不是"没功能"。装机路径、判据与"什么算假通过"见
> [`on-car-runbook.md`](on-car-runbook.md)；`mgu-repo.json` 的 `optional: true` 保留（意味着**不预选、不影响别的组件更新** ✓）。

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
# 身份文件**必须**先在组件目录里（打包器会拒：`hu: hicar7-recv: openhc-identity.json is missing`）——
# 它来自仓库外（`$env:HICAR7_IDENTITY`），打包器把它作为 `files/openhc-identity.json`（0600）打进包，
# 打完由 `make-dist.ps1` 的 finally 立刻删掉 ⇒ 仓库里永远没有它 ✓。
node deploy/hu artifact C:\...\hicar-id7\native\hicar7-recv --out C:\...\hicar-id7\tools\pack\out
```

原始输出（2026-12-10 在 WSL + 便携 node 上实跑原样抄录）：

```
/mnt/c/Users/.../hicar-id7/tools/pack/out/hicar7-recv@0.1.2.tgz
2ef7458e8cbb008d3fb12e2275f1eefc2c26486ef30f03ef70283323b2e74e2e
```

> ⚠️ **两处更正（2026-12-10）**：① 本段以前抄的 `97bfbe69…` 是**仓库里那份 0.1.0 旧包**
> （`tools/pack/out/hicar7-recv@0.1.0.tgz`）的 sha256，不是当前产物 ✗；② 以前的文件清单是旧二进制时代的
> （223,608 B / NOTICE 583 B）✗。**别把这一类数字当常量**：tool 包里嵌的是编译产物，每次重建都会变（见 §6.1 可重复性那条）。

产物内容（`tar -tvzf`，与 `deploy/README.md:367-368` 的约定一致）：

```
-rw-r--r-- 0/0            1689  component.json
-rw-r--r-- 0/0           35149  files/LICENSE
-rw-r--r-- 0/0             616  files/NOTICE
-rwxr-xr-x 0/0            3290  files/check.sh
-rwxr-xr-x 0/0            4369  files/fw.sh
-rwxr-xr-x 0/0         2116496  files/hicar7-recv     ← 车机目标 ELF，MAX_GLIBC=GLIBC_2.25，解释器 /lib/ld-linux-x86-64.so.2
-rw-r--r-- 0/0            4702  files/hicar7-recv.default.example
-rw------- 0/0             420  files/openhc-identity.json
-rw-r--r-- 0/0            1003  units/hicar7-recv-fw.service
-rw-r--r-- 0/0            5627  units/hicar7-recv.service
```

服务二进制自身的证据（`native/hicar7-recv/build-service-zig.sh` 实跑打印）：

```
hicar7-recv 0.1.2
selftest: ok (0.1.2)
size_bytes: 2116496
size_human: 2.1M（`file` 报 **stripped** —— `-Wl,-s` 生效；包内就是这一份，与上面 tar 列表的 2116496 一致 ✓）
Requesting program interpreter: /lib/ld-linux-x86-64.so.2
MAX_GLIBC=GLIBC_2.25
VERDICT(interp): OK（车机实测存在的加载器路径）
VERDICT: OK（<= GLIBC_2.27）
```

> 这两段是**原文抄录**（2026-12-10 在 WSL 上实跑 `build-service-zig.sh` 与 `tools/target-build/verify-elf.sh` 得到）。
> 数值会随代码变化——**别把这里的字节数当成长期常量**：`validate-catalog.js` 与 `check-doc-consistency.js` 的 R4c 会用
> 磁盘上的真实产物核对文档里写的尺寸 ✓。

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

> ⚠️ **本节是 2026-11-26 的历史缺口表**。其中**已补齐**的四项在 2026-12-10 复核时逐条实测确认存在（见每行状态列）；
> 只剩"实机确认 `insertionStateId`"一条真正还开着（要上车才能定）✓。

| 缺口 | 影响 | 状态（2026-12-10 复核） |
|---|---|---|
| `package/rhmiData/uiDescriptions/ID7/{application.xml,uiDescription.json}` | 没有它们 app manager 不会注册入口点，**tile 不出现** | ✅ **已产出**（`apps/hicar7_app/tools/gen_rhmi.js` 生成；`test_rhmi.js` 断言与参照 app 的字段形状一致） |
| `variantGroups/Common/texts`（`SID_HICAR7_TITLE` 等字符串） | 入口点没有标题 | ✅ **已产出**（**37 个 locale**，由 `tools/locales.js` 生成） |
| `insertionStateId` 等菜单插入参数 | 现在是上游示例值 20974，**可能在菜单里插错位置或不可见** | ⏳ **仍开着**：值取自参照 app（`gen_rhmi.js` 的 `STATE_ID=20974` 且与 `application.json` 交叉断言 ✓），**是否在本车菜单里插对位置只能上车看** ✓ |
| 发布通道的 `units[]` | 走 releases/catalog 时单元要写进 tool kit（`deploy/README.md:368`） | ✅ **已满足**：`dist/hicar7-recv@0.1.2.tgz` 里就有 `units/hicar7-recv.service` 与 `units/hicar7-recv-fw.service`（见 §2 的 tar 列表） |
| `catalog.json`（schema 2） | 给"不想加源"的车主 | ✅ **已有**（仓根 + `dist/catalog.json` 逐字节一致，由 `tools/pack/check-repo-layout.js` 守） |
| `npm-shrinkwrap.json` | 缺失时 deploy 会补空的（`deploy/README.md:479-486`） | ✅ **已有**（`apps/hicar7_app/package/npm-shrinkwrap.json`；`check-app-manifest.js` 断言它的 version 与 `mgu-app.json` 一致） |
| 服务真功能 | 现在只有 `--version`/`--selftest`/空转 | ✅ **早已不是**：有 `--serve` 长驻入口（协议/媒体/输入/音频/无线）与 `--wireless`/`--check-radio`/`--selfcheck` 等模式；**没在真车上验收 ≠ 没功能** ✓ |
| **服务必须以 root 运行** | `DynamicUser` 的 uid 既不是应用 uid、也不是 root/`nobody`，**渲染器会拒绝它的视频帧文件**（`mgu-render/PROTOCOL.md:157-163`） | 已改：`mgu-repo.json` 的 `service.user` = `root`，单元里也是 `User=root`（见 [`media-input-path.md`](media-input-path.md) §4.3） |
| **渲染器 ≥0.6.26** | 装机是 0.6.12：缺 NV12(≥0.6.24)、整屏触摸区(≥0.6.25)、多指(≥0.6.21)、控制器分部件(≥0.6.22)、`alive()`(0.6.26) | ✅ **车机已是 0.6.26**（m0 实测 `/var/opt/mgu-render/current -> versions/0.6.26`），**满足功能门槛、不必升级**；⚠️ 旧说法"≥0.6.29 才加 `mguProvides: renderer`"**是错的**（见 [`handoff.md`](handoff.md) §11.4） |

## 5. 实机验收路径

> 本节是**简版**；正式操作单是 [`on-car-runbook.md`](on-car-runbook.md)（逐条判据 + "什么算假通过" ✓）。
> ⚠️ **源别选分支** ✗（2026-12-10 更正）：本仓库的 tool 二进制在 `native/hicar7-recv/build/` 且 `build/` 不入库 ⇒
> 分支通道必然报 `is missing`；请走 **Releases** 通道（Store → Add source 填 `1031527554/id7HC` → 选 `Releases`）。

1. `Add source` → 选 **`Releases`** → 组件应列出 `hicar7-recv`（tool）与 `hicar7_app`（app），
   且标注 `ID7`；不是 iDrive 8 的机器上应**列出但不安装**并说明原因。
2. 先只装 `hicar7-recv`，**重启一次车机**后确认：`systemctl status` 里两个单元存在、进程在跑；
   再确认**车机没有重启循环**（safe mode 名单、crash 名单）。⚠️ "装完那一刻是 `inactive`"**属预期** ✓
   （新工具的单元要等 `recmgr` 在开机时读到条目，见 [`handoff.md`](handoff.md) §11.3）。
   要跑一次自检就用**包内**的 `check.sh`（它按 `current/` 找二进制 ✓）：`/var/opt/hicar7-recv/current/check.sh`。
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
| `hicar7-recv@0.1.2.tgz` | tool kit（`component.json` + `files/`） | 由 mgu-store 的 `deploy/hu artifact` 打包，非我们自制格式 |
| `hicar7_app@0.1.2.tgz` | OAP **源码包**（`build: "unit"`） | app 目录原样打包：根上有 `mgu-app.json`、`package/`、`src/`、`lib/` |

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
  ok hicar7-recv 0.1.2  kind=tool  hmi=["ID7"]  requires={"mgu-deploy":"0.7.0"}  size=940775
  ok hicar7_app  0.1.2  kind=app   hmi=["ID7"]  requires={"hicar7-recv":"0.1.2"}  build=unit  needs=["renderer"]  size=127718
catalog 与产物一致：OK
```

> ⚠️ **更正（2026-12-10）**：本段以前写 `hicar7-recv 0.1.1 / size=233877` 与 `hicar7_app 0.1.0 / size=23738` ✗ ——
> 那是旧一轮的产物尺寸。现在的实测值就是上面这两行（`node tools/pack/validate-catalog.js` 实跑原样抄录），
> **文档里的尺寸由 R4c 门禁对着磁盘产物核对**，再写错会红 ✓。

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
node tools\build\install-dryrun.js              # 默认用 dist\hicar7-recv@0.1.2.tgz
```

**实测（Linux/WSL）**：`52 of 52 checks ok`。其中 unit 的 enable 目标是 **`oapcontroller.service`**（iDrive 7 的约定：我们的工具服务挂在应用控制器上，见 mgu-deploy 对自己 mgu-renderd.service 的描述——"enabled for oapcontroller.service"）；挂 `multi-user.target` 会让服务与应用控制器的启动次序脱钩，车上表现为"应用在跑、服务还没起来" —— `install` 退出码 0、`component.json` 的 **7 个文件全部按声明落位且执行位正确**、
**两个 unit 都装到 `etc/systemd/system` 并 enable 到 `oapcontroller.service.wants/`**、**recmgr 白名单加入 `hicar7-recv`（含 `hicar7-recv-fw`）**、
`status --json` 里该组件的 `units[0].enabled == "enabled"`、`uninstall` 退出码 0 且**文件/unit/recmgr 条目全部清掉**。

> ⚠️ **一处更正（2026-12-10）**：本段以前写"enable 到 `multi-user.target.wants`"✗ —— 那是**早期**的写法。
> 现在两个 unit 都 enable 到 **`oapcontroller.service.wants/`**（假根实测：该目录下两个软链都在 ✓），
> 而且**只**在那个目录下；`multi-user.target.wants` 里只有 `mgu-deploy-safe-mode.service`（上游自己的 ✓）。
>
> 2026-12-10 还新增了 **5 条断言**（52 = 47 + 5）：从**装上去的 unit 文件**里抠出每条 `/var/opt/hicar7-recv/…` 路径，
> 逐条对照落位树 —— `current/…` 必须真的存在；**根目录下的随包文件 = 直接 FAIL**（这正是"`--identity` 指错目录"那个坑的形态）；
> 根目录下的其它路径只允许白名单（`trust.bin` / `pin`，都是运行期自己创建的可写状态 ✓）。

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

> **2026-12-10 起还多了一道专门门禁**：`tools/pack/check-repo-manifest.js`（已挂进总闸，`6 checks`）。
> 它把这份 `service` 块与**随包 unit**做**两向**比对 —— 不只查"repo 里的每条在 unit 里找得到"，也查"unit 里的
> `After=` 没有多余项"（单向比较曾被我的反向验证抓出过一次假绿 ✗）。同一支还核对
> `mgu-repo.json` 每条的 `id`/`version` ↔ 它自己那份清单，以及 app 的 `requires` ↔ 我们的 tool 版本。

## 6.2 车主怎么用这条布局

- **HTTPS**：`Add source` 里填 catalog 的 https 地址（`url` 相对 catalg 解析）。
- **GitHub**：把 `catalog.json` 与两个 `.tgz` 放到一个名为 `catalog` 的 release 里（此时公开仓库的 `url` 应填该资产的 release 下载地址）。
- **U 盘**：把 `catalog.json` 放在 U 盘根、`mgu-repo/` 或 `mgu-repo/<name>/` 下（`docs/PUBLISHING.md:124-130`）。

### 6.3 这条布局还缺什么

| 缺 | 说明 |
|---|---|
| 图标 | catalog 的 `icon`（PNG ≤128 KiB）与 `iconSha256`；Store 列表用（**应用包内的 140×140 图标已有** ✓，缺的是 catalog 层那张） |
| 多语言 | catalog 的 `texts`（`{"zh-CN": {"title","description"}}` 等）；**界面/入口点文案的 37 个 locale 已有** ✓ |
| 发布自动化 | 上游用 `release/release.js`（stamp/check/publish）；我们目前是手写 catalog + 脚本（`make-dist` + `sync-catalog` + `validate-catalog` ✓） |
| ~~app 的 UI 描述~~ | ✅ **已产出**：`rhmiData/uiDescriptions/ID7/*` 由 `apps/hicar7_app/tools/gen_rhmi.js` 生成、`test_rhmi.js` 断言（本节此前照抄 §4 的旧缺口 ✗） |
