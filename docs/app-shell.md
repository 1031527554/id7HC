# 应用壳（hicar7_app）实现与离线验证

- 日期：2026-11-26（**2026-12-10 复核更新**：§6 的缺口状态已按代码现状逐条核对）
- 对应里程碑：M2/M3 的应用侧；本文件记录**已实现并可离线验证**的部分
- 依赖：[`media-input-path.md`](media-input-path.md)（渲染器契约与分工）、[`packaging.md`](packaging.md)（打包形态）

## 1. 现在有什么

| 文件 | 作用 |
|---|---|
| [`src/app.js`](../apps/hicar7_app/src/app.js) | `OnlineApp` 生命周期接线：初始化 → 连渲染器 + 连服务 → 入口点执行 → 关闭清理 |
| [`src/state.js`](../apps/hicar7_app/src/state.js) | 连接状态机 + 渲染/输入策略（纯逻辑，无依赖） |
| [`src/protocol.js`](../apps/hicar7_app/src/protocol.js) | 与原生服务的行分隔 JSON 协议：编码、增量拆行、可注入 socket 的客户端 |
| [`src/renderer.js`](../apps/hicar7_app/src/renderer.js) | mgu-render 接线：能力探测 → 放置/claim/多指/控制器/视频 → 每帧 `videoOp` → `alive()` |
| [`lib/mgu_render_client.js`](../apps/hicar7_app/lib/mgu_render_client.js) | **上游原样 vendored** 的渲染器客户端（见 §5） |
| `test/*.test.js` | 离线单元测试（Node 上跑，不需要车机/oap-sdk） |
| [`tools/gen_rhmi.js`](../apps/hicar7_app/tools/gen_rhmi.js) | 生成 `rhmiData/uiDescriptions/ID7/{application.xml,uiDescription.json}` 与 6 个语言文本 |
| [`tools/test_rhmi.js`](../apps/hicar7_app/tools/test_rhmi.js) | 离线校验上面的 RHMI 文件（75 checks） |

### 1.1 RHMI 界面（iDrive 7）：tile 与首屏

`application.json` 早就声明了 `uiDescriptions/ID7/{application.xml,uiDescription.json}` 与 `stringsPath`，但**这两个文件和文本文件此前不存在**——装上去的结果是"没有界面/没有 tile"。现已由 `tools/gen_rhmi.js` 生成（表驱动：XML 与 JSON 出自同一张表，单元格、`Focusable`、名字不可能各写各的）：

```sh
cd apps/hicar7_app && node tools/gen_rhmi.js && node tools/test_rhmi.js
# rhmi: 1 state, 6 ids, 6 locales, 75 checks pass
```

- **首屏**（mgu-render 不在时的降级界面）：标题 + 一行状态（“Not connected”/“未连接”）+ 一句提示（先启动接收服务再连手机）。全部是**不可聚焦的 label**——诚实地反映现状：界面还没有可交互的输入绑定。
- **状态 id 20974 与焦点 id 2** 与 `application.json` 的 `entryPoints[0]` 一致；生成器会**先校验**再写（对不上就报错，避免"tile 指向不存在的状态"）。
- **语言**：`en_GB`/`en_US`/`zh_CN`/`zh_TW`/`zh_yue_Hans_CN`/`zh_yue_Hant_CN`（车机是中文环境时 tile 不会空白）；校验器要求**所有语言都覆盖全部字符串 id**。
- **widget 名取自上游 Store 自己的屏幕**（`LT_State_Wide`、`LT_Label_1Row`、`LT_Label_4Row_1TextDyn`），不是我们编的。
- 校验器实现的正是上游 `apps/robertn_store/tools/test_rhmi.js` 的那组不变式：XML 与 JSON 的容器/组件/类型/widget 单元格/`Focusable` 必须一致、id 在容器/布局组/组件间唯一、每个组件一行、`application.json` 的入口状态与图标可解析。
- **仍未做**：可交互的首屏（按钮/输入绑定）、ID8 描述（我们没有 ID8 车机，`mguHmi` 只声明 ID7）、以及真机上"tile 是否出现"的实测（M0 之后）。

### 1.1b 磁贴图标：**生成**的 140×140 RGBA

图标不是手工塞进仓库的二进制，而是 `tools/make_icon.js` 生成的（`gen_rhmi.js` 顺带产出）：**140×140、PNG colorType 6（RGBA，带透明）**。格式取自**上游真实应用**的对照——它的图标正是 RGBA，而我们最初那张是 RGB，在按主题合成的磁贴上会显示成不透明方块。`tools/test_rhmi.js` 会对尺寸与 colorType 直接断言（共 90 checks）。

### 1.1c 文本包：**37 个 locale**（与上游应用同量级）

同一个工作区里每个应用都发 **32–37 个** locale（robertn_store 37、idrive-apps/waze 37、idrive-apps/release 32）——只发 6 个的话，车机语言不在其中时磁贴标题就没有词。现在 [tools/locales.js](../apps/hicar7_app/tools/locales.js) 提供**与参照应用完全相同的 37 个 locale**（含 RTL 的 `ar_AE`/`he_IL`、4 个中文变体），`gen_rhmi.js` 据此生成文本包；`test_rhmi.js` 断言"覆盖参照集合 + 每个 locale 的 SID 集合一致且非空"（219 checks）。

> **翻译状态（如实说明）**：`en_GB`/`en_US`/`zh_CN`/`zh_TW` 是原始文案；其余 **33 个是待母语者校对的草稿**（只有三句短 UI 文案）。校对流程：改 `tools/locales.js` → `node tools/gen_rhmi.js` → `node tools/test_rhmi.js`。品牌名 `HiCar` 各语言一致、不翻译（与参照应用对 `Apps` 的处理相同）。

### 1.2 配对连接码的显示（车机端必须让用户看到它）

用户要照着车机屏上的 6 位码在手机上确认配对，所以**连接码必须画出来**。渲染器客户端只有 `pixmap()`/`pixels()`/`imageOp()`，**没有文字 API**，因此：

- [`src/pin_display.js`](../apps/hicar7_app/src/pin_display.js)：自带 3×5 点阵数字，把连接码画成**预乘 RGBA** 位图（半透明黑底 + 白色数字；预乘保证合成时白字不被压暗）。输出确定——同样的码永远得到同样的字节。
- [`src/renderer.js`](../apps/hicar7_app/src/renderer.js)：`showPin(code)` 上传 pixmap（id=2）并送像素；`frame()` 在连接码可见时**额外**叠一个 `imageOp`（居中，按帧面积收缩）；`hidePin()` 在认证成功/结束时收起。
- **连接码字符串用完即弃**：`showPin` 之后渲染器状态里只有位图尺寸，没有码（测试断言 `JSON.stringify(pin)` 里找不到它）——延续"连接码不进日志"的规则。
- 非法连接码（位数不对/非数字）**直接抛错**：宁可不出，也不显示错的码。

离线验证：`node tools/app/run-tests.js` → **118 checks**（其中 `pin_display` 与 `renderer_pin` 是新增的），`node tools/app/check-node8.js` → 0 violations（车机是 Node 8.16.2）。

> 顺带被测试逼出来的一个真问题：`renderer.js` 原先按 `./mgu_render_client.js` 找客户端，而仓库里它在 `lib/`（车机上是 OAP 构建打包后才解析得到）——新加的渲染器测试是**第一个 require 它的**，当场暴露；现在两种布局都能解析。另外测试跑器的清单自检抓到"新文件没写进 `mgu-app.json` 的 `modules`"（不写就不会被车机打包进去）。

### 1.3 状态提示（画面上的文字）

连接码之外，用户还需要知道"现在是什么状态"。渲染器同样没有文字 API，所以：
- [`src/text_display.js`](../apps/hicar7_app/src/text_display.js)：3×5 点阵覆盖 **A–Z / 0–9 / 空格与几个标点**，把一行文字画成预乘 RGBA 位图（`pin_display` 与它**共用同一张点阵表**，避免两份字体漂移）。画不出的字符**直接抛**——宁可不出，也不显示乱码。
- [`src/renderer.js`](../apps/hicar7_app/src/renderer.js)：`showStatus(text)`/`hideStatus()`，位图放在**画面下三分之一**（连接码在正中，两者不打架）；一帧最多三个 op（视频 + 连接码 + 提示）。
- [`src/app.js`](../apps/hicar7_app/src/app.js)：`refreshStatus()` 按状态取文案——`CONNECTING` / `NOT CONNECTED` / `STOPPED`，**服务没在监听时显示 `RECEIVER NOT RUNNING`**，**服务在跑、在等手机时显示 `WAITING FOR PHONE`**（靠 `status` 的 `peer`/`phase` 判断，这两点光看 `ended` 分不出来）；连接码可见或手机已连上/投影中时**不显示文字提示**。文案没变就不重传位图（这个方法会被 250 ms 定时器频繁调用）。

离线验证：`node tools/app/run-tests.js` → **184 checks**（含 `text_display` 与 `renderer_status`），Node 8 闸门 0 violations。

## 2. 与渲染器的接线（照契约实现）

就绪时（`ready` 事件带 `screen` 与 `info`）一次性完成：

| 动作 | 取值来源 | 依据 |
|---|---|---|
| 帧格式 | `info.videoNv12 ? 'nv12' : 'i420'` | caps 256 才有 NV12；老渲染器把每帧按 I420 读（`PROTOCOL.md:168-170`） |
| 模式/放置 | `layer` + 整屏矩形（偶数、≤2048） | `PROTOCOL.md:176,200-205` |
| claim | 整屏；触摸由渲染器按 claim 分流 | `PROTOCOL.md:228-239` |
| 多指 | `info.fingers`（caps 64）时才请求 | `CHANGELOG.md:32-37` |
| 控制器 | `info.controllerHold` 时只拿 `knob`+`press`，否则整拿 | `README.md:269-275` |
| 视频 | `video(1, '/dev/shm/mgu-video-hicar7')` 一次 | `PROTOCOL.md:145-163` |
| 每帧 | `frameWords(videoOp(1, 0, 0, w, h, 0))` | `PROTOCOL.md:148-152`、客户端 `frameWords` |
| 活着 | 每 250 ms 检查，≥1000 ms 没消息就 `alive()` | 渲染器 3 秒静默即当作挂起（`PROTOCOL.md:152-155`） |

**丢帧不排队**：帧策略是 `{queueMax:2, dropOldest:true, slots:3}`——服务只保留最新一帧，渲染器自己读 `slot`。

## 3. 与原生服务的协议（行分隔 JSON）

| 方向 | 报文 |
|---|---|
| 应用 → 服务（`control.sock`） | `{"op":"start"}`、`{"op":"stop"}`、`{"op":"status"}`、`{"op":"input","input":{"kind":"finger","phase":"down","id":0,"x":1.5,"y":2.5}}`、`{"op":"frameShown","seq":N}`、`{"op":"logs","max":N}` |
| 服务 → 应用（`events.sock`） | `{"ev":"pin","code":"123456"}`、`{"ev":"authenticated"}`、`{"ev":"ended","reason":"…"}`、`{"ev":"frame","seq":N,"w":W,"h":H,"format":0|1}`、`{"ev":"logs","lines":[…],"count":M,"capacity":256,"evicted":K,"truncated":T}` |

- `kind` 取 `finger`（多指，含 `phase`/`id`/`x`/`y`）或 `touch`（单指，含 `phase`/`x`/`y`）；`phase` 取 `down|move|up|cancel`。坐标**归一化 0..1**（服务侧按协商尺寸换算成像素）。
- **`{"op":"frameShown","seq":N}`**：应用每显示一帧就回执一次——服务侧据此放行下一帧（帧文件是环形缓冲，写者不能套圈，见 [`media-input-path.md`](media-input-path.md) §2.6）。
- **`cancel` 必须被服务丢弃**：它表示"抬起没看到、手指没了"，不能当成 tap 或在该位置 release（`PROTOCOL.md:138,235-236`）。
- **`{"op":"logs","max":N}` 与 `{"ev":"logs",…}`（应用问服务的内存日志环）**：`N` 是"想要几行"，
  会被服务**钳到 1..200**；不给 `N` 就用缺省 **100**。坏值**不致命**：`0` 钳到 1、超大钳到 200、
  解析不出来用缺省 100。回包字段：`lines`（**按时间顺序**的最近若干行，**每行行首带 `HH:MM:SS ` 前缀**）、
  `count`（本次给了几行）、`capacity=256`（只在**内存**里留最近 256 行，**不落盘**）、
  `evicted`（被容量挤掉的**累计**条数）、`truncated`（因单行超 **512 字节**被截断的**累计**条数）。
  单行超过 512 字节时按 **UTF-8 边界**截断，并追加 ASCII 标记 ` ...[truncated]`。
  车机屏幕上的日志浮层就用这条 op（见 [`on-car-runbook.md`](on-car-runbook.md) §7）。
- **服务侧已实现**：`src/service/app_link.{h,cpp}` 监听 `/run/hicar7-recv/{control,events}.sock`（与 `mgu-repo.json` 的 `runtimeDirectory=hicar7-recv` 对应），行处理语义与 `src/protocol.js` 的 `createDecoder` 一致（CR 去掉、空行忽略、**坏 JSON 只计数不断连接**、半行留到下一次）。**9 个 C++ 用例** + **跨语言互操作**（用应用侧真的 `protocol.js` 客户端连服务侧，见下）。事件在应用未连接时**排队**（上限可配，满了丢最旧并计数）。
- **正式模式**：`hicar7-recv --serve ...` 把编排器（nearby/auth/dmsdp/hisight）跑起来，并把事件按本表推给应用；见 [`serve.md`](serve.md)。
- **`{"op":"input"}` 已接线（离线）**：坐标按 **0..1 归一化**（相对视频画面）由应用给出，服务侧换算成手机屏幕像素（用协商出的尺寸）；`phase=cancel` **必须被服务丢弃**并回一条带原因的事件；合法输入静默转发（不打扰界面）。真机命中率与坐标原点验证仍待 M4 实测（≥90%、≤8 px）。
- **op 只能发到 `control.sock`**：服务侧只接受一条连接，且 **events 方向的入站字节会被直接丢弃**。应用此前把 op 发在 events 上（`status`/`stop`/`input` 全被静默丢掉）——现已改成**两条连接**（control 发 op、events 收 ev），并有测试锁住"op 不发到 events"。
- **`{"op":"status"}` 是权威**：回包带 `listeningPort`（控制监听端口）、`ended`、`units`/`frames`/`gaps`、`ops`。**瞬时事件（如 `listening`）可能被后连上来的应用错过**——服务只接受一条应用连接，先连上又断开的那条会把已排队事件收走；应用重连后查一次 status 即可对齐（应用侧已实现：记录 `receiverStatus`，且当服务端说 `ended` 而本端以为还连着时**对齐回 idle**，否则界面会一直显示"已连接"）。
- **`{"op":"input"}` 暂只回一条 `log`**：如实说明"回控通路待接线"，不吞输入也不假装成功。
- **跨语言互操作**：`powershell -ExecutionPolicy Bypass -File tools\app\interop-applink.ps1` → 7 checks 通过（`sent=2`、2 条 `frame` 事件字段 `1/1280/720/1`、1 条 `ended` 带 reason、应用侧 0 坏 JSON，并且**手写半行**由服务侧拼起来）。WSL 里没有 node，且 unix socket 跨不过 WSL/Windows 边界，所以服务用 `tcp:host:port` 端点（`AppLink` 支持的**开发/测试**形式，车机上仍用 unix socket）。
- **互操作当场抓到一个真 bug**：events 连接此前从不检测对端断开 → 一个死连接会一直占位，应用**重连后再也收不到事件**。已修（`drain_events`：读 0 字节即判定断开并清理）——这个 bug 在车上会表现为"应用重启后界面永远不更新"。
- 坐标系换算**待切片 6 结论**（`core/hisight` 回控编码用的是手机屏幕像素还是归一化）。

## 4. 离线验证（可重跑）

```sh
node tools/app/check-node8.js     # 车机是 Node 8.16.2：禁用语法/API 闸门
node tools/app/run-tests.js       # 单元测试 + 包清单自检
```

实测（2026-11-26，Node v24.14.0 本机）：

| 项 | 结果 |
|---|---|
| `node --check`（9 个 js） | 全部通过 |
| **Node 8 兼容闸门** | 检查 5 个随包发布的 js（含 vendored 客户端），**0 违规** |
| **单元测试 + 清单自检** | **73 checks，0 failures** |

闸门覆盖：可选链、`??`、数字分隔符、BigInt、`catch {}` 无绑定、`Object.fromEntries/hasOwn`、`matchAll/replaceAll`、`Array.flat/flatMap`、`Promise.allSettled`、`globalThis`、`structuredClone`、`Array.at`、动态 `import()`、类静态/私有字段。做法是**先剥注释与字符串**再匹配，因此注释里出现 `?.` 不会误报。

清单自检覆盖：`mgu-app.json` 的 `modules` 与磁盘上 `src/`+`lib/` 的 js **完全一致**、入口在最前、每个条目存在、`id/version` 与 `package.json` 一致、`mguHmi=["ID7"]`、`main` 指向 linker 产物 `javascript/app.js`、`rhmiData` 的应用名与入口点与包一致。

> **模块引入必须用 basename**（`require('./mgu_render_client.js')`）：OAP 链接器按 `'./'+basename` 给模块编号并解析 require——**所有模块共用一个扁平命名空间**，跟文件在 `src/` 还是 `lib/` 无关（上游把客户端放在 `lib/`，在 `src/store_drawn.js` 里就是按 `./mgu_render_client.js` 引的）。写 `../lib/...` 会让车机构建直接失败；这一点由 `tools/build/app-link-dryrun.js`（**真链接器**）守着。⚠️ 连注释里都不能出现 `require` 加引号路径——链接器是正则扫 require 字符串的，不认注释。

## 5. Vendored 渲染器客户端（来源与许可）

- **来源**：`idrive7-apps` 的 `kit/runtime/renderd.js`（**MIT**，`Copyright (c) 2026 cauliflowermossgrape`；
  该文件自己的注释把作者记作 "IterioDev"，而 remote 是 `cauliflowermossgrape/idrive7-apps`），
  经 mgu-store 的 `native/mgu-render/js/mgu_render_client.js` 继续开发（mgu-store 在自己的
  `THIRD_PARTY_NOTICES.md` 里仍把该文件列为 **MIT**）。
- **我们改过它（不是"原样复制"）**：24,085 字节，
  `sha256 = 07965fb5b28db89713e6b236ffa340eb8c94a8494e4045fcb7b4e4081d0f3968`；
  与 mgu-store 固钉版（commit `92de68e`，24,860 字节，`sha256 = 1ae7ec07…`）**逐字节不同**。
  改动清单（去掉批量写路径与几个快速分支，**不改协议**）与 4 条复核命令见
  [`../THIRD_PARTY_NOTICES.md`](../THIRD_PARTY_NOTICES.md)。
- 为什么要 vendored：应用包的 `modules` 只能 require 自己的模块、`sdk[]` 里的 oap-sdk 模块与 Node 内建模块
  （上游 mgu-store 的 `docs/PUBLISHING.md:226-228` —— 那是**上游只读参考里的文件，不随本仓库发布**，
  见 [`publishing.md`](publishing.md)）。上游 Store 应用同样把 `mgu_render_client.js` 放进 `lib/`。
  车机自带的渲染器工具会一并提供该文件，但**应用不能直接 require 别人的包**。
- 版本对齐：随渲染器升级要同步这份文件；渲染器能力（`info.*`）才是判断依据，不要用文件版本猜。

## 6. 还没做（明确清单）

> ⚠️ **本表 2026-12-10 复核**：三条早期缺口已关闭（界面、RHMI 描述、服务侧 socket）—— 逐条标在下面；
> 本文档的日期是 2026-11-26，读的时候以状态列为准 ✓。

| 缺口 | 说明 | 状态（2026-12-10 复核） |
|---|---|---|
| ~~真正的界面~~ | ~~连接页、二维码、6 位连接码显示、设置、诊断导出——现在只有生命周期骨架~~ | ✅ **已有**：连接页与状态文案（中文点阵）、二维码、6 位连接码、**长按左上角 2 秒的日志浮层**（`pin_display` / `qr_display` / `log_display` / `text_display` / `renderer`；应用套件 457 checks）✓ |
| ~~`rhmiData` 的 UI 描述生成~~ | ~~见 [`../apps/hicar7_app/README.md`](../apps/hicar7_app/README.md)：`uiDescriptions/ID7/*` 是生成物，需在 M7 用上游生成器产出~~ | ✅ **已产出**（`apps/hicar7_app/tools/gen_rhmi.js`；`test_rhmi.js` 断言 **219 checks pass**）✓ |
| ~~服务侧 socket~~ | ~~原生 `src/session/` 未实现，应用现在会退避重连（3 s）并只发 `status`~~ | ✅ **已实现**：`native .../service/app_link`（`/run/hicar7-recv/{control,events}.sock`）+ 原生 `src/session/` 编排器（`--serve` 长驻），应用侧 `protocol.js` 与它按同一契约对跑 ✓ |
| 屏上可点的"设置" | 清晰度档、连接方式切换、自动连接开关 —— 现在**没有可点的设置界面** ✓ | ⏳ 仍缺；`--video 1920 720 60` 目前只能从服务命令行给（默认 `1280 720 30` ✓） |
| 坐标换算 | 应用把触摸归一化 0..1 交给服务；原点/缩放要在实机上校准 | ⏳ 仍缺（实机项；M4 判据：命中率 ≥90%、偏差 ≤8 px） |
| i18n | 界面文案随车机语言（37 locale 的 `texts` ✓）；**服务日志浮层**是 ASCII + 中文点阵 | ⏳ 仍缺（非硬需求） |

## 7. 风险

1. **vendored 客户端与装机渲染器版本漂移** → 用 `info.*`（caps）判断能力，缺方法时降级；升级渲染器时同步这份文件并重跑 `run-tests.js`。
2. **socket 协议两边各写各的** → 本文件 §3 是唯一契约；原生侧实现时必须逐字段对齐，并加一条跨语言一致性测试（后续切片）。
3. **坐标换算错误在真机上表现为"点不准"** → 要求实机用手指点位验证（M4 判据：命中率 ≥90%、偏差 ≤8 px）；离车侧只能验证"归一化 0..1 与契约字段" ✓。
