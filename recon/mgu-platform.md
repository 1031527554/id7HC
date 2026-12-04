# MGU (BMW iDrive 7) 平台能力分析

**来源（唯一证据库）**：`hicar-id7/src/mgu-store`（只读）。
**方法**：通读 README/component.json/systemd 单元/源码；所有结论标注 `文件:行`。
**未证实项一律写 `unknown`**，并给车端只读探测命令建议。

> 重要前提：`mgu-store` 是一个**已经在一台真车 MGU 上以 root 长期运行**的工具链（deploy 工具 + updater +
> renderer + uplink + Python + app-privacy + Store，`README.md:7-15`）。因此本仓库里"能跑通"的东西，就是
> 第三方 root 常驻服务在 MGU 上能做的事的**实证边界**；仓库里**没有**出现的能力（音频、蓝牙、硬解、
> 方向盘按键）只能标 `unknown`，不能推断为"不存在"。

---

## 0. 术语与落点速查

| 概念 | 车端落点 | 证据 |
|---|---|---|
| root 工具组件 | `/var/opt/<id>/versions/<version>/`，`current` 指向在用版本 | `deploy/README.md:391` |
| 工具 SYSTEMD 单元 | `/etc/systemd/system/<name>`（从 artifact 的 `units/<name>`） | `deploy/README.md:392` |
| 单元启用 | `<target>.wants` 链接 | `deploy/README.md:393` |
| 第三方预加载库 | `LD_PRELOAD` 注入 stock 进程（如 `hmi.service`/`HmiMain3D`） | `docs/PUBLISHING.md:317-322` |
| App（OAP）家目录 | `/var/opt/public/oap/oap_<uid>/` | `native/app-privacy/patch_mainapp.js:60` |
| App 管理器注册表 | `/var/opt/public/oap/oap_12201/data/apps/<id>.json` | `native/app-privacy/README.md:21` |
| App 管理器 uid | `12201` | `deploy/CHANGELOG.md:120` |
| App 的预装包 | `/usr/lib/oap-mainapp/preinstalled_apps/<id>@<ver>.tgz`（ID8 为 `oap-mainapp21`） | `native/app-privacy/README.md:24-26` |
| 渲染器 socket | `/run/mgu-render/render.sock`（0660 root:`tm_oap_app`） | `native/mgu-render/systemd/mgu-render.socket:7-11` |
| Wayland 运行时目录 | `/run/wayland`（Winston 的 socket 目录，root:`mgu_wayland` 0770） | `native/mgu-render/systemd/mgu-render.service:7-8` |
| 触摸 PDU | 显示屏 → HMI UDP **30567**（display `<车机显示屏地址>` on `vlan73`） | `native/mgu-render/src/touch.c:6-7`, `mgu-render.conf:73-74` |

---

## 1. 运行环境

### 1.1 Node 8.16.2 —— 车机上唯一的通用脚本运行时

- deploy 工具在车机上以 **root + Node 8** 跑：`deploy/README.md:14`
  （"`deploy/unit/mgu-deploy.sh` → `mgu-deploy.js` | the unit, as root, under its Node 8 | the installer itself"）。
- 版本钉死 **8.16.2**：`deploy/README.md:644-646`（"`sh deploy/test/run.sh` # in Docker: the unit's code on Node 8.16.2"）；
  `native/mgu-updater/README.md:510`；`native/mgu-updater/test/test_updater.js:3`
  （"Offline tests of mgu-updater on the head unit's Node 8.16.2, as root"）；`deploy/test/run.sh:4`
  （"Node 8.16.2 (MGU_TEST_NODE_VERSION=8.9.4: the 2019 MGU's)"）。
- 应用侧 `engines.node: ">=8.7.0"`：`apps/robertn_store/package/package.json:34-36`。
- **能力/限制（实证）**：
  - 仓库给 app 用的渲染客户端只依赖 `net/fs/events`，并明确标注为 Node 8：
    `native/mgu-render/README.md:224`（"`js/mgu_render_client.js` (Node 8, net/fs/events only)"）。
  - 无 Node 12.19+ 的 `maxOutputLength`，PNG 解码只能自己流式限流：
    `apps/robertn_store/src/kit_png.js:9`（"bounded the same way where node has maxOutputLength (node 12.19+, the PC)"）。
    → 结论：**Node 8.16.2，无现代语法/无现代 API 保证**；所有工具与服务（含第三方）按此写。
- Windows/PC 侧的 installer 才是 Node 18+（`README.md:86-91`），不要与车端混淆。

### 1.2 Python 3.12 —— 由 `mgu-python` 工具提供（非车机自带）

- `native/mgu-python/README.md:1-27`：Python 3.12，装到 `/var/opt/mgu-python/current/bin/python3`，
  stdlib 打包成 `lib/python312.zip`，`lib-dynload` 为空（扩展模块全内建），自带 `ssl/cacert.pem`；
  约 32 MB；来源 `python-build-standalone` 的 `cpython-3.12.15+20261003-x86_64-unknown-linux-gnu`
  （`native/mgu-python/README.md:20-27`）。
- **车机自带没有 Python**（iDrive 7）：`native/app-privacy/README.md:107`
  （"`patch_mainapp.js` runs on the unit's Node 8 as root; the unit has no Python."）。
- Python 只用于**在车机上构建**其他源的 app：`docs/PUBLISHING.md:242-246`
  （"Node **8.16.2** (`node`), or Python **3.12** (`python`: the `mgu-python` tool, installed with the updater)"）。
- 不可卸载：`native/mgu-updater/README.md:85-87`。

### 1.3 oap-sdk 的 API 面（app 能做的一切都在这里）

- 生成方式与**完整 API 清单**：`docs/PUBLISHING.md:94-99`
  > "the head unit generates it from its donor: the oap-sdk's public API (`OnlineApp`, `NsmProxy`, `config`,
  > `logging`, `loggingLevel`, `SDKError`, `someipBuilders`, `RhmiApplication`, `RhmiResourcesLocator`,
  > `telephony`, `getVin`, `runtimeVariant`, `appstart`, `guidance`, `map`,
  > `MapKmlContentTypeConverters`, `poi`), each name loading its module on first use"
- 版本锚点：`apps/robertn_store/package/package.json:31-33`（`"oap-sdk": "24.10.2"`）。
- SDK 由**车上的 stock BMW app（donor）**抽取，仓库不含任何 SDK 文件：`AGENTS.md:7-9`，
  `docs/PUBLISHING.md:23-27`。
- App 除 SDK 外可拿到的 SOME/IP 接口（以 Store 自己的 SOME/IP manifest 为例）：
  `apps/robertn_store/package/manifest.json:1-118` ——
  `RemoteHmi` / `RemoteHmiApplication` / `EntryPoint(Manager)` / `ResourceManager|Bundle|StringBundle`
  / `Provisioning` / `Vehicle` / `Certification` / `UseCase*` / **`FrontCCU`**（方向盘/旋钮）
  / **`KombiIF`**（`statusShowTimeDate`，仪表时间）/ `HMIContext(2)` / `PrivateEntryPoint` / `AppStatus`。
  权限（joynr DAC）：`apps/robertn_store/package/permissions.json:1-71`。
- 应用资源上限：`package.json:7-18`（`maxDiskUsage` 25 MB、`cpuLimit` 30、`memoryThresholdKB` 128 MB、
  `priority: PRIO_MEDIUM`）—— 即 OAP app 是**受管容器**，不是随便跑。

### 1.4 systemd：**237**

- `deploy/unit/mgu-deploy.js:7641-7644`：`check` 会读 `systemctl --version`，并断言 `/237/`
  （`line(/237/.test(svLine), 'systemd 237 (found: ' + svLine + ')', false)`）。
- `deploy/unit/mgu-deploy.js:3177`（"systemd 237 keeps the first failure's Result…"）；
  `deploy/test/fake_systemctl.sh:33`（`--version) echo "systemd 237"`）。
- 单元写法约束（237 时代语法，无 `RestartMode=` 等新键）：
  - 服务单元只用 `RequiresMountsFor=` / `After=` / `Environment=` / `User=` / `Group=` /
    `SupplementaryGroups=` / `DynamicUser=` / `RuntimeDirectory(Mode)=` / `Restart=always` /
    `RestartSec=` / `Slice=` / `Type=oneshot` / `RemainAfterExit=` / `StartLimit*` / `ConditionPathExists=|`：
    见 `native/mgu-uplink/mgu-uplink.service:1-19`、`native/mgu-render/systemd/mgu-render.service:1-21`。
  - **deploy 工具会往它装的每个 `.service` 塞 drop-in**
    `/etc/systemd/system/<unit>.d/zz-mgu-deploy-limits.conf`：`StartLimitIntervalSec=600`、
    `StartLimitBurst=20`、`LimitCORE=1`（`deploy/unit/mgu-deploy.js:1234-1253`）。
  - socket 单元可被 deploy 工具覆盖（社区渲染器 socket）：
    `deploy/unit/mgu-deploy.js:2737-2747`。

### 1.5 JVM：`unknown`（仓库内零证据）

对 `jvm|java|openjdk|dalvik|jre` 的全仓库检索**没有任何真实命中**（唯一命中是字体 base64 噪声）。
车机的 App 层是 Node + SOME/IP（joynr），不是 Android/Java。
**车端只读探测**：
```sh
which java javac jre 2>/dev/null; ls -d /usr/lib/jvm /opt/java* 2>/dev/null; \
ls /usr/bin /usr/sbin 2>/dev/null | grep -iE '^(java|javac|dalvik|app_process)' ; echo "(empty = no JVM)"
```

---

## 2. 原生工具的权限与约束

### 2.1 `component.json` 字段语义（权威表）

`deploy/README.md:385-406`：

| 字段 | 语义 | 证据 |
|---|---|---|
| `id`,`kind:"tool"`,`version`(x.y.z),`title`,`description` | 工具身份 | `deploy/README.md:389` |
| `build` | 打包前在该目录执行的命令 | `deploy/README.md:390` |
| `files[{path,from,mode}]` | 装到 `/var/opt/<id>/versions/<version>/`，`current` 指向在用版本 | `deploy/README.md:391` |
| `units[{name,from,runsInSafeMode}]` | systemd 单元装到 `/etc/systemd/system`；`runsInSafeMode` 见安全模式 | `deploy/README.md:392` |
| `enable` | 要 enable 的单元，写成 `<target>.wants` 链接 | `deploy/README.md:393` |
| `restart` | 装完要启动/重启的单元；`[]` 不启动任何东西 | `deploy/README.md:394` |
| `recmgr` | recmgr 重启白名单的额外名字（每个 service/socket 单元已在其中） | `deploy/README.md:395` |
| `dropins[{unit,name,from}]` | 给**不属于自己**的单元（如 `hmi.service`）加 drop-in，下次该单元启动生效 | `deploy/README.md:396` |
| `keepRunning` | `true`：更新/回滚不重启正在跑的服务（渲染器） | `deploy/README.md:397` |
| `crashNames` | 崩溃处理名单附加程序名 | `deploy/README.md:398`、`:534-548` |
| `postInstall` | 装完以 `sh` 在 `current/` 跑，≤5 min，失败只是警告 | `deploy/README.md:399` |
| `check` | 新版本首次运行后跑一次，≤5 min，非零退出→回滚 | `deploy/README.md:400` |
| `activate` / `deactivate` | 安装/移除钩子 | `deploy/README.md:401`、`:414-438` |
| `internet`,`uids` | 通过 mgu-uplink 授权上网的 uid | `deploy/README.md:402`、`:526-532` |
| `mguHmi` | `["ID7"]`/`["ID8"]` | `deploy/README.md:403` |
| `mguProvides` | 声明的 capability（如 `renderer`） | `deploy/README.md:404`、`:513-519` |
| `versionFiles` | 携带 `VERSION='x.y.z'` 的源文件 | `deploy/README.md:405` |

真实样例：`native/mgu-render/component.json:1-42`（含 `units`/`enable`/`dropins`/`recmgr`/`restart`/
`keepRunning`/`postInstall`/`check`/`keepRunning`）与 `native/mgu-uplink/component.json:1-21`。

### 2.2 `service` / `preload`（仓库树工具的字段，**不在 component.json 里**）

它们写在**源仓库的 `mgu-repo.json` `tools[]` 条目**里，由**车上的 updater 合成一份 tool kit + systemd 单元**：

- service（`docs/PUBLISHING.md:294-308`）：
  ```json
  { "id": "acme-renderd", "path": "native/renderd/prebuilt", "version": "1.0.0",
    "provides": "renderer",
    "service": { "exec": "acme-renderd", "args": ["--group", "{app_gid}"], "user": "dynamic",
      "groups": ["video", "tm_oap_app"], "environment": { "XDG_RUNTIME_DIR": "/run/wayland" },
      "runtimeDirectory": "acme-renderd", "after": ["winston.service"], "wantedBy": "oapcontroller.service" } }
  ```
  生成逻辑：`native/mgu-updater/js/sources.js:336-373`（校验）与 `:705-719`（写单元）。
  其中：
  - `user: "dynamic"` → `DynamicUser=yes`（`sources.js:712`）；
  - `groups: [...]` → `SupplementaryGroups=`（`sources.js:713`）—— 官方示例给 **`video` + `tm_oap_app`**
    （`docs/PUBLISHING.md:297`），即**视频设备组是存在的、可加入的**；
  - `environment.XDG_RUNTIME_DIR=/run/wayland` → 让它能连 Winston 的 Wayland compositor（`sources.js:714`）；
  - `{app_gid}` 展开为 **12202**（apps 组，`tm_oap_app`）：`sources.js:342`、`:359`；
  - `exec` 从 `/var/opt/<id>/current/<exec>` 启动，`Restart=always, RestartSec=3`（`sources.js:716-717`）；
  - 每个值只能是**一个单词**（字符集 `[A-Za-z0-9_.@:/=,+%-]`，`sources.js:350`）——不能带空格/引号。
- preload（LD_PRELOAD 注入 stock 进程，带 boot guard）：`docs/PUBLISHING.md:310-322`
  ```json
  { "id": "acme-gate", "path": "native/gate/prebuilt", "version": "1.0.0",
    "needs": ["renderer"], "optional": true,
    "preload": { "library": "acme-gate.so", "unit": "hmi.service", "process": "HmiMain3D",
      "strikes": 2, "checkAfterSeconds": 120, "healthySeconds": 60 } }
  ```
  实现：`native/mgu-updater/js/sources.js:375-395`（校验，`healthySeconds < checkAfterSeconds`）、
  `:752-806`（生成 `<id>-guard.service`（在目标单元之前，写 `/run/<id>.env` 的 `LD_PRELOAD`）+
  `<id>-check.service`（启动后 `checkAfterSeconds` 检查进程存活 `healthySeconds`，健康则清零计数）+
  目标单元 drop-in）。**连续 `strikes` 次起不来就自动放弃注入**（`sources.js:773-806`）。

### 2.3 用户 / 组 / 环境

- 存在的组：`mgu_wayland`、`tm_oap_app`（`deploy/unit/mgu-deploy.js:7656-7658` 里 `check` 断言两者存在）。
- 每个 OAP app 进程都有 `tm_oap_app` 作为附加组：`native/mgu-render/systemd/mgu-render.socket:10-11`。
- `XDG_RUNTIME_DIR=/run/wayland`：`native/mgu-render/systemd/mgu-render.service:8`；
  mgu-render 进程内也会兜底 `setenv("XDG_RUNTIME_DIR", "/run/wayland")`（`src/main.c:1733`）。
- `winston.service`（Wayland/ivi-shell compositor）是渲染的前提：`mgu-render.service:4-5,11`
  （`After=winston.service` + 等 `/run/wayland/wayland-0` socket 最多 120 s）。
- 服务跑在车机标准 slice：`Slice=standard.slice`（`native/mgu-uplink/mgu-uplink.service:9-10`）。

### 2.4 安全模式（safe mode）

- 触发：三次车机启动在 5 分钟内结束（崩溃/恢复重启/无有序关机），且中间没有一次撑过 5 分钟 →
  **我们的工具单元从下一次启动起全部不启动**（`deploy/README.md:592-616`）。
- 实现：`safe_mode.sh` 计数 + `/var/opt/mgu-deploy/safe-mode` 标志；由 `mgu-deploy-safe-mode.service`
  在每次启动**先跑**（`deploy/unit/mgu-deploy.js:1294-1338`）。
- 单元被"关掉"的方式是 drop-in 条件：
  `ConditionPathExists=|!/var/opt/mgu-deploy/safe-mode` +
  `After=mgu-deploy-safe-mode.service`（`mgu-deploy.js:1313-1317`）。
- 例外：`"runsInSafeMode": true` 的单元照常启动（`deploy/README.md:601-607`）。
- 退出安全模式：任何一次完整安装，或 `safe-mode off --yes`（`deploy/README.md:609-611`）。
- **BMW 自己的单元永不被触碰**（`deploy/README.md:601-602`）。

### 2.5 activate / deactivate 钩子

`deploy/README.md:414-438`：

- 形式 `["node", <arg>...]` 或 `[<tool 自己的可执行文件>, <arg>...]`，**非空字符串、无 `..`、不经 shell**。
- 以 root 在版本目录跑，**≤120 s**，输出前缀 `<id> activate:`。
- 最后一行 stdout 为 JSON 时可返回 `{"reboot": <原因>}` / `{"status": ...}` / `{"removeWhenUnused": [...]}`。
- `activate` 每次安装都跑（同版本也跑），**必须幂等**；非零退出/超时 → 安装失败并回滚。
- `deactivate` 在移除/回滚前跑，必须能在"已经是 stock"时成功。
- 写 `/` 的命令自己 remount rw；deploy 工具会把被钩子改坏权限的 stock 文件（`/usr/bin/carplay`、
  `/usr/bin/aapd`、`/etc/aapd.conf`）恢复成该服务用户可读可执行（`deploy/README.md:436-438`，
  测试见 `deploy/test/run.js:1322-1330`）。→ **车机上有 `carplay`、`aapd` 两个 stock 服务，
  各自以专属用户运行**（`native/mgu-uplink/projection.go:8-11`：carplay=uid 13002、aapd=uid 13006）。

### 2.6 boot guard / 崩溃处理名单 / recmgr

- **崩溃处理（crash handler）**：进程崩溃且其可执行文件名不在"崩溃处理名单"里 → **整台车机重启**。
  工具 ship 的每个可执行 ELF 按文件名自动进名单；`crashNames` 追加（`deploy/README.md:534-548`）。
  名单下次启动生效，且每个名字再进一条 `<name> (deleted)`。
- 但每个工具装的服务都有 `LimitCORE=1`（`mgu-deploy.js:1236-1239`，`deploy/README.md:550-553`）+
  启动限速（20 次 / 10 分钟 → failed 直到下次启动或重装），**所以服务自身崩溃不会拖垮车机**。
- **recmgr** 是车机的重启管理器：单元要启动/重启必须先在 `recmgr` 的名单里（`deploy/README.md:407-412`；
  `/etc/recmgr-restartlist.conf` 的例子见 `native/mgu-uplink/README.md:300`）。
  **`oapcontroller` 永不停止/重启，artifact 里点名它会被拒绝**（`deploy/README.md:411-412`，
  `deploy/unit/mgu-deploy.js:2330`）。

### 2.7 「第三方 root 常驻服务能做什么 / 不能做什么」

**能做（均为仓库实证）**
1. 以 root 常驻：`Restart=always` 服务 + 任意 x86-64 静态/glibc 2.27 二进制（`native/mgu-uplink/README.md:273`、
   `deploy/README.md:502-511` 只对 service package 限 x86-64 ≤16 MiB）。
2. 读写 `/var/opt`，按需 remount `/` 读写（`deploy/README.md:436`）。
3. 给**任意非自己拥有的单元**加 drop-in（含 `hmi.service`）（`deploy/README.md:396`）。
4. 用 `LD_PRELOAD` 注入 stock 进程（带 boot guard）（`docs/PUBLISHING.md:310-322`）。
5. 打开 Wayland/ivi compositor 自建图层（渲染器就是这么干的，见 §3）。
6. 直接操作 USB（usbfs）、网络（netlink/nft/D-Bus wpa_supplicant）、DHCP、路由策略：
   `native/mgu-uplink/usbfs.go:1-26`、`native/mgu-uplink/README.md:10-21`。
7. 装自己的 systemd 单元并 enable 到任意 target（`multi-user.target`、`sockets.target`、
   `oapcontroller.service`、`hmi.service`…）（`deploy/README.md:393`，`native/mgu-render/component.json:27-30`）。
8. 改 stock 文件（激活/反激活钩子）—— 但 deploy 工具会纠正 `carplay`/`aapd` 的权限。
9. 让 app 获得上网能力（写 `uids`/`apps` drop-in，`deploy/README.md:526-532`）。

**不能做 / 高危（仓库实证）**
1. **不能重启/停止 `oapcontroller`**（`deploy/README.md:411-412`；`native/app-privacy/README.md:165-166`：
   "stopping it reboots the unit"）。
2. **不能被安全模式豁免**，除非显式声明 `runsInSafeMode`（`deploy/README.md:601-607`）。
3. **单元要启动必须先进 recmgr 名单**；新工具的单元"下次启动"才起（`deploy/README.md:407-410`）。
4. **崩溃就整车重启**，除非名字在崩溃名单里或进程有 `LimitCORE=1`（deploy 自动给服务加）。
5. 不能带一个会在安装时"起不来"的单元：10 s 不 up 或 `check` 失败 → 回滚（`deploy/README.md:407-408`）。
6. iDrive 7 上装 App 会**重启 app manager**；app manager 连续第三次崩溃会被 supervisor **清空所有 app 及其数据**
   （`deploy/README.md:630-638`）。
7. 固件升级只保留 `/var/opt`；`/etc` 与单元全部丢失，需要重装/重新 setup（`deploy/README.md:618-628`）。

---

## 3. 显示与视频

### 3.1 mgu-render 如何绘制：**是 Wayland client（ivi-shell 客户端）**

- 两种放置（`native/mgu-render/src/main.c:5-9`）：
  - `layer`：在 **Winston（`wayland-0`）** 上自建 ivi layer，覆盖在 HMI 之上；
  - `embed`：画进 **HMI 自己的 compositor（`wayland-1`）**，即 app 自己的 HMI 页面里。
- 连接与绑定：`wl_compositor` + `ivi_application` + `ivi_controller`（`src/main.c:282-286`）；
  缺任一即失败退出（`src/main.c:1739`）。
- ivi id 规划：自己的 layer `0x4d520000+slot` / surface `0x4d520100+slot`（"MR"），
  社区渲染器 `0x4d470000`/`0x4d470100`（"MG"）；embed surface `0x500`（`README.md:171-175`）。
- 屏幕/区域（iDrive 7，1920×720）：app 区域 `108,82,1790,638`；embed 盒 `104,88,1796,632`
  （`mgu-render.conf:27-29,39`）。iDrive 8：2880×960，区域 `0,76,2880,764`（`README.md:207-213`）。
- 输出取自 Winston 的输出（第一条 output 是中央屏，`src/main.c:272`）。

**⇒ 别的原生程序完全可以自己开 Wayland surface / 全屏视频**：`layer` 模式本身就是"第三方原生进程
在 wayland-0 上建 ivi layer"的范例，而 layer 的目标矩形由自己设（`src/main.c:578-603`，
`ivi_controller_layer_set_destination_rectangle`），把 `w,h` 设成整屏就是全屏。
触摸可声明区域默认是整屏 `0,0,1920,720`（`mgu-render.conf:75-77`）。

**被抢占/被顶掉的规则（做全屏视频要注意）**：
- `yield_surfaces = 0x197, 0x198, 0x19d, 0x19f`（倒车影像/视频面，SID_VIDEO_ANALOG/DIGITAL_HU、
  SID_VIDEOAR_*）可见时，**layer app 自动隐藏**（`mgu-render.conf:30-32`，`mgu-render/CHANGELOG.md:89`）。
- HMI 弹窗/菜单/语音助手抢焦点时，app 的 touch 与 controller 会被收走（`README.md:34-39`）。
- **绝不要在 app 画面在场时 stop/restart 渲染器 —— 可能直接重启车机**
  （`native/mgu-render/tools/car-test/CAR-TEST.md:231-233`）。

### 3.2 embed 的两条 buffer 通路（GPU 能力证据）

- **zero-copy**：GBM 分配线性 XRGB8888 dmabuf，经 `wl_drm` v2 的 `create_prime_buffer` 给 compositor
  （`src/embed_gl.c:1-5,115-134`、`src/embed.c:185-199`）；
- **readback**：离屏 FBO → `wl_shm`（`README.md:100-111`）。
- 需要的 compositor 能力：`wl_drm` v2 + PRIME + XRGB8888（`src/embed.c:186-188`）。
- 说明车机 GPU 侧是 **GLES2/EGL + GBM + dmabuf**，且 HMI compositor 支持零拷贝导入。

### 3.3 车机自带视频解码通路：`unknown`（本仓库不含解码器）

- 仓库内**零** GStreamer / ffmpeg / libav / v4l2 / `/dev/video` / OpenMAX / VAAPI 引用。
- 渲染器对视频的定义是**"别人解好、写文件、我来画"**：
  `native/mgu-render/README.md:257-267`
  > "Video (`info.video`): a player process writes decoded frames (I420, or NV12 …) to
  > `/dev/shm/mgu-video-<name>` … the app names the file with `gpu.video(1, '/dev/shm/mgu-video-<name>')`"
- NV12 是**硬件解码器的原生布局**：`native/mgu-render/CHANGELOG.md:16-17`
  （"Video frame files can be NV12, the layout hardware decoders write"）；
  `PROTOCOL.md:168`（"as hardware decoders write it"）。
- 已知写这个文件的播放器是第三方 `mgu-ytplay`（`README.md:265-267`、`CHANGELOG.md:137`），
  属 `IterioDev/car-apps`，**不在本仓库**。
- 文件属主限制：只接受 app 自己 uid、root 或 `nobody` 的 `/dev/shm/mgu-video-*` 普通文件
  （`CHANGELOG.md:137`）→ 播放器要么是 app 自己的进程，要么是 root/`nobody` 的系统播放器。
- 画面尺寸上限：单 app 12 MiB、全部 32 MiB（`CHANGELOG.md:137`）。

**⇒ 结论**：H.264 硬解"有路可走"（系统里必然有解码器，因为 NV12 布局被明确定义），
但**解码器二进制、v4l2/OMX 设备节点、以及可用性都没有本仓库证据** → `unknown`。
**车端只读探测**：
```sh
ls -l /dev/video* /dev/vchiq /dev/dri/* 2>/dev/null
ls /usr/bin /usr/lib /usr/libexec 2>/dev/null | grep -iE 'gst|ffmpeg|avdec|omx|video|player|mplayer|mpv'
find /usr/lib -maxdepth 4 -name 'libgst*' -o -maxdepth 4 -name 'libav*' -o -maxdepth 4 -name 'libv4l*' \
     -o -maxdepth 4 -name '*omx*' 2>/dev/null | head -40
cat /proc/devices | grep -iE 'video|mpp|vpu|cedar'
ls /sys/class/video4linux 2>/dev/null
```

### 3.4 HUD / 仪表（Kombi）/ waze-on-cluster

- 仓库 README 把"画在仪表和 HUD 上、以及仪表上的 CarPlay 地图"归给**另一个源**
  `robertnisipeanu/idrive-apps`（`README.md:141-143`）——**不在本仓库**。
- 本仓库内与仪表相关的**只有**：
  - **读**仪表时间（`KombiIF` 的 `statusShowTimeDate`）：`apps/robertn_store/src/store.js:107,472-487`、
    `apps/robertn_store/package/manifest.json:70-77`（`statusShowTimeDate` 属性，`rs` 只读）。
    → 说明**仪表是一个可通过 SOME/IP 访问的独立显示域**，但本仓库只读它的时间。
  - "cluster-render" / "waze-on-cluster" 作为第三方工具在 Store 里出现并被处理，例如
    `apps/robertn_store/tools/test_view.js:65-71`（"Waze on cluster needs cluster-render"、
    "cluster-render cannot be removed"）、`package/CHANGELOG.md:60`；
    deploy 工具的测试里复刻了 `waze-on-cluster` 的 `component.json`：6 个单元
    （`waze-on-cluster.socket/.service/-patchd/-boot/-recovery/-capture`）+ recmgr 里额外声明 `carplay`
    （`deploy/test/run.js:7128-7148`）；`deploy/CHANGELOG.md:47` 还提到"Maps on cluster rewriting `aapd`"。
  - 渲染器 CHANGELOG 提到模板挂载失败时"the HMI and **the cluster's map** start without waiting for it"
    （`native/mgu-render/CHANGELOG.md:132`）→ 仪表上的地图来自 **`carplay`**（仪表 CarPlay 地图）。
- **⇒ 机制 `unknown`**：本仓库只证明"存在第三方工具 `cluster-render` / `waze-on-cluster` 和
  `Maps on cluster` 这类东西，它们通过 patch `carplay`/`aapd` 实现"，具体做法需另查
  `robertnisipeanu/idrive-apps`。HUD 更是零证据。
**车端只读探测**：
```sh
systemctl list-units --all 2>/dev/null | grep -iE 'cluster|kombi|hud|carplay|aapd'
ls -l /usr/bin | grep -iE 'cluster|kombi|hud|carplay|aapd'
cat /run/mgu-renderd/inputgate 2>/dev/null; ls -l /run/mgu-renderd 2>/dev/null
```
（更完整的显示域探测直接用仓库自带的只读探针：`native/mgu-render/tools/car-test/probe.js gpu|wayland|all`，
`CAR-TEST.md:115-118` 明确写了它读 `wayland-0`/`wayland-1` 的 globals、`wl_drm` device/PRIME、
`zwp_linux_dmabuf_v1` formats、`/sys/class/drm`、i915 频率、`/dev/dri` 与 HmiMain3D/mgu-render 已加载的 GL 库，
且 **read-only**（`CAR-TEST.md:23`）。）

---

## 4. 音频：**整体 `unknown`**

对以下关键词在全仓库（`.md/.c/.h/.js/.go/.sh/.conf/.py`）检索，**没有任何真实命中**：
`alsa`, `pulseaudio`, `aplay`, `amixer`, `/dev/snd`, `DiPlay`, `audio focus`/`AudioFocus`, 声道 `channel`,
`microphone`/`mic`（仅有 UI 注释 `apps/robertn_store/src/am_widgets.js:370` 的"mic button"与
`native/mgu-render/js/foreground_gate.js:29` 的"voice assistant"）。

- **音频输出 / 音频焦点 / 声道编号（idrive-apps 的 DiPlay 等）**：`unknown`
- **麦克风采集**：`unknown`
- 间接线索（**不能当作音频证据**）：Store 的 SOME/IP manifest 拿到了 `FrontCCU`、`KombiIF`、
  `Vehicle` 等接口（`apps/robertn_store/package/manifest.json:56-77`），但没有音频/电话音频接口；
  `oap-sdk` 公开 API 里也**没有** audio/TTS/telephony-audio 模块（`docs/PUBLISHING.md:94-99` 的
  `telephony` 之外无音频项）。

**车端只读探测（一次跑完）**：
```sh
ls -l /dev/snd /dev/snd/* 2>/dev/null; cat /proc/asound/cards /proc/asound/devices 2>/dev/null
ls /usr/bin /usr/sbin 2>/dev/null | grep -iE 'alsa|aplay|amixer|pulse|pactl|pipewire|jack'
find /usr/lib -maxdepth 3 -name 'libasound*' -o -maxdepth 3 -name 'libpulse*' 2>/dev/null
ps -ef | grep -iE 'pulse|pipewire|alsa|audio' | grep -v grep
# 音频焦点 / DiPlay 的 API 痕迹（在 app 管理器与 stock app 的 JS 里）：
grep -rIl --include='*.js' --include='*.json' -iE 'DiPlay|AudioFocus|audofocus|audioFocus|soundChannel' \
     /usr/lib/oap-mainapp /var/opt/public/oap/oap_12201 2>/dev/null | head -20
```
（`DiPlay` 若命中，直接给 HiCar 音频焦点方案定调；未命中则说明需要走原生 ALSA。）

---

## 5. 网络与外设

### 5.1 mgu-uplink 的取网方式（**只给被授权的 uid 上网**）

- 设备优先序（`native/mgu-uplink/README.md:32-39`）：
  `wifi` → `usb`（内核驱动的 USB 网卡：`asix`, `ax88179_178a`, `smsc95xx`）→ `usbecm`
  （CDC-ECM，华为 E3372h `12d1:14db`/`14dc`，仍是安装盘模式 `12d1:1f01` 时做 mode-switch）→
  `rndis`（Android USB tethering）→ `ncm`（CDC-NCM，Pixel 6+）→ `iphone`（usbmux+lockdown 配对）。
- 落地为 `vethuplink` + 表 110 + ip rule（pref 1100/1101/1102）+ nft `table inet mgu_uplink`，
  只允许配置的 uid 出网，拒绝入向/转发；**不动车机默认路由、主表与 resolver**
  （`README.md:6-25`）。
- 控制面：`/run/mgu-uplink/ctl.sock`（root 0600，一行 JSON）；Store 不直接连它，由 updater 转发
  （`README.md:218-236`、`native/mgu-updater/README.md:466-475`）。

### 5.2 Wi-Fi：own supplicant 与"借车机的 supplicant"

- 首选自己的 `wlan1` + 自带 `mgu-wpa`（upstream wpa_supplicant **2.10** + 针对车机驱动的 patch，
  编译选项 nl80211/ctrl socket/WPA2-WPA3 personal，**无 EAP/WPS/P2P/D-Bus**）：
  `README.md:107-114`、`README.md:278-284`、`native/mgu-uplink/wpa/config`。
- 无 `wlan1` 的 iDrive 7（**Broadcom BCM4359 / `bcmdhd`**）→ **借车机自己的 `wlan0`**，走车机的
  **D-Bus wpa_supplicant**（`wifi.backend=car-supplicant`），网络只存在 supplicant 内存里、
  打 `id_str="mgu-uplink"` 标签，从不写它的配置：`README.md:124-133`、`native/mgu-uplink/carwpa.go:1-10`。
- 车机网络栈的实际进程（测试里按真实命令行建模）：`/usr/sbin/connmand_nxp`、`/usr/sbin/connmand`、
  `/usr/sbin/wpa_supplicant_nxp`、`/usr/sbin/wpa_supplicant`、`/usr/sbin/hostapd`
  （`native/mgu-uplink/wpa_test.go:129-155`）。
- **Wi-Fi 被无线 CarPlay 占用时的冲突处理**（关键）：
  - `wlan1` 只在车机不用它（AP、P2P、自己的 supplicant 或 connman）时才被占用，车机一用就还回去
    （`README.md:109-114`）。
  - 无线 CarPlay / Android Auto 跑在车机 5 GHz 的 P2P 组上（`p2p-*` 接口）；
    连接期间车机 supplicant 不扫描手机所在频段，`status.json` 的 `wifi.paused` 为
    `carplay`/`android-auto`（`README.md:155-163`、`native/mgu-uplink/projection.go:1-14`）。
  - 判定方式是读 `/proc/net/tcp`/`tcp6` 中 **carplay uid 13002 / aapd uid 13006** 的非 loopback
    连接 + `p2p-*` 接口在收包（`native/mgu-uplink/projection.go:8-14,32-35,103-104`）。
  - 2.4/5 GHz 频段策略：默认 `wifi_5ghz=off`，优先 2.4 GHz，避免和 CarPlay 抢 5 GHz
    （`README.md:144-153`）。
- **⇒ 想在车机上"开 AP / P2P"**：`hostapd` 存在于车机（`wpa_test.go:153`），
  但 mgu-uplink **明确把 hostapd/P2P 管理的 `wlan1` 让给车机、自己不用**（`README.md:110-114`）。
  第三方 root 服务**能否自己起 hostapd / 改车机 AP**：`unknown`。

### 5.3 蓝牙：`unknown`（零证据）

- 全仓库检索 `bluez|bccmd|rfcomm|spp|bluetooth|BLE|hciattach|brcm_patchram`：
  **唯一命中是 Wi-Fi 的 Broadcom 芯片**（`bcmdhd`/BCM4359：`native/mgu-uplink/CHANGELOG.md:62`、
  `native/mgu-uplink/carwpa.go:4`）。
- **⇒ Bluetooth stack（BlueZ？bccmd？）、RFCOMM/SPP/BLE 可用性、以及 BT 芯片被谁占用：全部 `unknown`。**
**车端只读探测**：
```sh
ls -l /sys/class/bluetooth /sys/class/rfkill/* 2>/dev/null; rfkill list 2>/dev/null
ls /usr/bin /usr/sbin /usr/lib 2>/dev/null | grep -iE 'bluez|bluetooth|bccmd|btmgmt|hciattach|brcm|btattach'
ls -l /dev/ttyS* /dev/ttyAMA* 2>/dev/null | head
systemctl list-units --all 2>/dev/null | grep -iE 'blue|bt|hci'
ps -ef | grep -iE 'bluetooth|bccmd|btattach|hciattach|brcm' | grep -v grep
cat /proc/devices | grep -i bluetooth
```

### 5.4 USB 子系统与 carplay/aapd 的占用

- **root 工具可直接操作 usbfs**：`native/mgu-uplink/usbfs.go:1-26` 实现了
  `USBDEVFS_CLAIMINTERFACE / RELEASEINTERFACE / SETINTERFACE / CONTROL / BULK / CLEAR_HALT / SETCONFIGURATION`，
  设备路径 `/dev/bus/usb/<bus>/<dev>`（`usbfs.go:56-58`），"closing the file releases every claim,
  so a killed process never leaves the device held"（`usbfs.go:4-6`）。
- 设备识别靠 USB 描述符解析：`native/mgu-uplink/usbdesc.go`（含 iPhone `ff/fe/02` usbmux 接口、
  配置 3/4 的选择：`usbdesc.go:189,363`）。
- **被占用的设备一律不碰**：`README.md:52-54`
  （"A USB device that a kernel driver or another process holds is left alone, except an iPhone…"）。
- **iPhone 会从车机媒体守护进程手里"抢走"**，代价是那台 iPhone 的 USB 音乐/有线 CarPlay 停止，
  因为被切到网络设备/配置 4：`README.md:39,52-54,75-78`；
  可以用 `usb_phone = off` / `usb-phone` 请求完全放弃手机（保留给媒体、iAP2 与有线 CarPlay）：
  `README.md:83-97`。
- **carplay / aapd 是车机自己的 USB 大户**：它们是 stock 服务，各有专属用户
  （uid 13002 / 13006，`native/mgu-uplink/projection.go:8-11`），且 deploy 工具专门保证它们的
  可执行文件与配置对各自用户可读可执行（`deploy/README.md:436-438`）。
  测试还显示第三方工具会去 patch 它们（`waze-on-cluster`、`Maps on cluster rewriting aapd`：
  `deploy/CHANGELOG.md:47`）。
- **⇒ 结论**：USB **host 访问在 root 工具层面是可行的（usbfs 已在用）**，但**具体设备会不会被
  carplay/aapd/kernel driver 抢先占用需要实测**。`unknown` 部分是：能否稳定拿到 USB host 上的
  任意设备、以及是否能与 CarPlay 共存。
**车端只读探测**：
```sh
lsusb 2>/dev/null || cat /sys/kernel/debug/usb/devices 2>/dev/null | head -80
ls -l /dev/bus/usb/*/* 2>/dev/null | head -40
ps -ef | grep -E 'carplay|aapd|usbmuxd|ipheth|mediad|nfsd' | grep -v grep
ls -l /usr/bin/carplay /usr/bin/aapd /etc/aapd.conf 2>/dev/null
cat /proc/net/tcp | wc -l; systemctl status carplay aapd 2>/dev/null | head -40
```

### 5.5 上网（app 侧）

- App 要联网必须在 `package.json` 写 `"mguInternet": true`（`deploy/README.md:495`），
  root 工具写 `"internet": true` + `uids`（`deploy/README.md:526-532`）。
- 未授权 uid 在 uplink 离线时得到 `EHOSTUNREACH`，且**车机 resolver 本身到不了外网**
  （`native/mgu-uplink/README.md:19-21`）。

---

## 6. 输入

### 6.1 触摸：**不是 /dev/input，也不是 Wayland input，而是网络 PDU 劫持**

`native/mgu-render/src/touch.c:6-12` 与 `mgu-render.conf:66-77`：

- HMI（iDrive 7 = `HmiMain3D`，ID8 = `Hmi8`）从**中央显示屏**以 **UDP PDU** 读触摸，
  端口 **30567**；车上是显示屏经 APIX3 以太网、源地址 `<车机显示屏地址>` on `vlan73`
  （测试台是 `vminput` on `lo`）。
- app 声明区域（claim）后，渲染器插入一条**无状态 nftables 规则**（`raw prerouting`, `notrack`），
  把目标端口 30567 改写成 **30570** 送到自己（自己回注到 HMI 用源端口 30571）
  （`touch.c:9-11,46-47`；表名 `ip mgu_render`，`touch.c:47`）。
- PDU 格式（Hmi8 `CHmiTouchScreenDevice::decodeTouchScreenPduData`）：16 字节头（大端 id+length+8B 时间戳），
  触摸屏数据 id `0xB0048002`；`[37] & 0x1f` = 手指数；第一指 `[38]` X(u16)、`[44]` Y(u16)，
  `[47]` bits4-5 = 事件（1 down / 2 move / 3 up）、bits0-3 = 手指 id（`touch.c:25-29`）。
- 失败保护：无 claim → 无规则；guard 进程心跳，渲染器挂掉/超时（1500 ms 无心跳）自动删规则
  （`touch.c:22-23,46`）。
- 已发现的坑：车机的 release firewall（`ip filter input` 末尾 logblocked=drop）**只放行 30567**，
  所以每次下规则都要额外插一条 30570 的 accept，否则"diverted touches never arrive（iDrive 8 car）"
  （`touch.c:51-54`）。
- **其它程序也可自行开 nft 表抢触摸**（IterioDev 的渲染器用表 `ip touchroute`、端口 30568/30569，
  两者互不干扰、轮流生效：`touch.c:14-18`）。

⇒ **触摸事件的获得方式 = 原生程序 + nft + UDP socket，不是 `/dev/input` 读取，也不是 Wayland
`wl_touch`**。（`dbr.h:47` 里的 `DBR_TOUCH_SRC_EVDEV` 只是 display-bridge 协议里的一个**标签值**，
不代表真的读 evdev：`native/mgu-render/src/dbr.c:67`、`test_dbr.c:75`。）

### 6.2 iDrive 控制器（旋钮/按键）

- 走 **SOME/IP `FrontCCU`**（`apps/robertn_store/package/manifest.json:62-69`，
  `statusRotaryEncoderState` 只读）；
- 或者用第三方 gate 库 **`mgu-inputgate.so`** 注入 HMI：渲染器只在自己有 app 持有 GRAB 时，
  绑定抽象 socket **`@mgu-renderd-ccu`** 并维护文件 **`/run/mgu-renderd/inputgate`**
  （`native/mgu-render/README.md:189-197`；`mgu-render.conf:84-89`；`PROTOCOL.md:242-243`）。
  没有 gate 时 app 自己读 `FrontCCU`（`README.md:269-275`：`gpu.grab(true, ['knob','press','tilt'])`）。
- gate 由 idrive7-apps 的 installer 装（`mgu-inputgate-guard.service`、
  `hmi.service.d/zz-mgu-inputgate.conf`、`/var/opt/mgu-renderd/{mgu-inputgate.so,inputgate-guard.sh,inputgate.env,inputgate.strikes}`）
  —— `deploy/unit/mgu-deploy.js:2699-2715`。**这就是"preload 型工具"的现成范例。**

### 6.3 `/dev/input` 与方向盘按键：`unknown`

- 仓库内**没有任何** `/dev/input`、`uinput`、`EV_KEY`、`KEY_*`、`evdev` 读取代码。
- 方向盘按键（上一首/下一首/播放暂停，SWC）：**零证据** → `unknown`。
  最可能的路径是 `FrontCCU` 的按键事件或某个 SOME/IP 媒体接口，但需实测。
**车端只读探测**：
```sh
cat /proc/bus/input/devices 2>/dev/null; ls -l /dev/input /dev/input/by-path 2>/dev/null
ls /usr/lib/oap-mainapp/src-gen /usr/lib/oap-mainapp/src-gen/someip 2>/dev/null | grep -iE 'ccu|input|media|audio|key'
grep -rIl --include='*.json' -iE 'FrontCCU|SteeringWheel|SWC|MediaControl|audioFocus' \
     /usr/lib/oap-mainapp /var/opt/public/oap 2>/dev/null | head -20
nft list ruleset 2>/dev/null | grep -nE '30567|30570|30571|mgu_render|touchroute'
```

---

## 7. 安装 / 更新 / 离线

### 7.1 Store 安装 OAP app 与 tool 的确切产物布局

**Tool（root 组件）** —— artifact `<id>@<version>.tgz` 内含
`component.json`（根）、`files/<path>`、`units/<name>`、`dropins/<unit>.d/<name>`
（`deploy/README.md:365-372`）。车端落地：

```
/var/opt/<id>/versions/<version>/<files...>      # deploy/README.md:391
/var/opt/<id>/current -> versions/<version>      # deploy/README.md:391
/etc/systemd/system/<unit>                       # units[]，deploy/README.md:392
/etc/systemd/system/<target>.wants/<unit>        # enable[]，deploy/README.md:393
/etc/systemd/system/<other>.d/<name>             # dropins[]，deploy/README.md:396
/etc/systemd/system/<unit>.d/zz-mgu-deploy-limits.conf  # deploy 自动加，mgu-deploy.js:1234-1239
/etc/recmgr-restartlist.conf 增删（[Whitelist]/[WhitelistExitSuccess]）  # mgu-uplink/README.md:300
```
实例：`native/mgu-render/component.json:12-41` 对应的实际路径见 `native/mgu-render/README.md:61-88`。

**App（OAP 包）**：
- 三种包格式：flat tgz（`tools/oap_pack.js`，文件在根）、npm-format tgz（文件在 `package/`）、
  `.mgu`（`meta.json` + `source/`）（`deploy/README.md:374-380`）。
- 装之前会补齐 app manager 需要的东西（`deploy/README.md:462-486`）：加 `"mguLocalOnly": true`；
  无 `node_modules`/`npm-shrinkwrap.json` 就补一个空 shrinkwrap；`permissions.json` 补
  `masterAccessTable`/`masterRegistrationTable`；SOME/IP manifest 补
  `de.bmw.infotainment.certification.Certification`（否则拿不到 keychain）；iDrive 7 上剔除固件没有的
  接口（如 `hmi.entrypoint2`）；**如果 JS `require('oap-sdk')` 而包里没有，就从 donor 生成该模块**
  （`deploy/README.md:479-486`）。
- `package.json` 的字段：`mguHmi`、`mguInternet`、`mguAppStartType`
  （`manually`(默认)/`autostart`/`lum`）、`mguLocalOnly`（`deploy/README.md:488-500`）。
- `rhmiData/`：`rhmiData/application.json` + `uiDescriptions/ID7|ID8/`；
  **没写 `mguHmi` 时就用 rhmiData 推断**（`docs/PUBLISHING.md:41-46`）。
  实例：`apps/robertn_store/package/rhmiData/application.json`、
  `rhmiData/uiDescriptions/ID7/application.xml`（`uiDescription.json` 128 KB）。
- 车端注册：
  - iDrive 7：包放进 MainApp 的 `preinstalled_apps/<id>@<ver>.tgz`，
    注册表是 `/var/opt/public/oap/oap_12201/data/apps/<id>.json`（含 `userId`）；
    **安装可能"bounce" app manager**（`deploy/README.md:630-638`）。
  - iDrive 8：排队，开机由 `mgu-deploy-apply.service` 应用（`deploy/README.md:568-579`）。
  - app 的 home：`/var/opt/public/oap/oap_<uid>/`，数据在 `.../data/`（
    上网租约写 `/var/opt/public/oap/oap_<uid>/data/uplink.json`，`native/mgu-uplink/README.md:16`）。
- **离线 USB**：`node mgu-install.js usb-repo <stick> [...]` 把源写成 `mgu-repo/<name>/`
  （`deploy/README.md:184-205`）；车机读 `/media/<label>` 下的 `catalog.json` 或 `mgu-repo.json`
  作为 `usb:<label>[/<path>]` 源（`native/mgu-updater/README.md:142-151`）。

### 7.2 `catalog.json` schema 2 必填字段

`docs/PUBLISHING.md:142-155`（权威表）：

- **必填**：`id`、`kind`（`app`|`tool`）、`version`（`x.y.z`，每个 id 一次）、
  `artifact`（必填对象：`name` = `<id>@<version>.tgz`、`size`、`sha256`（安装前校验）、
  `url`（绝对，或相对 catalog 的路径））。
- 可选：`title`、`description`、`author`、`icon`+`iconSha256`（PNG ≤128 KiB）、
  `build`（`"unit"` = 源码包在车机上构建）、`requires`（`{"<id>":"<min version>"}`，先装）、
  `optional`、`uninstallable`、`mguHmi`、`mguProvides`、`mguNeeds`、`texts`。
- 顶层：`{"schema": 2, "commit": "<HEAD>", "components": [...]}`（`release/README.md:131-157`）。
- schema 1（缺可选字段）也接受（`docs/PUBLISHING.md:163`）。

### 7.3 `mgu-repo.json` 从**分支**构建的完整可行路径

本仓库已经把这条路走通（`mgu-repo.json:1-6` 只列了 Store，`"build": "unit"`）：

1. **源仓库根有 `mgu-repo.json`**，`{"schema": 1, ...}`（`docs/PUBLISHING.md:171-184`；
   校验见 `native/mgu-updater/js/sources.js:442-449`）。
   条目可以是 `components[]`（逐组件）、`apps`（`path: "apps/*"` + `manifest`，整个目录自动发现）、
   `tools[]`（预编译工具，含 `service`/`preload`）。
2. **owner 在 Store 里把该 GitHub repo 加为源并选 `Branches → <branch>`** →
   channel 变成 `branch:<name>`，head commit 即 revision（`docs/PUBLISHING.md:194-206`）；
   未指定时：有 release 走 `releases`，否则默认分支（`native/mgu-updater/README.md:32-37`）。
3. **车端下载该 commit 的 tarball**（`sources.js:430-441` `repoCatalog`），
   按条目决定构建方式：
   - `"build": "unit"` 或省略 → **source package**：读 app 目录的 `mgu-app.json`
     （`{schema,id,version,tree,modules[],sdk[],internet?}`，`docs/PUBLISHING.md:210-235`），
     由 **deploy 工具**在车机上用 `tools/oap_link.js` 把它跟 donor 的 oap-sdk 模块链成
     `javascript/app.js` 再安装。
   - `"build": {"node"|"python": "<script>", "args": [...]}` → **跑源仓库自己的构建脚本**，在车机上、
     以**非特权 uid、无网络、10 分钟、200 MB** 的沙箱里，工作目录是仓库的可写副本
     （`docs/PUBLISHING.md:237-246`）。环境变量：`MGU_SDK_DONOR`（只读 donor bundle）、
     `MGU_OUT`（空目录，必须恰好产出一个 `<id>@<version>.tgz`）；`"sdk": "<folder>"` 会先把从 donor
     生成的 oap-sdk 模块放进去（`docs/PUBLISHING.md:248-252`）；
     参数里 `{id}`/`{version}`/`{dir}` 会被展开（`:266-269`）。
   - `"shared": [...]` 限定只下载/只关心哪些路径（`:256-261`）；`"network": true` 或 app id 列表
     允许构建期下载，走车机给的 HTTP 代理（`:262-265`）。
   - `"tools"` 条目**不需要构建**（`component.json` 里指向已提交的预编译文件），
     或写成 `service`/`preload` 由 updater 合成（`docs/PUBLISHING.md:286-322`）。
4. **Id 冲突**：同 id 已被别的源装过时，**只有"车机自己构建的"才能装成 `<id>2`/`<id>3`**
   （release/catalog/index 包同 id 直接装不了）（`docs/PUBLISHING.md:28-35`）。
5. **离线等价路径**：`mgu-install.js usb-repo <stick> github:<owner>/<repo>` 会把整个 checkout
   写到 U 盘（`deploy/README.md:196-197`），车机把 U 盘目录当 `file` 源读同一份 `mgu-repo.json`
   来构建；`docs/PUBLISHING.md:351-356`。
6. **发布方（本仓库自己）的路径**（作为参考实现）：`release/README.md:11-18`
   （`list`/`build`/`check`/`versions`/`stamp`/`publish`），走 GitHub Actions
   （`release/README.md:183-210`），`MGU_PUBLISH=dir:<folder>` 可写到本地目录当 U 盘
   （`release/README.md:212-227`）；分支通道就是靠 repo 根的 `mgu-repo.json` 被车机读
   （`release/README.md:110-112`）。
7. **上真车前必须做的"任意顺序更新"测试**（本仓库的硬规矩）：
   `AGENTS.md:33-44` —— 从已发布版本出发，把分支所有组件 stamp 并
   `MGU_PUBLISH=dir:<folder>` 发布到目录，把该目录当 U 盘给车机，**只更新被改的那个组件**，
   重启后确认 updater 在跑、Store 有 tile、还能继续更新其余组件；每个被改组件重复一遍。

---

## 8. emulator / 离车模拟

仓库里**没有 QEMU 定义、没有离车整车模拟器**。有的是三类"点状"替身：

| 存在 | 覆盖什么 | 不覆盖什么 | 证据 |
|---|---|---|---|
| `deploy/test/run.js`（`MGU_DEPLOY_FAKE_ROOT=1`）+ `deploy/test/fake_*.sh` | **deploy 工具**的全部决策逻辑：文件系统、systemd、mount、recmgr、quota、crash list、app manager bounce、iDrive 7/8 分支 | 真机内核/DBus/硬件；"a fake root"（`deploy/README.md:649`） | `deploy/test/run.js:4-5,262,355,470` |
| Docker + **Node 8.16.2** 跑车端代码 | 运行时兼容性（Node 8 / 8.9.4） | 任何系统调用/权限模型 | `deploy/README.md:643-646`、`deploy/test/run.sh:4` |
| `native/mgu-uplink/test/vm-gadget.sh`（Linux VM + `dummy_hcd` + `usbipd` + TAP + dnsmasq） | **USB gadget 侧**：模拟 ECM/NCM/RNDIS/`rndis-e0`/iPhone 各种 USB 手机与网卡，验证 uplink 的枚举与取网 | 车机自身 USB host/内核驱动、carplay/aapd 的占用 | `native/mgu-uplink/test/vm-gadget.sh:2-17`、`gadget_test.go:6-9` |
| `native/mgu-render` 的 Docker 测试（Ubuntu 24.04 + Mesa llvmpipe） | GLES2 执行器、页面模板脚本、**录制会话逐帧比对**（`test/sessions/`，含上游/IterioDev 参考实现） | 真 GPU/真 compositor/零拷贝 wl_drm（测试用 mock compositor） | `native/mgu-render/README.md:279-287`、`test/mock_hmi.c:1-8`、`test/sessions/README.md` |
| **MGU VM**（`vminput`） | 只在**代码里被探测**：`/usr/bin/vminput` 存在 → 触摸模式取 `vm`，走 `lo` 而不是 `vlan73` | 不是仓库内的模拟器实现；是 IterioDev 的测试台自带的虚拟输入 | `deploy/unit/mgu-deploy.js:75,2779`、`src/touch.c:7`、`test/run.js:8885-8888` |
| `deploy/transport/` + `deploy/test/transport_test.py` | 找车机（ENET/热点/HSFZ 识别）、relay、假 SSH/FTP | 车机内部行为 | `deploy/README.md:13,243-286` |

**⇒ 结论**：本仓库**不提供**能替代真车的运行环境；所有能力断言的最终裁决都在真车。
最接近"只读全面体检"的现成工具是 **`deploy/hu check`**（`deploy/README.md:212`，明确写
"read-only checks of the unit"），它内部就是 `mgu-deploy.js check`
（`deploy/unit/mgu-deploy.js:7630-7700`），会打印 root/Node/systemd 版本/`/` 挂载/`/var/opt` 可写/
`mgu_wayland` 与 `tm_oap_app` 组/winston 单元/oapcontroller 与 app manager pid/
`usableUidsAndGids`/app-privacy 状态/display-bridge 状态/每个 app 的 tile 状态。

---

## 9. 能力矩阵总表

| 能力 | 可行性 | 证据 | 待验证 / 车端只读探测 |
|---|---|---|---|
| **USB host 访问** | ✅ 可行（root 工具直接 usbfs ioctl） | `native/mgu-uplink/usbfs.go:1-26`（claim/control/bulk 全套）；`/dev/bus/usb/BUS/DEV`（`:57`）；"A USB device that a kernel driver or another process holds is left alone"（`native/mgu-uplink/README.md:52-54`） | 哪些设备已被 carplay/aapd/kernel driver 占用：`lsusb`、`ls -l /dev/bus/usb/*/*`、`ps -ef \| grep -E 'carplay\|aapd\|usbmuxd'` |
| **USB gadget（让车机当 device）** | ❓ `unknown`（uplink 只做 host 侧；gadget 只在测试 VM 里） | gadget 仅见于 `native/mgu-uplink/test/vm-gadget.sh:2-17`（测试用 dummy_hcd），产品代码无 | `ls /sys/class/udc`、`mount \| grep configfs`、`cat /proc/config.gz \| zcat \| grep -E 'USB_GADGET\|DUMMY_HCD'` |
| **Wi-Fi station（连外部 AP）** | ✅ 可行（自有 wpa_supplicant 或借车机 supplicant） | `native/mgu-uplink/README.md:99-163`；`mgu-wpa` = wpa_supplicant 2.10 + patch（`README.md:278-284`） | 5 GHz 与 CarPlay 共存实测；`status.json` 的 `wifi.paused`：`cat /run/mgu-uplink/status.json` |
| **Wi-Fi AP（hostapd）** | ❓ `unknown` | 车机有 `/usr/sbin/hostapd`（`wpa_test.go:153`），但 uplink **让出**被 hostapd 管的口（`README.md:110-114`） | `ps -ef \| grep hostapd`；`iw dev`；`systemctl status hostapd connman`；`cat /etc/hostapd* ` |
| **Wi-Fi P2P** | ❓ `unknown`（只有"车机的 P2P 被观察到"） | `native/mgu-uplink/projection.go:11-14`（`p2p-*` 组在收包）；`wpa/config` 明确 **无 P2P** | `iw dev \| grep -A3 p2p`；`ls /sys/class/net \| grep p2p`；`wpa_cli -i wlan1 p2p_find`（**会改状态，谨慎**） |
| **BT RFCOMM/SPP** | ❓ `unknown`（零证据） | 全库无 bluez/rfcomm/spp 命中（唯一 Broadcom 命中是 Wi-Fi `bcmdhd`） | 见 §5.3 探测块 |
| **BT BLE** | ❓ `unknown`（零证据） | 同上 | 同上 |
| **H.264 硬解** | ⚠️ 有路但 `unknown`（解码器不在本仓库） | 渲染器只吃已解码帧文件，NV12 = "the layout hardware decoders write"（`CHANGELOG.md:16-17`、`PROTOCOL.md:168`、`README.md:257-267`） | 见 §3.3 探测块（`/dev/video*`、libgst/libav/omx、`/proc/devices`） |
| **视频上屏（渲染器路线）** | ✅ 可行 | `native/mgu-render/README.md:257-267`（`gpu.video()` + `videoOp()`，I420/NV12，≤12/32 MiB）；`PROTOCOL.md:148,168` | 需要一个写 `/dev/shm/mgu-video-*` 的播放器（uid 必须是 app/root/`nobody`） |
| **音频输出** | ❓ `unknown` | 全库无 ALSA/Pulse/`/dev/snd`/DiPlay/audio-focus 命中（§4） | 见 §4 探测块 |
| **麦克风采集** | ❓ `unknown` | 同上（只有 UI 上的 mic 图标注释 `am_widgets.js:370`） | 见 §4；另需 `arecord -l` 与 app 侧 `grep -ri audiocapture /usr/lib/oap-mainapp` |
| **音频焦点 API** | ❓ `unknown` | 零证据 | `grep -rIl -iE 'DiPlay\|AudioFocus' /usr/lib/oap-mainapp /var/opt/public/oap` |
| **触摸读取/注入** | ✅ 可知可行（改为劫持 UDP PDU + nft，不是 evdev） | `native/mgu-render/src/touch.c:6-12,25-29,46-54`；`mgu-render.conf:66-77`；已踩坑：firewall 只放行 30567（`touch.c:51-54`） | `nft list ruleset \| grep -E '30567\|30570\|mgu_render'`；`ls -l /dev/input`（确认是否另有 evdev 节点） |
| **触摸注入（主动发事件）** | ⚠️ 未实证（原理可行：往 30567 发同格式 PDU） | PDU 格式完整公开（`touch.c:25-29`）；vminput 走 `lo` 可被接受（`touch.c:51-54`、`conf:71`） | 需要在车上小规模试发并观察 HMI 反应（**有状态**，非只读） |
| **按键注入（方向盘 SWC）** | ❓ `unknown` | 零证据；最可能路径是 `FrontCCU`（`manifest.json:62-69`） | 见 §6.3 探测块 |
| **iDrive 旋钮/按键读取** | ✅ 可行（SOME/IP FrontCCU，或 gate 库） | `manifest.json:62-69`；`mgu-render/README.md:189-197,269-275`；`PROTOCOL.md:242-243` | `ls -l /run/mgu-renderd/inputgate`；`grep -rl FrontCCU /usr/lib/oap-mainapp/src-gen` |
| **全屏视频 / 自建 Wayland 图层** | ✅ 可行 | `src/main.c:5-9,282-286,578-603`（wl_compositor + ivi_application + ivi_controller，自设 layer 矩形）；ivi id 规划 `README.md:171-175`；`XDG_RUNTIME_DIR=/run/wayland`（`mgu-render.service:8`） | 倒车影像等 yield surface 会顶掉（`conf:30-32`）；`ls -l /run/wayland/`，`CAR-TEST.md` 的 `probe all` |
| **root 常驻服务** | ✅ 可行且是本仓库的常态 | `deploy/README.md:385-412`；`native/mgu-render/component.json:22-41`；服务 package 限 x86-64 ≤16 MiB（`deploy/README.md:502-511`） | 单元要进 recmgr 名单、新工具"下次启动"才起（`deploy/README.md:407-410`）；`mgu-deploy.sh check` |
| **LD_PRELOAD 注入 stock 进程** | ✅ 可行（带 boot guard，失败自动放弃） | `docs/PUBLISHING.md:310-322`；`sources.js:375-395,752-806` | 已装实例：`/var/opt/mgu-renderd/mgu-inputgate.so`（`mgu-deploy.js:2704-2715`） |
| **联网（仅被授权 uid）** | ✅ 可行 | `native/mgu-uplink/README.md:6-25`（表 110 + ip rule + nft，只放行指定 uid）；app 需 `mguInternet: true`（`deploy/README.md:495`） | `cat /run/mgu-uplink/status.json`；`nft list table inet mgu_uplink` |
| **联网（车机自身 / 任意进程）** | ❌ 被设计性阻断 | "The unit's resolver does not reach the internet"（`mgu-uplink/README.md:19-21`） | `ip route`；`resolvectl status`/`cat /etc/resolv.conf` |
| **改 stock 服务/文件** | ⚠️ 可行但要小心，且部分被自动纠正 | 钩子可 remount rw 写 `/`（`deploy/README.md:436`）；deploy 会把 `carplay`/`aapd`/`/etc/aapd.conf` 权限改回来（`:436-438`）；`oapcontroller` 不可动（`:411-412`） | — |
| **JVM** | ❓ `unknown`（零证据） | 无任何 java/JVM 命中 | `which java`；`ls /usr/lib/jvm` |
| **Python** | ✅ 3.12 由工具提供（车机原生无） | `native/mgu-python/README.md:1-27`；`native/app-privacy/README.md:107` | `ls -l /var/opt/mgu-python/current/bin/python3`；`/var/opt/mgu-python/current/bin/python3 -V` |
| **崩溃即整车重启**（平台风险，非能力） | ⚠️ 必须规避 | `deploy/README.md:534-553`；服务自动拿到 `LimitCORE=1`（`mgu-deploy.js:1236-1239`） | 新进程的名字要么进 crash list，要么如图所示被 `LimitCORE=1` 保护 |

---

## 10. 最大 unknown（按对 HiCar 移植的影响排序）

1. **音频全链路**（输出 + 焦点 + 麦克风）—— 本仓库零证据。没有音频焦点 API 就无法安全地
   播报导航/语音；没有麦克风就做不了 HiCar 语音。**这是最大空白。**
2. **H.264 硬解通路** —— 只证明"存在写 NV12 的硬解器"，没有解码器/接口证据；决定视频投射能否上车。
3. **方向盘按键（SWC）事件源** —— 决定"上一首/下一首/播放暂停"能否接管。
4. **蓝牙栈（BlueZ/bccmd）与 RFCOMM/SPP/BLE** —— 零证据；决定 HiCar 能否走 BT 通道。
5. **Wi-Fi AP/P2P 能否由第三方自行开启** —— 车机有 hostapd，但 uplink 主动避让；决定手机互联的
   Wi-Fi 直连方案。
6. **`/dev/input` 是否真实存在且可用** —— 仓库只证明触摸走了 UDP PDU 劫持这条路。
7. **HUD / Kombi 输出的实现机制** —— 本仓库只有 `KombiIF.statusShowTimeDate`（只读时间）
   与第三方 `cluster-render`/`waze-on-cluster` 的名字，做法在别的仓库。

---

## 11. 需要车端执行的**最小只读命令集**

全部只读、不改状态；建议用 `deploy/hu connect --cmd '<cmd>'` 或
`deploy/hu connect --hold 1800`（`deploy/README.md:243-286`）一次跑完。

**A. 先跑仓库自带的体检（最省事，已覆盖一半问题）**
```sh
node /var/opt/mgu-deploy/mgu-deploy.js check        # root/systemd/挂载/组/winston/oapcontroller/tile
node /var/opt/mgu-deploy/mgu-deploy.js status --read-only --json
```
（`deploy/README.md:212,292-293`、`deploy/unit/mgu-deploy.js:7630-7700`）

**B. 运行时与文件系统总览**
```sh
cat /proc/version; cat /etc/os-release 2>/dev/null; systemctl --version | head -1; node --version
ls -d /var/opt/mgu-python/current/bin/python3 2>/dev/null && /var/opt/mgu-python/current/bin/python3 -V
which java javac 2>/dev/null; ls -d /usr/lib/jvm 2>/dev/null; echo '--jvm done--'
ls -l /dev/dri /dev/snd /dev/input /dev/video* /dev/bus/usb/*/* /run/wayland 2>/dev/null | head -60
mount | head -40
```

**C. 显示 / GPU / 全屏视频**
```sh
ls /sys/class/drm; cat /sys/class/drm/card0/gt_act_freq_mhz 2>/dev/null
nft list ruleset 2>/dev/null | grep -nE '30567|30570|30571|mgu_render|touchroute'
ls -l /run/mgu-render/ /run/mgu-renderd/ 2>/dev/null; cat /run/mgu-renderd/inputgate 2>/dev/null
```
（更完整的 Wayland globals / GL 库检查：`native/mgu-render/tools/car-test/probe.js all`，read-only，
`CAR-TEST.md:23,115-118`）

**D. 音频**
```sh
cat /proc/asound/cards /proc/asound/devices 2>/dev/null; ls -l /dev/snd 2>/dev/null
ls /usr/bin /usr/sbin 2>/dev/null | grep -iE 'alsa|aplay|amixer|pulse|pipewire'
find /usr/lib -maxdepth 3 -name 'libasound*' -o -maxdepth 3 -name 'libpulse*' 2>/dev/null
ps -ef | grep -iE 'pulse|pipewire|audio' | grep -v grep
grep -rIl --include='*.js' --include='*.json' -iE 'DiPlay|AudioFocus|audioFocus' \
     /usr/lib/oap-mainapp /var/opt/public/oap 2>/dev/null | head
```

**E. 蓝牙**
```sh
ls -l /sys/class/bluetooth /sys/class/rfkill 2>/dev/null; rfkill list 2>/dev/null
ls /usr/bin /usr/sbin /usr/lib 2>/dev/null | grep -iE 'bluez|bluetooth|bccmd|btmgmt|hciattach|brcm'
ps -ef | grep -iE 'bluetooth|bccmd|hciattach|btattach' | grep -v grep
```

**F. 网络 / CarPlay 占用 / USB**
```sh
ls /sys/class/net; iw dev 2>/dev/null; cat /run/mgu-uplink/status.json 2>/dev/null
ps -ef | grep -E 'connman|wpa_supplicant|hostapd|carplay|aapd|usbmuxd' | grep -v grep
lsusb 2>/dev/null || head -80 /sys/kernel/debug/usb/devices 2>/dev/null
ls -l /usr/bin/carplay /usr/bin/aapd /etc/aapd.conf 2>/dev/null
```

**G. 输入 / 仪表 / HUD**
```sh
cat /proc/bus/input/devices 2>/dev/null
ls -l /dev/input /dev/input/by-path 2>/dev/null
systemctl list-units --all 2>/dev/null | grep -iE 'cluster|kombi|hud|carplay|aapd|display-bridge'
ls /usr/lib/oap-mainapp/src-gen /usr/lib/oap-mainapp/src-gen/someip 2>/dev/null \
  | grep -iE 'ccu|input|media|audio|kombi|hud'
```

---

## 附：写文件范围声明

本文只写入 `hicar-id7/recon/mgu-platform.md`；
`mgu-store` 仓库**全程只读**，未创建/修改/删除其中任何文件。
