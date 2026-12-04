# 设计文档独立复核（证伪导向）

- 复核对象：`docs/architecture-design.md` v1（评审稿，437 行）
- 复核者立场：**证伪**。凡设计文档与证据不符、把未知写成已知、或写成不可执行判据者，逐条列出。
- 证据源（唯一）：

| 代号 | 文件 | 规模 |
|---|---|---|
| P | `recon/openhc-portability.md` | 377 行 |
| M | `recon/mgu-platform.md` | 764 行（逐条 `文件:行`） |
| A | `recon/prior-art.md` | 319 行 |
| 源码 | `src/mgu-store`（只读）、`src/OpenHC` | 本文只按需引用 |

路径约定：`mgu-store/...`、`OpenHC/...` 均指 `hicar-id7/src/` 下；`recon/*.md` 指本目录。全部锚点已逐条打开核对，未凭印象。

**先说结论（详见 §5）**：**有条件通过**。文档结构与能力矩阵基本可信，但正文有 1 处内部引用错误、1 条被写进"推荐先试"的**不存在通路**（W2）、2 个被当成既有能力的内核/库依赖（TUN、OpenSSL 1.1.1+）、1 条与先例报告直接冲突的音频断言，且对 prior-art 把"原生移植"判为**不推荐**的结论全程没有回应。不修正而按 §4.2 开工，会先投入错误路线。

---

## 0. 能力矩阵逐行核对（结论：22 行等级全部一致）

设计 §3.1 的 ✅/⚠️/❓ 与 M §9（`mgu-platform.md:648-676`）逐行一致；数字类断言（OpenHC 模块表、行数、测试数、版本号、固件号）也与 P/A 一致。**等级判定本身不是问题所在**，问题集中在正文把"未知"改写成"已定"、以及证据列的遗漏。

需要修正口径的 4 行：

| 设计行 | 等级 | 问题 | 证据 |
|---|---|---|---|
| 服务包 x86-64 ≤16 MiB | ✅ 一致 | "≤16 MiB"在 `mgu-store/deploy/README.md:502-511` 只明文约束**IterioDev App Manager service package**；设计选的是 `mgu-repo.json` `tools[]` + `component.json` 的 tool kit，报告没有给出该形态的明文体积上限（`mgu-platform.md:225-226`）。应对准所选形态。 | `mgu-platform.md:225-226`、`:669` |
| 全屏视频 / 自建 ivi 图层 | ✅ 一致 | 缺三条硬限制：`yield_surfaces` 可见时 layer app 自动隐藏；HMI 弹窗/语音助手抢走 touch 与 controller；**画面在场时 stop/restart 渲染器可能重启车机**。 | `mgu-platform.md:271-276`（`CAR-TEST.md:231-233`） |
| 视频通道（收已解码帧） | ✅ 一致 | 缺文件属主规则与容量上限：只接受 app uid/root/`nobody` 的普通文件；单 app 12 MiB、全部 32 MiB、单帧 ≤2048×2048、最多 4 槽。 | `mgu-platform.md:296-300`（`mgu-render/CHANGELOG.md:137`） |
| 音频输出/焦点/麦克风 | ❓ 等级对 | **"全库零证据"只在 mgu-store 仓库内成立**；先例报告有 PulseAudio 存在的证据（见 F5）。 | `mgu-platform.md:346-370` vs `prior-art.md:109,115,130` |

---

## 1. 事实错误清单

> 排序：先说"未知被写成已知"，再说引用/口径错误。每条给 文档位置 → 证据锚点 → 正确表述。

### F1【严重 · 内部引用错误】§1.2 第 7 条把合规风险指到 R3

- 文档：§1.2 硬约束 7"不重做华为私有协议的合规判断：**见 §7 R3**，需专业判断"。
- 证据：§7 的 R3 是"**H.264 硬解接口不明**"；合规/许可是 **R11**（`docs/architecture-design.md:372` vs `:380`）。P 的合规章节是 R3（`openhc-portability.md:333-345`），设计把 P 的编号误搬到自己的风险表。
- 正确：改为"见 §7 **R11**（许可与合规），合规边界见 `openhc-portability.md:333-345`"。

### F2【严重 · 把不存在的通路写成"推荐先试"】§4.2 W2"手机开热点、车机做 station"

- 文档：§4.2 子路线表把 **W2 标为"推荐先试"**，注释称"OpenHC 支持三种无线方式……**也支持'手机开着热点'的场景**；把手机当 AP、车机当 station，正好落在 MGU 已实证的 station 能力上"（`docs/architecture-design.md:195-202`）。
- 证据（OpenHC 源码）：
  - `WifiMode` 只有两个值：`HOTSPOT`（"车机开热点……手机当普通终端加入"）、`DIRECT`（"车机建 WiFi 直连组、**自己当组主**，手机作为组成员加入"）——`OpenHC/core/nearby/.../WifiConnectionInfo.kt:7-13`。
  - 车机发给手机的连接串语义："手机据此**加入车机的网络**、再连车机的 TCP 端口"；字段是 `phoneIp`/`ssid`/`passphrase`/`carIp`（`hicarApIp`）——同文件 `:16-32`。**方向由协议定死：车机是 AP/组主。**
  - 三种"无线方式"（车机开热点 / 5 GHz 直连 / 车机自带热点）全部是车机提供网络、手机加入；手机热点在 OpenHC 里是被**关掉**的对象——`OpenHC/app/src/main/res/values/strings_wireless_network.xml:11-21,30,33`。
  - "车机连着手机热点"仅出现在直连组的**选频对齐**（`OpenHC/platform/.../DirectGroupRulesTest.kt:19-20`）与重连提示（`OpenHC/app/src/debug/.../ReconnectNowActivity.kt:46`），不是数据面模式。
- 正确表述：**W2 不是 OpenHC 已有模式**。MGU 的 station 能力（`mgu-uplink/README.md:99-163`，M `:654`）只证明车机能连外部 AP，不证明华为手机端接受"车机主动接入、再反向连车机 TCP"这一拓扑——而手机侧是我们改不了的。同时 A 的结论恰好相反："HiCar 无线要求'车机当 AP/建直连组'"（`prior-art.md:97-98,206`）。W2 至多是"需要新协议行为、且要先验手机端接受性"的候选，**不能标"推荐先试"**。

### F3【严重 · 未知写成已知】§4.3 步骤④ `/dev/net/tun`，§4.1 有线通路当定案

- 文档：§4.3"IP 包经 TUN 交给内核 TCP 栈（C++ 用 **/dev/net/tun** + 路由）"；§4.1 图把 `link/` 写成"有线 USB(NCM/NTB16)+TUN"。
- 证据：mgu-store 全库对 `/dev/net/tun` 的唯一命中是 **USB gadget 测试 VM**（`mgu-store/native/mgu-uplink/gadget_test.go:348,359`），产品代码零命中；M §11 A–G 的探测命令里**没有 TUN 项**；P 把"拿不到 USB gadget/NCM 与 **TUN**"列为最大阻塞（`openhc-portability.md:21`）。
- 正确：TUN/等价内核设施在 MGU 上 **unknown**，且是有线路线的物理前提之一。必须先探测（见 §4 的 M0 补项）。

### F4【严重 · 未知写成已知】§4.5 依赖 "OpenSSL 1.1.1+"，§1.2#1 声称"链接车机上已有的库"

- 文档：§4.5 依赖列"**OpenSSL 1.1.1+**（含 X25519/Ed25519/AES-GCM/CTR/HKDF）"；§1.2#1"原生工具链接车机上已有的库"。
- 证据：三份报告对车机上 libssl/libcrypto 的**存在与版本零证据**；M §11 没有 openssl/libssl 探测。P 说的"OpenSSL 全覆盖"是**目标构建环境**的选择（`openhc-portability.md:228`），不是车机既有库的事实。X25519/Ed25519 是 OpenSSL 1.1.1 才有的原语，若车机是 1.0.2/1.1.0，§4.5 的密码学方案与"动态链接既有库"同时不成立。
- 正确：把 libssl/libcrypto 的存在与版本列为**待测依赖**；M0 增探测；并给出失败分支（自带 libcrypto/改用 libsodium/纯实现，同时重核 16 MiB 与 glibc 2.27）。

### F5【严重 · 断言被先例报告直接否证】"音频全链路零证据"

- 文档：§0"②**音频全链路**（输出/焦点/麦克风，零证据）"；§3.1"音频输出/焦点/麦克风 ❓ **全库零证据**｜无 ALSA/Pulse/`/dev/snd`/DiPlay 命中"；§3.2#3 亦称音频注入"没有任何仓库内证据"。
- 证据：A 有直接证据——系统音频栈是 **PulseAudio**（`/usr/bin/pulseaudio --system`，uid 1002，`idrive7-system-monitor/apps/sys_monitor/sample.js:27` → `prior-art.md:109`）；A 才把**注入/混音**判为无证据（`:115`、`:130`）；A §7.5 已给出探测方法 `pactl list short sinks`（`:302`）。
- 正确：**系统栈 = PulseAudio（有证据）；第三方注入/焦点 = UNKNOWN（无证据）**。§4.7 的候选排序应把"既有 PulseAudio sink"提到 ALSA 直写之前，并把 `pactl` 探测并入 M0（设计 §9 只说跑 M §11 A–G，漏了 A §7 的检查项）。

### F6【中 · 把理论帧量当成"已验证上限"】§4.6 媒体预算表

- 文档："shm 写带宽 ≈93 MB/s ≈41 MB/s；**仪表已验证上限仅 ≈23 MB/s**、共享天花板 ≈11.5 MB/s"。
- 证据：A 原文——仪表链路"整体约 11.5 MB/s"、cluster-render 统一上传预算上限 **5500 KB/s**（拥塞降到 2000）、**8000 KB/s 会让仪表闪黑**（`prior-art.md:160-165`）；"1088×480 在 30 fps 下约 23 MB/s"是**该分辨率的理论帧量**，与"已验证上限"并列在同一句里（`:170`）。设计把两个不同量（单槽预算 5.5 MB/s vs 链路 11.5 MB/s）与理论帧量混为一谈。
- 正确：仪表路径**已验证预算 = 5500 KB/s（≈5.5 MB/s）**，>8 MB/s 丢场景；中控视频通道的可用吞吐**未验证**（A 称其为"最大未知"，`:254,318`）。

### F7【中 · 上下行混写】§2.3 音频 PT

- 文档："音频：PCM PT=0 / AAC PT=96，AAC 每包 1024 采样"。
- 证据：P §3.3——**下行 RTP PT 未固定声明**，按 SSRC 分路（低 16 位 = 1000+路号，高 16 位 = 安卓 `USAGE_*`，`core/dmsdp/README.md:33`）；PCM PT=0 / AAC PT=96 是**上行（麦克风）**取值（`:119-123`）。
- 正确：下行靠 SSRC 分路、PT 不固定；上行 PCM PT=0、AAC PT=96。§4.7 的音乐/导航播报是**下行**，实现方式不同。

### F8【中 · 精度】§2.3 "3072 位 MODP SPEKE"

- 证据：P §3.1 原文"MODP DH **3072/2048**（RFC 3526）+ `BigInteger.modPow`"，`AuthCrypto.kt:84-148`（`openhc-portability.md:163`）。
- 正确：3072/2048 两档。

### F9【中 · "唯一"是夸大】§3.2 #1 "原生 root 服务 + OAP JS 应用壳是唯一被验证的第三方部署形态"

- 证据：A §2 列出多条已上车形态——纯 OAP app（System Monitor、Redline/HUD claim）、"Node 8 + 预编译二进制"（Screen share：`User=os_7011` + `mgu_wayland`/`video` 组 + CAP_NET_ADMIN；Overlays/Tailscale）（`prior-art.md:136-146`）。
- 正确：**原生件只能作为 tool 安装，app 的 JS 不能装原生程序**（`mgu-store/docs/PUBLISHING.md:47-51`）；"原生服务 + 应用壳"是本设计的**选择**，不是唯一被验证形态。

### F10【中 · 把两件自动发生的事写成二选一】§1.2#4 崩溃保护

- 文档："新服务要么进崩溃名单，要么被自动加 `LimitCORE=1` 保护"。
- 证据：工具 ship 的**每个可执行 ELF 按文件名自动进名单**（`mgu-store/deploy/README.md:536-538`）；**每个服务自动** `LimitCORE=1` + 启动限速（`:550-553`）。真正要守的规是：**可执行文件名不能与车机自带程序重名**（`sh`/`wpa_supplicant`/`dbus-send`，"give the program a name of its own"，`:544-546`）；名单**下次启动**才生效；服务 20 次/10 分钟失败后保持 failed 到下次启动或重装（`:550-553`）。
- 正确：按上述改写，并把"二进制命名"写成硬约束。

### F11【中 · 打包字段位置错误】§4.10 "`component.json`（`units`/`service`：`exec`…）"

- 证据：`service`/`preload` **不在 `component.json`**，写在源仓库 `mgu-repo.json` 的 `tools[]` 条目里，由车上 updater 合成 tool kit + systemd 单元（`mgu-platform.md:140-160`；`mgu-store/docs/PUBLISHING.md:294-308`）；mgu-store 内所有 `component.json` 检索 `"service"`/`"preload"` **零命中**。
- 正确：`component.json` 管身份/`files`/`units`/`enable`/`restart`/`recmgr`/`dropins`/`activate`/`deactivate`/`mguHmi`/`mguProvides`；`service`（exec/args/user/groups/environment/wantedBy）写在 `mgu-repo.json`。

### F12【中 · 无依据的"D 随包卸载"】§4.9 `/var/opt/hicar/` 注释"工具自己的目录，随包卸载"

- 证据：`mgu-store/deploy/README.md:391` 只说明 `files[]` 装到 `/var/opt/<id>/versions/<version>/`、`current` 指向在用版本；移除时 `pruneCreatedDirs` **只删部署工具自己创建且已空**的目录（`mgu-store/deploy/unit/mgu-deploy.js:392-410`），非空数据目录不会被删。清理外部状态的正式机制是 `activate`/`deactivate` 钩子（`deploy/README.md:414-438`），而设计全文未使用也未提及它们。
- 正确：显式声明每个文件的更新/回滚/卸载去留；若 `trust.json`（免码回连）随包删除，重装必须重新配对——这要写进用户文档，并需要用 `deactivate` 表达。

### F13【中 · 无证据】§2.4 "LinkeZhang 分支的对应版本包（签名不同，需卸载重装）"

- 证据：A 只记录该分支"含安卓 4.1–9 老车机专用版，**仅作兼容性参考**"（`prior-art.md:191`）。三份报告均无签名、装卸、以及"该包内含 identity.json"的证据。
- 正确：标为未知/待确认，不作为 identity 获取路径之一。

### F14【轻 · 内部不一致】§0"三个空白" vs §3.2#3"四件事"

- §0 的三空白＝蓝牙/音频/硬解；§3.2#3 的四件＝视频吞吐/音频/蓝牙/Wi-Fi AP-P2P。两者都漏掉 A 判定的**最大未知**（1080p 视频通道帧率/CPU，`prior-art.md:254,318`）。M §10 的排序是"音频 > 硬解 > SWC > 蓝牙 > Wi-Fi AP/P2P"（`mgu-platform.md:680-691`）。
- 正确：统一措辞为"四个平台空白（音频/硬解/蓝牙/Wi-Fi AP-P2P）+ 视频通道吞吐未证"，与 M §10、A §8.5 对齐。

### F15【轻 · 判据夸大】§5 M1"与 OpenHC **641 测试**生成的逐字节向量 100% 一致"

- 证据：641 个 `@Test` 里只有三份向量是逐字节契约：`accessory-vectors.json`、`hisight-vectors.json`、`session-vectors.json`（`openhc-portability.md:16,234-238`）；P 明确未声称"测试全部通过"（`:377`）。
- 正确：三份向量语料逐字节一致 + 等价测试套件全绿（并写明向量由 Kotlin 侧哪个命令生成）。

### F16【轻 · 低估既有证据】§0/§3.1 "只知'存在写 NV12 的硬解器'"

- 证据：A 有真车抓包证据——CarPlay 解码用 **Intel Media SDK / VAAPI**，设备节点 `/dev/dri/renderD128`（`prior-art.md:49-50`）；A 的共存表直接判"MSDK/VAAPI 硬解：**可以复用**"（`:123`）；mgu-render 0.6.24 的 NV12 说明本身也指向硬解器（`mgu-render/CHANGELOG.md:13-18`）。
- 正确：**硬解路径有真车先例**；未知的是 MGU 上 libmfx/libva 的可用性、版本与独占。§6 R3 的"软解兜底"应补 A §2 的现成先例：`iteriodev-drplay` 预编译（**ffmpeg + openh264**）写 `/dev/shm/mgu-video-drplay` 并经 mgu-render 上屏（`prior-art.md:142`）。

### F17【轻 · 漏硬限制】§4.6 媒体预算表缺 shm 通道的容量/槽位上限

- 证据：`mgu-render/CHANGELOG.md:137`（视频从 0.4.0 起：I420、≤2048×2048、最多 4 槽、单 app 12 MiB / 全部 32 MiB、路径必须 `/dev/shm/mgu-video-<name>` 普通文件且属主为 app uid/root/`nobody`）。
- 正确：写进预算表；1920×1080 NV12 双缓冲 6.2 MiB 尚在限内，但任何多缓冲/多流方案会撞 12 MiB。

### F18【轻 · 漏风险】§4.11/R12 未含渲染器相关的三条限制

- `yield_surfaces`（倒车影像/视频面）可见时 layer app 自动隐藏；HMI 弹窗/语音助手抢走 touch 与 controller；**app 画面在场时 stop/restart 渲染器可能直接重启车机**（`mgu-platform.md:271-276`）。R12 只说"升级 renderer"，未提升级/重启的操作约束与 mgu-render 自身 `check` 失败自动回退（`mgu-render/CHANGELOG.md:99`）。

### F19【轻 · 锚点/口径】§1.2#5 的 16 MiB 与 glibc 2.27

- 16 MiB 有锚点但只对 service package 明文（见 §0 表）；**glibc 2.27 无锚点**。
- 可补锚点：`prior-art.md:138`（mgu-render 用 Ubuntu 18.04 / glibc 2.27 容器构建）、`prior-art.md:192`（HelloCar glibc 2.36 与 MGU 2.27 不符）。

### F20【轻】§5 M0"约 30 分钟"无依据（报告未给用时估计）。

### F21【轻 · 可复现性】§5 M2"半实机（PC + 真机）"

- 证据：desktop 的 USB 拉起（发 carInfo、配网卡 IP）**不在程序内**，是外部脚本；需要真手机 + 一条能配 IP 的 USB 网卡；音频/麦克风未接（`openhc-portability.md:253-260,264-266`）。设计未写明这一点，M2 按现判据无法被他人复现。

### F22【轻】§4.5 C++ 边界草案 `Listen{id,ch,host,port,acceptId}` 漏 `requireLocalHost: String?`（`openhc-portability.md:76`）。

### F23【轻 · 估算】§8 工作量

- §0 引用 P 的 C/C++ ≈180–280（`openhc-portability.md:290`），但 §8 表内逐项相加只有 **≈165–280**（低端低于 180），且未写明 P 的估算前提"1 名已熟悉该协议栈的工程师、含对照测试"（`:272`），也漏了混合形态的"管道协议定义与联调 10–15"（`:289`）。§8 表头写了"（粗估）"——**估算属性有标明**，但缺前提与区间口径，不能直接用于排期。

---

## 2. 架构选择与证据的冲突

### C1（最重要）方案 A = prior-art 判为"不推荐"的通路 5；设计全程未回应

- 文档：§6 把"**A 车机原生双组件**"列为主推，方案 B（伴随设备）列为"技术兜底首选"。
- 证据：A §6 **通路 5（不推荐）＝"原生移植 HelloCar/OpenHC 到 MGU"**，理由"glibc 2.27 vs 2.36、NetworkManager 缺失、OpenSSL 版本、蓝牙/电台互斥、零先例"（`prior-art.md:278-280`）；A §8.4 更直接："**MGU 自身无法承担 HiCar 协议**（电台/USB 与 CarPlay 互斥、NetworkManager 缺失、零先例）；最稳的是**通路 6：伴随设备**负责无线/蓝牙/认证，MGU 只做收流-解码-上屏"（`:316-317`）。
- 问题：设计一处也没有引用这条结论，也没说明为什么反其道而行。（任务里说的"§5"在文档中实际是 **§6 通路 5**；A 的 §5 是 ID7/ID8 差异表。）
- 公允之处：通路 5 的理由中，**glibc 2.36 与 NetworkManager 是 HelloCar（Rust/Linux 二进制）特有**（`prior-art.md:192,280`），对 OpenHC（Kotlin/JVM，"core 严格无 `android.*`"，P §4.1）确实不适用；OpenHC 的无线/媒体依赖 Android API，本来就要重写（P §1.2）。**所以设计可以合理地反对通路 5 的结论——但必须把这条论证写出来**，并逐条处理"蓝牙/电台互斥""零先例""OpenSSL 版本"。
- 最低要求：加一节"与 prior-art 结论的差异说明"，否则评审者无法判断这是深思后的取舍还是漏读。

### C2 W2 被写成已定优先路线（见 F2）

"手机开热点、车机做 station"在 OpenHC 协议方向上是**反的**（车机必须把网络交给手机加入，`OpenHC/core/nearby/.../WifiConnectionInfo.kt:7-32`）；A 的结论也相反（`prior-art.md:97-98,206`）。把 W2 放在"推荐先试"，是把"车机有 station 能力（平台层）"误推为"协议支持该拓扑（协议层）"。

### C3 "有线更该先做/有线是最快接通协议的载体"是设计判断，不是证据结论

- 文档：§0"从证据看**是的**"；§4.3"有线链路最短、协议侧无需蓝牙，且 MGU 的 USB host 访问已实证"。
- 证据实际说的是：USB host 在 root 工具层可行，但**哪些设备已被占用需实测**（`mgu-platform.md:448-450`、`:652`）；USB 口与 CarPlay/AA **互斥或需抢占**（`prior-art.md:79-84`、`:127`）；desktop 的 USB 拉起不在程序内（`openhc-portability.md:253-260`）。报告没有任何"有线优先"的排序。
- 正确：标为设计判断，并给出选择判据（例如"若 M0 发现空闲 USB 口且 TUN 可用，则有线先行"）。

### C4 MSDK/VAAPI 在 §4.1/§4.6 被画成定案管线，与 §3.1 的 ⚠️ 与 F16 自相矛盾

图上应标"待 M0 证实"，并列出备选（软解先例 `iteriodev-drplay`）。

### C5 与 prior-art **同向**的部分（应保留）

上屏通路选 **mgu-render 视频通道 + claim/grab**，与 A §8.1 推荐的通路 1 完全一致（`prior-art.md:241-259,311-313`）；否决"复用 carplay 主屏管线"（A 通路 4）与"仪表全屏"（A 通路 2 的 5500 KB/s 预算）也一致（`:273-276,261-266`）。方案 B 与 A 通路 6 一致（`:282-286`）。**设计的问题不是方向全错，而是主推优先级与 A §8.4 相反且未说明。**

---

## 3. 遗漏的关键约束（对照 `mgu-store` 的 AGENTS.md / PUBLISHING.md / deploy/README.md）

| 约束 | 设计状态 | 证据与需补内容 |
|---|---|---|
| 任意顺序更新测试 | **已覆盖**（§4.10、M7） | 但缺执行细节：必须**从已发布版本出发**、用 `MGU_RELEASE_LABELS=off node release/release.js stamp` + `MGU_PUBLISH=dir:<folder> node release/release.js publish` 出目录当 U 盘、**只更新被改组件**、每个被改组件重复一次；且 `deploy/hu install` **不能**用来测顺序（`AGENTS.md:33-44`）。 |
| id 冲突与 `<id>2` | **部分** | 缺：同 id 已被别的源装过时，**只有车机自行构建的**才能装成 `<id>2/<id>3`（id 从构建参数 `{id}` 与 manifest 取），**release/catalog/index 包同 id 直接装不了**（`PUBLISHING.md:28-35`）。这与 §4.10"可由车机构建或发布 `.tgz`"直接相关：若选发布 tgz 且 id 撞车，安装会失败而不是改名。 |
| app 不能安装原生程序 | **已覆盖**（§1.2#1、§3.2#1） | `PUBLISHING.md:47-51`。 |
| 16 MiB / glibc 2.27 | **已覆盖，口径需修** | 16 MiB 只对 service package 明文（`deploy/README.md:502-511`；`mgu-platform.md:225-226`）；glibc 2.27 需补锚点（F19）。 |
| Node 8.16.2 语法限制 | **已覆盖**（§1.2#6） | 补两条：更老的 2019 固件只有 **8.9.4**，`Atomics`/`module.builtinModules` 都没有（`mgu-platform.md:39-48`）；应用"`build:"unit"` 是在**车机上非特权 uid、无网络、10 分钟、200 MB** 的沙箱里跑（`PUBLISHING.md:237-246`）——设计未提这条预算。 |
| safe mode 与崩溃重启 | **已覆盖，口径需修** | 见 F10；另补：iDrive 7 上装 app 会 **bounce app manager**，其 supervisor 在**连续第三次崩溃时清空所有 app 及其数据**（`deploy/README.md:630-638`）；渲染器在场时重启渲染器可能重启车机（F18）。 |
| recmgr 名单 | **已覆盖**（§4.11） | 每个 service/socket 单元**自动**在名单里，`recmgr` 只加额外名字（`deploy/README.md:395`）；`oapcontroller` 永不停止/重启（`:411-412`）。 |
| 卸载回滚 | **缺** | 里程碑名含"卸载回滚"，但出口判据里没有回滚项。缺：有组件 `requires` 时**卸载被拒**（`:296`）；**只升版本**、同版本视为已装、降级被拒（用 rollback）（`:499-500`）；`rollback` 只把 **tool** 切到另一保留版本（`:348`）；`deactivate` 必须能在"已是 stock"时成功（`:430`）。 |
| donor / oap-sdk 生成 | **已覆盖**（§1.2#1、§4.10） | 补：**仓库不得提交构建产物 `javascript/app.js`**（`AGENTS.md:8-9`）；`sdk` 目录注入与 `{id}/{version}/{dir}` 展开（`PUBLISHING.md:248-269`）。 |
| mguHmi 判定 | **部分** | 缺"未写 `mguHmi` 时按 rhmiData 的 `uiDescriptions[]` 推断；包只对另一种 HMI 有 UI 时安装被拒"（`PUBLISHING.md:36-46`）。 |
| 离线 USB 路径 | **缺** | 设计只提"在 Store 里加源+点安装"，没有离线路：`node deploy/mgu-install.js usb-repo <stick> github:<owner>/<repo>`（`deploy/README.md:184-205`、`PUBLISHING.md:351-356`）；车机把 `/media/<label>` 当 `usb:<label>` 源读 `catalog.json`/`mgu-repo.json`（`mgu-platform.md:565-567`）；分支通道要先在 Store 里加 GitHub 源并选 `Branches → <branch>`（`PUBLISHING.md:194-206`）。 |
| identity.json 与"一切上车动作走 Store"的冲突 | **未声明为例外** | §4.9 让"车主/安装者"提供 `identity.json`（USB 导入），而 `AGENTS.md:10-11` 要求"绝不给车主 SSH/手工放文件"。这是唯一无法走 Store 的秘密文件，必须显式写成已知例外并规定在应用内完成导入（否则 §1.2#2 的硬约束自相矛盾）。 |
| 固件升级后的恢复 | **缺** | 固件升级保留 `/var/opt` 但丢掉 `/etc` 与全部单元，需要 `first-install` 或 `setup <id> --yes` 重新 setup（`deploy/README.md:618-628`）。M7"重启后仍可用"不覆盖这一情形。 |

---

## 4. 不可执行的里程碑出口判据

> 判据原则：给出**阈值 + 测量方法 + 命令/工具**。以下改写所引命令来自 M §11（`mgu-platform.md:695-757`）、A §7（`prior-art.md:290-305`）、`deploy/README.md`。

### M0（目前："每项得到 yes/no/unknown"）

问题：**unknown 不构成决策**；且命令集漏掉本设计最吃紧的 5 项依赖（TUN、libssl、libmfx/libva、渲染器 caps、音频 sink）。设计 §9 说 M0 = M §11 A–G，但 A §7 的实机确认点（渲染器 caps bit 16/256、`pactl`、ivi-probe、ENET）没有并进来。

改写成"参数名 → 命令 → 判定"：

| 项 | 命令（只读为主） | 判定阈值 |
|---|---|---|
| 蓝牙栈 | `ls /sys/class/bluetooth; ps -ef \| grep -iE 'bluetooth\|bccmd\|hciattach'; ls /usr/bin /usr/lib \| grep -iE 'bluez\|btattach'`（M §5.3） | 有用户态 BlueZ 工具 **且** `/sys/class/bluetooth` 非空 **且** HCI 无他人持有 = 通过；否则 W3（USB BT dongle 的 `btusb` 亦需探测） |
| 音频 | `pactl list short sinks`（A §7.5）＋ `ls -l /dev/snd`（M §4） | 存在 ≥1 个可写 sink，且向其播 1 kHz 正弦 10 s 不被抢占 = 通过 |
| 硬解 | `ls -l /dev/dri/renderD128 /dev/video*; ldconfig -p \| grep -E 'libmfx\|libva'`（M §3.3） | renderD128 可打开 **且** libmfx 或 libva 可 dlopen **且** 解出 1 帧 1080p = 通过 |
| TUN | `ls -l /dev/net/tun; grep -i '^tun' /proc/modules`（**需一次建 tun0 的写操作才能定论**，M 无此探针） | 能 open + `TUNSETIFF` 成功 = 有线数据面可做 |
| 渲染器能力位 | 连 `/run/mgu-render/render.sock` 读 `X_READY` caps（bit 16 video / bit 256 NV12，A §7.2、`CHANGELOG.md:13-18`） | bit 16 必须为 1；bit 256 为 0 时 NV12→I420 转换的 CPU 代价必须实测 |
| Wi-Fi AP/P2P | `iw dev; systemctl status hostapd connman; cat /run/mgu-uplink/status.json`（M §9 探针列） | 能自建 AP/组且不打断无线 CarPlay；否则 W1 出局（A §1.5 预计"不能"） |
| W2 前置（新增） | 需华为手机端接受"车机接入手机热点"的验证方案——**当前无任何命令或依据** | 没有可执行验证方法前，W2 不得进 M5 |

### M1

- 现判据"与 641 测试生成的逐字节向量 100% 一致"不可执行（对象不存在）。
- 改为：**三份向量**（`accessory-vectors.json` / `hisight-vectors.json` / `session-vectors.json`，`openhc-portability.md:234-238`）逐字节 100% 一致；等价测试套件全绿；对照命令与差异清单归档；向量生成方式写明（注入确定性随机序列，P `:136`）。

### M2（"PC + 真机"）

- 补前置与判据：固定**一台**手机型号+系统版本（P 的验证环境是比亚迪车机 + 纯血鸿蒙，`openhc-portability.md:337`）；外部 USB 拉起脚本需自备（`:253-260`）；首次配对码 → 免码回连各 3/3 成功，日志出现 `DeviceSessionReady`（`core/session/README.md:173`）。

### M3（目前："落盘可解出；720p30 连续播放 ≥10 分钟无累积延迟"）

问题："无累积延迟"**无阈值、无测量方法、无工具**；10 分钟无依据；"可被解码器正常解出"未指定解码器与命令。

改写（择一或并用）：

- 码流：`ffmpeg -v error -i out.h264 -f null -` **退出码 0 且 stderr 无 error**；首帧可解 ≤1 s；关键帧间隔 ≤2 s（协议 GOP 约 2 s，P `:178`）。
- 延迟（有相机/录屏）：手机端画面嵌入时间码（不改协议），每 60 s 采样一次车机屏，10 分钟内 **|漂移| ≤200 ms、增长 ≤20 ms/min**。
- 延迟（无相机）：用设计自带的 `pts90k`/`gapBefore` 日志统计——解码队列深度 ≤2 帧且不随时间增长、丢帧 <0.5%/min；同时采 `top -bn1` CPU 与 `/sys/class/thermal/thermal_zone*/temp`，10 分钟内**不得单调上升**；渲染器每秒帧数用 `/run/mgu-render/stats-log`（`mgu-render/CHANGELOG.md:128`）。
- 帧率：720p30 实测 ≥27 fps。

### M4

改为可数清单：单指 9 点点击各 10/10 生效；四方向滑动各 5/5；双指缩放**明确记为不支持**；旋钮左/右/按下各 10/10，抓不到的部分逐项列出（0.6.22 的 partial grab，`mgu-render/CHANGELOG.md:25-30`）。工具：车机屏录屏 + 手机端日志。

### M5

"扫码一次→上车免码自动连接并出画面" 改为：首次扫码 1 次完成配对；之后 **10 次上车 ≥9 次在 ≤20 s 内自动连上并出画面**，无需人工操作；失败必须能从日志区分"没连上/无画面/黑屏"。W2 若保留，另加"手机端接受车机作 station"的独立前置判据（当前无方法 → 不得作为 M5 默认路线）。

### M6（"分路可辨""焦点被抢时行为正确"）

- 判定：同时播音乐并触发导航播报，**两者都可听见且互不打断**；车机语音助手/弹窗抢焦点时，HiCar 音频 ≤500 ms 内暂停、焦点归还后 ≤2 s 恢复（或按产品定义明确记为"暂停不恢复"）；麦克风：手机端录到 ≥−40 dBFS 语音 3 s。
- 工具：外部录音设备/手机录音 + 车机音量状态；前置是 M0 的 sink 判定。

### M7（"能装、能更新、能卸载；重启后仍可用；无残留"）

"无残留"不可测，须先定义残留集合与命令：

- 安装前后各跑一次 `node /var/opt/mgu-deploy/mgu-deploy.js status --read-only --json` 并 diff（M §11 A）。
- `ls -l /etc/systemd/system | grep hicar7`、`grep -n hicar7 /etc/recmgr-restartlist.conf`、`nft list ruleset | grep -n mgu-video`、`ls -l /dev/shm/mgu-video-hicar*`、`ls /var/opt/public/oap/oap_*/data/apps/ | grep hicar7` 全部为空。
- **回滚判据（现缺）**：`deploy/hu rollback <id> --yes` 后旧版本在跑且 `status --read-only --json` 显示旧版本（`mgu-deploy` `:216-217,348`）；有 `requires` 的依赖关系下卸载被拒的行为也需验证（`:296`）。
- **固件升级判据（现缺）**：模拟 `/etc` 丢失后 `setup <id> --yes` 恢复可用（`:618-628`）。

---

## 5. 结论

**有条件通过**——不建议驳回，也不建议直接在 §4.2/§4.3 上开工。

理由：文档的**上屏通路方向与 A 推荐的通路 1 一致**，能力矩阵 22 行等级无一处与 M 冲突，版本身份/模块规模/测试规模等数字均可核对，风险登记表 R1–R12 已覆盖多数未知，并自觉把 M0 设为决策门。但它同时存在**把未证实通路写成推荐路线（W2）**、**把 TUN 与 OpenSSL 1.1.1+ 当既有能力**、**音频断言被先例报告否证**、**主推路线与 A §8.4 相反且未回应**这四类实质问题，以及一批可直接误导实施的打包/卸载/更新约束遗漏与不可测判据。这些都是文档级可修的，但必须在实施前修完。

### 必须先补的修正项（按严重度）

**P0（不修则不应开工）**

1. **重写 §4.2**：删除"OpenHC 支持手机开热点/车机做 station"的表述与 W2 的"推荐先试"；改为"W1/W3/W4 为现有可实施候选，W2 是需新协议行为且要先验手机端接受性的候选"（证据：`OpenHC/core/nearby/.../WifiConnectionInfo.kt:7-32`、`strings_wireless_network.xml:11-21,30,33`、`prior-art.md:97-98,206`）。
2. **§4.3/§4.5 的 TUN 与 OpenSSL 1.1.1+ 标为未知依赖**，并把 TUN、libssl/libcrypto、libmfx/libva、renderer caps、`pactl` sink 五项并入 M0（证据：`mgu-store/native/mgu-uplink/gadget_test.go:348,359`、`mgu-platform.md:695-757`、`prior-art.md:290-305`）。
3. **修正音频表述**：系统栈 = PulseAudio（`prior-art.md:109`），第三方注入/焦点 = UNKNOWN（`:115,130`）；§4.7 候选按"sink 优先"重排。
4. **补"与 prior-art 结论的差异说明"**：正面处理通路 5"不推荐"与 §8.4"最稳是伴随设备"（`prior-art.md:278-280,316-317`），说明 glibc 2.36/NetworkManager 是 HelloCar 特有、对 OpenHC 不适用，并给出仍选方案 A 的理由；否则把方案 B 提为主推。**若不能论证，就不应以 A 为主推。**
5. **修正 §4.10 打包与 §4.9 数据去留**：`service` 移到 `mgu-repo.json` `tools[]`；补 id/`<id>2` 规则、离线 USB 源、卸载前提与回滚、固件升级后 setup、`identity.json` 作为 Store 例外的显式声明（证据：`mgu-platform.md:140-160`、`PUBLISHING.md:28-35,47-51,351-356`、`deploy/README.md:296,348,618-628`、`AGENTS.md:10-11`）。
6. **重写 M1/M3/M6/M7 出口判据**为 §4 的阈值+命令版本，特别是"无累积延迟"与"无残留"。

**P1（实施前修）**

7. F1 引用改为 §7 R11；F6 带宽数字按 5500 KB/s / 11.5 MB/s / 理论 23 MB/s 分开写；F7 区分上下行 PT；F9 删"唯一"；F10 按自动崩溃名单 + LimitCORE + 命名规则改写；F11 见 P0-5；F12 明确 `trust.json` 去留；F13 标未知；F15 改判据；F16 补硬解真车先例与 ffmpeg+openh264 软解先例；F17 补 12/32 MiB 与 2048×2048；F19 补锚点；F23 补估算前提并统一 165–280 与 180–280。

**可作为实施依据的边界**：修完 P0 后，M0 只读探测、M1 纯离车、以及"mgu-render 视频通道 + claim/grab"的上屏设计可以照做；§4.2/§4.3 的无线与有线数据面在 M0 出结论前不得写进排期。
