# 在 BMW iDrive 7 (MGU) 上移植 HiCar 车机端 —— 可行性与架构设计

- 版本：**v2（已按独立复核修订；复核记录见 [`../recon/design-review.md`](../recon/design-review.md)）**
- 日期：2026-11-26（**2026-12-10 复核更新**：文中"实机基线/待探测/版本建议"几处已按真车实测更正，见各行的更正标注）
- 目标平台：BMW MGU，iDrive 7（`mguHmi: ["ID7"]`），实机基线 firmware `P18_23w40.4-1-4`，已装 **mgu-deploy 0.8.36 / mgu-render 0.6.26**（本文档起草时记的是 0.8.3 / 0.6.12，属**起草时**的快照 ✓ —— 真车实测见 [`handoff.md`](handoff.md) §10）
- 参考实现：OpenHC 0.3.0（GPL-3.0-only，`GGBondLab/OpenHC`，Android 车机端 HiCar 接收端）
- 承接体系：mgu-store（GPL-3.0-or-later，`robertnisipeanu/mgu-store`）的源/包/部署模型
- 证据来源（本轮三份只读调研，逐条带 `文件:行`）
  - [`recon/openhc-portability.md`](../recon/openhc-portability.md) — OpenHC 可移植性
  - [`recon/mgu-platform.md`](../recon/mgu-platform.md) — MGU 平台能力（764 行）
  - [`recon/prior-art.md`](../recon/prior-art.md) — MGU 上投屏/外设先例
- 配套执行件：[`tools/m0-probe.sh`](../tools/m0-probe.sh) + [`docs/m0-probe-guide.md`](m0-probe-guide.md)
- 本轮范围：**只交付可行性与架构设计**（含只读探测脚本）；不实现应用、不接触车辆写操作

---

## 0. 结论速览

| 问题 | 结论 |
|---|---|
| 总体可行吗 | **有条件可行，且"无线优先"这一前提需要修正**。协议核心可移植、显示与触摸通路有第三方先例、原生 root 常驻服务是本平台常态；但无线数据面在 iDrive 7 上撞到硬约束（见下条），必须先探测再定路线 |
| 无线为什么容易被误解 | HiCar 无线的方向是"**车机提供网络、手机加入**"：车机开热点（`WifiMode.HOTSPOT`）或建直连组（`WifiMode.DIRECT`），再把 SSID/密码/`hicarApIp`/端口经蓝牙发给手机（`WifiConnectionInfo.kt:7-12,34-90`；`core/nearby/README.md:53`）。**不存在"手机开热点、车机做 station"的模式**。但"由车机提供网络"不等于"我们要自己开一个 AP"。 |
| 无线到底能不能用 | **能用，走车机自带热点**。iDrive 7 那块 Broadcom BCM4359 上，`wlan0` 是**空闲的 station 接口**；真正的热点与无线 CarPlay 都是车机自己 D-Bus supplicant（`fi.w1.wpa_supplicant1`）下的 **P2P group owner**，两者今天就在同一块电台上共存（`mgu-uplink/carwpa.go:3-10`、`waze-on-cluster/patch/wifi_band.js:4-13`）。用户打开车机的 Wi-Fi 热点即可——正是 OpenHC"车机自带热点"模式。**但第三方自己再开 AP/GO 不行**：同处明说 "the chip has no room for another interface"（`carwpa.go:8-10`）。 |
| 那么无线怎么走 | **W1a 用车机自带热点（首选）** → 不行再 **W3 USB 双 dongle** → 再不行 **W4 伴随设备**。三者都依赖 M0 + 实机验证（见 §4.2） |
| 有线呢 | USB host 访问在 MGU 上**已实证**（`mgu-uplink/usbfs.go:1-26`），且 OpenHC 的 NTB16 组帧在**用户态**、不依赖内核 NCM 驱动；两处待证：① 手机 USB 口能否被第三方 claim（原厂 media daemon 持口，`mgu-uplink/README.md:52-54`）② 车机是否有 `/dev/net/tun`（**mgu-store 产品代码零命中**，只在测试 VM 的 gadget 脚本里出现）。无 TUN 时的兜底是用户态 TCP/IP 栈，工作量显著上升 |
| 四个待证空白 | ① **蓝牙栈** ② **音频注入通路**（系统栈是 PulseAudio，有证据；**注入/混音无证据**）③ **H.264 硬解接口**（只见"硬解器写 NV12"，`mgu-render/CHANGELOG.md:16`）④ **TUN + 手机 USB 口占用** |
| 画面怎么上屏 | 走 **mgu-render 的视频通道**：自有硬解 → 写 `/dev/shm/mgu-video-*`（I420/NV12）→ renderer `VIDEO`(13)/`videoOp`(19) 全屏；触摸与旋钮用 `claim`/`grab` 取回。~~已装 0.6.12 不够~~ ⇒ **2026-12-10 复核：车机已是 0.6.26**，NV12（≥0.6.24）、整屏触摸区（≥0.6.25）、多指（≥0.6.21）、`grab` 分部件（≥0.6.22）、`alive()`（≥0.6.26）**全都满足** ✓ |
| 与 `prior-art` 的分歧 | `prior-art.md` 把「原生移植 OpenHC 到 MGU」列为**通路 5（不推荐）**，最稳的是**通路 6（伴随设备）**。本设计**正面回应**这四条理由并区分"工程可控"与"硬约束"（见 §6.1）：若坚持车上跑协议栈，A 仍有条件可行，但**无线必须绕开车机电台**；否则 **B 更稳**——因此本版把 **B 从"兜底"提升为"并列一级方案"** |
| 工作量量级 | A（车上原生双组件）≈165–280 人日（估算，M5/M6 强依赖 M0）；B（伴随设备 + 车机只做收流解码上屏）≈70–120 人日（估算，可复用同一套协议移植与上屏组件） |
| 建议的下一步 | ① 跑 M0 只读探测（脚本已备好）② 取得 `openhc-identity.json` ③ ~~评估 mgu-render 升到 ≥0.6.29~~ ⇒ **不需要升** ✓（2026-12-10 更正：车机**已是 0.6.26**，已满足我们全部**功能**门槛 —— NV12 ≥0.6.24 / `touch_area` ≥0.6.25 / 多指 ≥0.6.21 / `grab` 部件 ≥0.6.22 / `alive()` ≥0.6.26；旧文里那句「0.6.29 才加 `mguProvides: renderer`」**是浅克隆误读** ✗，配套的安装端支持只要 mgu-deploy/updater ≥0.4.0）＋ **mgu-deploy ≥0.8.36**（**实车已是 0.8.36** ✓ —— 含 `#409` 中断更新保 uid、回收遗留 home、修卸载 uid 竞争；我们会**反复装/卸**，这条是硬前提）。两项都不写车机。然后按 M0 结果在 **A / B** 之间拍板 |

---

## 1. 需求与约束

### 1.1 已确认的目标与前提（与用户确认）

| 项 | 取值 |
|---|---|
| 目标设备 | iDrive 7 (MGU) 中控；仪表/HUD 为可选二屏 |
| 连接方式优先级 | 用户选 **先无线**；无线走 **W1a 车机自带热点**（§4.2），蓝牙是唯一未知项；有线同时作为协议打通的加速载体 |
| 实机条件 | **已有 root SSH，可实机读写验证** |
| 本轮交付 | 可行性方案 + 架构设计文档（含只读探测脚本） |
| 许可 | 新项目按 GPL-3.0 发布（与 OpenHC GPL-3.0-only、mgu-store GPL-3.0-or-later 兼容） |

### 1.2 硬约束（违反即方案作废）

1. **仓库里不能有 BMW SDK / 固件派生物**：oap-sdk 由车机从 donor 现场生成（`docs/PUBLISHING.md:23-27`）。
2. **安装/更新/卸载走 Store**：给车主的是"加一个源 + 在屏幕上点安装"（mgu-store `AGENTS.md:8-10`）。车主自发的只读诊断不在此限。
3. **不写 stock 服务/文件**：`carplay`/`aapd`/`/etc/aapd.conf` 权限会被 deploy 自动纠正（`deploy/README.md:436-438`）；`oapcontroller` 不可动（`:411-412`）。
4. **崩溃安全**：车机在"进程崩溃且其可执行文件名**不在**崩溃处理名单里"时**整车重启**；`tool` 自带的每个可执行 ELF 会**按文件名自动进名单**，`crashNames` 可补（`deploy/README.md:534-541`）。每个服务还被加 `LimitCORE=1`（`:550`）。→ 服务必须作为 tool 的可执行体发布，且名字稳定不改。
5. **Safe mode**：三次启动在 5 分钟内失败（崩溃）后，车机在后续启动**不启动各 tool 的单元**（`deploy/README.md:594-599`）。本服务不声明 `runsInSafeMode`。
6. **原生可执行体 ≤16 MiB**（服务包限制，`deploy/README.md:502-511`），目标 **x86-64 + glibc 2.27**（车机 glibc 2.27；别处按 2.36 编会 `GLIBC_2.34 not found`，见 `prior-art.md` 通路 5）。
7. **Node 8.16.2**：应用侧 JS 不能用可选链、`??`、`BigInt` 等新语法（`deploy/README.md:643-646`）。
8. **id 与依赖**：id 用自有前缀；同 id 已被别的源装过时，**只有"车机自己构建的"包才能装成 `<id>2`**（`docs/PUBLISHING.md:28-35`）。
9. **卸载会因被依赖而拒绝**：`mgu-deploy.sh uninstall <id>` "refused while an installed component requires it"（`deploy/README.md:296`）。
10. **rollback 只对 tool**：`rollback <id>` 切到该 tool 保留的另一个版本（`deploy/README.md:348`）；app 走更新。
11. **固件升级后要重新 Setup**：固件升级把根文件系统还原、保留 `/var/opt`：组件仍在，但**单元与启动项消失**；再次 `first-install` 或从 Store 装任意东西会把它们重新配好；带自己安装步骤的 tool 会显示 `needs setup`（`deploy/README.md:618-628`）。
12. **安装期别把 app manager 弄崩**：iDrive 7 上 app manager 的 supervisor 会在**连续第三次崩溃时清掉所有 app 及其数据**；deploy 已插入等待窗口，但这是安装期的真实风险（`deploy/README.md:630-638`）。
13. **离线路径**：无网车的等价路径是 `mgu-install.js usb-repo <stick> github:<owner>/<repo>` → 车机把 U 盘当 `file` 源读同一份 `mgu-repo.json`（`deploy/README.md:196-197`、`docs/PUBLISHING.md:351-356`）。
14. **不使用华为私有协议的合规判断**：见 §7 R11，需专业意见；本方案只做互操作工程路径。

---

## 2. 参考基线：OpenHC 能给什么

### 2.1 可移植资产盘点

| 模块 | 职责 | main 文件/非空行 | 测试文件 / `@Test` | 移植动作 |
|---|---|---|---|---|
| `core/common` | 字节读写、CRC16-ARC、`Ea` 转义、JSON、UTF-8/Base64/Hex、AES-CTR/CFB、ADB 协议族、身份资产解析 | 18 / 1,179 | 12 / 69 | 重写为 C++ `common` |
| `core/nearby` | carInfo 91 字节、配对二维码、BLE 载荷与 GATT 布局、控制帧格式与帧加密、无线消息（RFCOMM 子通道/数据通道/**Wi-Fi 组网连接串**） | 20 / 2,196 | 13 / 127 | 同上；BLE 在 MGU 上大概率用不到 |
| `core/auth` | 认证外层 JSON（`oper_type` 1/3）、OpenHarmony `deviceauth_lite` 移植（PAKE+STS）、`TrustStore` | 11 / 2,030 | 8 / 58 | SPEKE 需自实现 |
| `core/dmsdp` | 能力交换、服务通告、加密切换、保活、时间同步、文件分享、扬声器/麦克风数据会话 | 20 / 5,453 | 17 / 192 | 最大模块；音频会话可后置 |
| `core/hisight` | 投屏 RTSP、视频 TCP 分帧 + RTP 解包 + PES 重组 + AES-CTR → H.264 ES、回控（触摸/按键/媒体键） | 13 / 2,145 | 10 / 66 | 分帧器 342 行，必须逐字节对齐 |
| `core/session` | 编排器（有线/无线）、动作/事件类型、`SocketRunner` | 12 / 3,474 | 13 / 129 | 编排器纯逻辑直接映射；I/O 层重写 |
| **合计** | | **94 / 16,477** | **73 / 641** | |

`core` 严格无 `android.*`（167 个 `.kt` 零命中，构建期用 Animal Sniffer + Android API 23 签名校验），**641 个 JUnit 测试可离线跑** —— 移植期唯一行为基线，也是黄金向量来源。

### 2.2 必须重实现的边界（只有 4 组类型）

| 边界 | 原语 | 原生侧要提供什么 |
|---|---|---|
| 会话 I/O | 7 动作（`Listen`/`Connect`/`Write`/`Close`/`OpenUdp`/`BindUdp`/`SendDatagram`）+ 10 回调（`onListening`/`onAccepted`/`onConnected`/`onData`/`onDatagram`/`onClosed`/`onIoError`/`onTick`/`start`/`stop`） | socket 运行时 + 线程模型；**单线程串行、非线程安全、时间以单调毫秒参数传入、`data` 回调后即失效** |
| 视频 | `AccessUnitSink.onAccessUnit(AccessUnit)`，`AccessUnit` = Annex-B 一帧 + `pts90k`/`rtpTimestamp`/`gapBefore` | 硬解器 + 上屏 |
| 音频 | `AudioStreamListener`（`onAudioRawData`/`onAudioPacket`）、`MicStreamListener` | 播放/采集；**不得抛异常**（异常被吞成诊断） |
| 信任与注入 | `TrustStore` + `ReceiverConfig{random, wallClock, timeZone, pin, authEnvelopeVersion}` | 落盘信任库、RNG、时区；RNG 可注入确定性序列以便回放向量 |

### 2.3 密码学与媒体事实

- **没有 TLS/DTLS**（全仓无 `SSLContext`/`SSLSocket`）。自建密码栈：SHA-256、HMAC、HKDF、AES-128-GCM、AES-128-CTR（计数器自实现）、AES-128-CFB128、X25519、Ed25519、**3072 位 MODP SPEKE**。
- **视频**：能拿到裸 Annex-B 一帧，但 RTP 分帧 + PES 重组 + 逐帧 AES-CTR 必须自己实现。
- **音频**：PCM PT=0 / AAC PT=96（每包 1024 采样）；音频在 TCP 上的分帧是**启发式、无规范**（`core/dmsdp/README.md:82-90`）——移植期最脆弱的一块，必须真机抓包回归。
- **无线**：车机侧只有 `HOTSPOT`（建热点）与 `DIRECT`（建直连组）两种模式，**连接串由车机发给手机**（`core/nearby/.../WifiConnectionInfo.kt:7-12,34-90`、`core/nearby/README.md:53`）。这是本版修正的核心事实。
- **`tools:desktop` 能在 PC 上跑完整有线会话直到 H.264 落盘**（`tools/desktop/README.md:57-72`），但 USB 拉起（发 carInfo、配网卡 IP）不在程序内 → 可做 M1–M2 回归，**不能**替代 USB/TUN 通路验证。

### 2.4 阻塞依赖：`openhc-identity.json`

> **2026-11-27 状态更新**：M0 已实测完成，三条决策门全部有结论 —— 见 [`m0-findings.md`](m0-findings.md)。
> 关键变化：**硬解有**（VA-API + Intel iHD）、**音频走 ALSA**、**蓝牙完全不存在**（无 HCI/btusb/BlueZ）
> → **无线路线由"蓝牙广播 + 免码回连"改为"二维码配对 + Wi-Fi"**（车机建热点或连手机热点；P2P 备用），
> 有线 USB 结构可行（车机有 `dwc3` USB 设备控制器）。身份文件也已从官方 APK 取得并验证可被解析。

内容：车型编号、nearby 三段密钥、认证服务身份、`authEnvelopeVersion`。**不随源码发布**，也无法从公开源码推导。

合法获取顺序：① 用户**自有设备**上已安装的 OpenHC 正式包内提取（GPL 允许自用）② 向维护者索取 ③ LinkeZhang 分支对应版本包（签名不同需先卸载）。
**不做**：反编译华为应用或车机固件去凑参数。

### 2.5 许可结论

OpenHC 是 GPL-3.0-only，mgu-store 是 GPL-3.0-or-later → **兼容**。组合作品按 GPLv3 分发且**不得再声明 "or later"**；把 HiCar 组件作为**独立 OAP 包/工具包**分发更接近"聚合"。新项目自身择 `GPL-3.0-only` 或 `-or-later` 并写清出处与改动。

---

## 3. 目标平台：MGU 能力现状

### 3.1 能力矩阵（✅实证 / ⚠️有路待证 / ❓未知）

| 能力 | 判定 | 关键证据 |
|---|---|---|
| root 常驻服务（systemd 237） | ✅ | `deploy/README.md:385-412`、`native/mgu-render/component.json:22-41` |
| 服务包 x86-64 ≤16 MiB、下次启动生效 | ✅ | `deploy/README.md:502-511`、`:407-410` |
| tool 的可执行体自动进崩溃名单 + `LimitCORE=1` | ✅ | `deploy/README.md:534-541,550` |
| `LD_PRELOAD` 注入 stock 进程（带 boot guard） | ✅ | `docs/PUBLISHING.md:310-322`、`sources.js:752-806` |
| Node 8.16.2（app/构建脚本） | ✅ | `deploy/README.md:643-646` |
| Python 3.12（由 mgu-python 工具提供） | ✅ | `native/mgu-python/README.md:1-27` |
| JVM | ❓ 零证据 | 需探测 `which java`、`ls /usr/lib/jvm` |
| 全屏视频 / 自建 Wayland ivi 图层 | ✅ | `native/mgu-render/src/main.c:282-286,578-603`；`XDG_RUNTIME_DIR=/run/wayland` |
| **视频通道（渲染器收已解码帧）** | ✅ 能力存在，**吞吐未知** | `mgu-render/README.md:257-267`、`PROTOCOL.md:148,168`（`/dev/shm/mgu-video-*`，I420/NV12） |
| H.264 硬解接口 | ⚠️ 有路待证 | 只见"硬解器写 NV12"（`mgu-render/CHANGELOG.md:16-17`）；MSDK/VAAPI 线索：`idrive-apps/native/waze-on-cluster/abi/libmfx.symbols` |
| 视频通路在原厂的落点 | ⚠️ 有证据但非可复用接口 | CarPlay 第二路视频走 **Cinemo**（`libNmeCarPlay.so`、`mCinemoCarPlay->ShowUI`，`waze-on-cluster/patch/PATCH.md:174-186,213,468`） |
| 触摸读取（**nft 劫持 UDP 30567→30570**，非 evdev） | ✅ | `native/mgu-render/src/touch.c:6-12,25-29,46-54` |
| 触摸/旋钮由 renderer `claim`/`grab` 交给应用 | ✅ | `mgu-render/PROTOCOL.md:145-196,242-243` |
| `touch_area` 覆盖整屏 | ✅ 车机 0.6.26 已支持（≥0.6.25；起草时那台是 0.6.12，只到 `84,0,1836,720` ✗ 属**当时**的记录） | `mgu-render/CHANGELOG.md:11,16,82` |
| 方向盘按键（SWC） | ❓ 零证据 | 最可能路径 `FrontCCU`（`manifest.json:62-69`） |
| USB host（usbfs claim/control/bulk） | ✅ | `native/mgu-uplink/usbfs.go:1-26`、`:57` |
| USB 设备被原厂占用 | ⚠️ | `mgu-uplink/README.md:52-54`；手机口由原厂 media daemon 持（`mgu-uplink/README.md:39,51-53`） |
| `/dev/net/tun` | ❓ **零证据**（mgu-store 产品代码零命中，仅测试 VM gadget 脚本） | `native/mgu-uplink/test/vm-gadget.sh:2-17` |
| Wi-Fi station（连外部 AP） | ✅ | `native/mgu-uplink/README.md:99-163`；`mgu-wpa` = wpa_supplicant 2.10 |
| **车机自带 Wi-Fi 热点**（用户在 iDrive 里开启） | ✅ 可与无线 CarPlay 并存 | 车机 supplicant 下的 P2P GO；`wlan0` 只作它的父接口：`mgu-uplink/carwpa.go:3-10`。地址 `172.16.222.97`，第三方应用已在用它给手机提供服务（`idrive-apps/apps/robertn_waze_cluster/README.md:3`、`native/waze-on-cluster/patch/logs_fw.js:17,29-31`） |
| 第三方**自建** AP / P2P 组 | ❌ 无空间 | "the chip has no room for another interface"（`mgu-uplink/carwpa.go:8-10`）；uplink 也主动避让（`README.md:110-114`）；无线 CarPlay 自己占两个 P2P 组于 `wlan_bridge`（`waze-on-cluster/patch/wifi_band.js:4-13`） |
| 车机 supplicant 的 D-Bus 接口 | ✅ 第三方可用 | `fi.w1.wpa_supplicant1`（`carwpa.go:6-7`）；第三方已在用 AddNetwork 与读 P2P 组频率（`carwpa.go:11-13`、`wifi_band.js:14-20`） |
| 热点接口上的防火墙放行 | ✅ 第三方可加规则 | 车机防火墙（`firewalldz`）默认丢弃，第三方以带 `comment` 的 nft 规则放行指定端口已被实证（`waze-on-cluster/patch/logs_fw.js:14-31`，规则落在 `wlan_bridge`） |
| 第二块电台（USB Wi-Fi dongle） | ❓ 需驱动 | 无证据；依赖内核 `cfg80211`/厂商驱动 |
| 蓝牙栈（BlueZ/RFCOMM/SPP/BLE） | ❓ 全库零证据 | 唯一 Broadcom 命中是 Wi-Fi `bcmdhd`；上游只用"让用户关蓝牙"来断会话（`waze-on-cluster/README.md:100-104`） |
| **系统音频栈** | ✅ **PulseAudio**（`/usr/bin/pulseaudio --system`，uid 1002） | `idrive7-system-monitor/apps/sys_monitor/sample.js:27` |
| **音频注入/混音** | ❓ 零先例 | 无任何第三方把音频灌进车机音频链路的证据（`prior-art.md` §1.7） |
| 麦克风采集 | ❓ 零证据 | 待探测 |
| 加密库（libssl/libcrypto 及版本） | ❓ 零证据 | 待探测；无则自带 crypto（见 §4.5） |
| 联网（仅被授权 uid） | ✅ | `mgu-uplink/README.md:6-25` |
| 离车模拟器 | ❌ 无整车模拟器 | 只有 deploy 的 fake root、Node 8 Docker、uplink 的 USB gadget VM、mgu-render 的 mock compositor（`mgu-platform.md` §8） |

> **离车不可替代性**：mgu-store 不提供能替代真车的运行环境，平台能力断言的最终裁决都在真车。最接近"全面体检"的现成工具是 `node /var/opt/mgu-deploy/mgu-deploy.js check`（只读）。

### 3.2 三条架构级结论

1. **原生 root 服务 + OAP JS 应用壳是唯一被验证的第三方部署形态**：原生程序只能作为 `tool` 安装（app 的 JS **不能**装原生程序，`docs/PUBLISHING.md:47-51`）。
2. **上屏走 mgu-render**：中控屏没有"复用原厂 CarPlay 视频管线"的任何先例（主屏视频持有者全树无证据）；被验证的第三方画面通路只有 mgu-render 的 ivi 图层/页内嵌入，而它自带视频通道。
3. **无线不是"协议问题"而是"电台问题"**：HiCar 要求车机当 AP/GO，而车机唯一电台被无线 CarPlay 占用。这一条决定了本方案的无线路线取舍（§4.2）。

---

## 4. 架构设计

### 4.1 方案总览

```
┌──────────────────────────── 车机 (MGU, iDrive 7) ────────────────────────────┐
│  ┌─ OAP 应用壳 `hicar7_app`（JS / Node 8.16.2, app 包, mguHmi:["ID7"]）────┐  │
│  │ · 连接页：开始连接 / 二维码 / 6 位连接码 / 状态 / 设置 / 导出诊断     │  │
│  │ · 经 mgu_render_client.js 调 renderer：VIDEO(13)+videoOp(19) 全屏     │  │
│  │ · claim/grab 取触摸与旋钮，交给原生服务                               │  │
│  │ · 启动/看护原生服务（状态文件 + 心跳），异常时提示重试                │  │
│  └───────────────────────────┬──────────────────────────────────────────┘  │
│                              │ unix socket / state json                    │
│  ┌─ 原生 root 服务 `hicar7-recv`（x86-64, glibc 2.27, ≤16 MiB, tool）────┐  │
│  │  radio/   无线的"电台从哪来"：车机 BT/Wi-Fi（M0 决定）或 USB dongle    │  │
│  │  link/    数据面：Wi-Fi(AP/GO) 或 有线 USB(NCM/NTB16)+TUN              │  │
│  │  proto/   nearby → auth(SPEKE/STS) → dmsdp → hisight  ← OpenHC core   │  │
│  │  media/   RTP 分帧 + AES-CTR → Annex-B → 硬解(MSDK/VAAPI) → NV12      │  │
│  │  audio/   输出与麦克风（候选路径见 §4.7）                             │  │
│  │  input/   触摸/旋钮/按键 → 回控包                                     │  │
│  └───────┬──────────────────────────────────┬──────────────────────────┘  │
│          │ /dev/shm/mgu-video-hicar (NV12)  │ /var/opt/hicar7-recv/        │
│  ┌───────▼────────────────┐        ┌────────▼─────────────────────────┐    │
│  │ mgu-render（外部工具）  │        │ 手机（华为/荣耀，HiCar）         │    │
│  │ ivi layer / 视频全屏    │        │ 无线：BT 控制 + 加入车机网络     │    │
│  └────────────────────────┘        └──────────────────────────────────┘    │
└─────────────────────────────────────────────────────────────────────────────┘
```

- 两个组件由**同一个源仓库**发布：`mgu-repo.json` 的 `tools[]` 一条（原生服务）+ `apps/*`（应用壳）；应用声明 `requires: {"hicar7-recv":"x.y.z"}`、`mguNeeds: ["renderer"]`。
- 分工：原生服务**只写帧文件**；应用壳负责对 renderer 发 `VIDEO`/`videoOp` 并把 `claim`/`grab` 结果转给服务。渲染器可替换（`mguProvides: "renderer"`）而不影响协议核心。

### 4.2 无线通路（本版重写）

**协议事实**：车机侧只有两种组网模式，且**由车机提供给手机加入**——
`WifiMode.HOTSPOT`（车机建热点）与 `WifiMode.DIRECT`（车机建 Wi-Fi Direct/直连组），
连接串含 SSID/密码/MAC/频率/信道/车机 IP（`hicarApIp`）/端口（`WifiConnectionInfo.kt:7-12,34-90`；`WifiSetupTest.kt:59-95`）。

| 子路线 | 数据面（网络从哪来） | 蓝牙控制通道 | 证据与判定 |
|---|---|---|---|
| **W1a 用车机自带热点（首选）** | **车机自带热点**（用户在 iDrive 里打开），OpenHC 用"车机自带热点"模式，用户把热点名/密码/频段填进应用 | 车机自带 BT（❓零证据，**本路线唯一未知项**） | 车机热点已经是该电台上的一个 P2P GO，与无线 CarPlay 并存且 `wlan0` 空闲（`carwpa.go:3-10`）；地址 `172.16.222.97`，在 `wlan_bridge` 上（`waze-on-cluster/README`、`logs_fw.js:17`）。第三方需在自己端口上加一条 nft 放行（已实证的做法）。**判定：首选，需实测 ①热点是否需要数据套餐 ②频段 ③手机到车机自定义 TCP 端口是否通** |
| **W1b 第三方自建 AP/GO** | 我们调用 supplicant 建组 | — | **判定：不可行**。"the chip has no room for another interface"（`carwpa.go:8-10`）；且会与无线 CarPlay 抢台 |
| **W3 USB 双 dongle** | **USB Wi-Fi dongle 自己开 AP/GO**（第二块电台） | **USB BT dongle**（独占第二个 HCI） | 绕开车机电台与 BT 栈；USB host 已实证（`usbfs.go:1-26`）。未知：内核是否有 `btusb`/`cfg80211` 与 dongle 驱动 → M0 探测，需少量硬件 |
| **W4 伴随设备（最稳）** | SBC 自建热点/直连组 | SBC 自建 BT | `prior-art.md` 通路 6：BT/Wi-Fi/热点/认证全在 SBC，车机只"收流→解码→上屏"，**完全不碰车机电台**。`tools:desktop` 已证协议核心可在桌面跑完整会话。未知：ENET 行驶中可用性、SBC 供电与放置 |

> **不再存在的路线**：原 v1 的"W2 手机开热点、车机做 station"——OpenHC 协议里没有这个方向，已删除。若将来要做，只能是在**手机侧**改造 HiCar 客户端，超出本项目范围。
>
> **两条路线都已删除的错误假设**：v1 说"车机自带电台不能用于无线"，这一条**被证据推翻**——车机热点与无线 CarPlay 已在同一电台共存，`wlan0` 反而空闲；真正不可行的是"第三方再开一个新 AP/GO"。
>
> **决策规则（M0 后）**：① 车机热点可用 + BT 可用 → **W1a**；② BT 不可用但 dongle 驱动在位 → **W3**；③ 都不行 → **W4**；④ 用户不愿加硬件 → 有线（§4.3）或方案 C（盒子）。

### 4.3 有线通路（协议打通的加速载体，M0 后定）

```
手机 ──USB 线──▶ 车机（host）
 ① usbfs 识别华为手机 → vendor 控制传输发 carInfo（91B，core/nearby 生成）
 ② 手机切换成 USB 网卡（NCM）→ 车机 claim 接口（用户态，无需内核 NCM 驱动）
 ③ 用户态 NTB16 组帧/拆帧 + 应答 ARP（OpenHC Ntb16/NcmDataPath 逻辑）
 ④ IP 包交给 TCP 栈（**M0 待证**：有 /dev/net/tun → 内核栈 + 路由；无 → 用户态 TCP/IP 栈，工作量 +10~20 人日）
 ⑤ 之后与 §4.2 的后续阶段完全相同（控制通道 → 认证 → dmsdp → hisight）
```

两个待证点：**手机口能否被第三方 claim**（原厂 media daemon 持口）与 **TUN 是否存在**。二者都在 M0 命令集里。

### 4.4 进程与线程模型（映射 `SocketRunner` 语义）

| OpenHC | 本方案 |
|---|---|
| 1 个协议线程串行调用编排器、执行全部写、回调全部事件 | 1 个**协议线程**（`epoll` 或阻塞 socket + 每资源一线程，语义等价）；编排器**非线程安全**必须保留 |
| 每监听/连接/UDP 一线程 | 每资源一个 socket + I/O 线程（或 epoll 事件源），结果投递到协议线程队列 |
| 每连接两块读缓冲轮流用、落后即停读（TCP 流控） | 同构：`BufferPool` + 暂停订阅 |
| 同步结果在当前批动作后交回 | 动作队列 + 完成队列，保持相同可见顺序 |
| `stop()` 非阻塞、`close()` 等收尾并超时强关 | 同构；退出前按创建反序关资源 |

### 4.5 模块映射与依赖策略

| OpenHC core | 本方案 | 依赖 |
|---|---|---|
| `common` | `common`（ByteReader/Writer、CRC16-ARC、Ea、JSON、Base64/Hex） | 自带 |
| `common/crypto` + `auth` | `crypto` + `auth` | **首选 OpenSSL（若车机有且版本够）**；若无/版本不足 → 自带 mbedTLS/BearSSL 或自实现 X25519/Ed25519（**体积受 16 MiB 限制**，M0 必须探明 libssl 版本） |
| `nearby` | `nearby`（carInfo、二维码、控制帧加密、无线连接串） | `common`, `crypto` |
| `dmsdp` | `dmsdp`（能力交换、服务通告、保活、时间同步；音频会话后置） | `common`, `crypto` |
| `hisight` | `hisight`（RTSP 控制、RTP/PES 分帧、回控编码） | `common`, `crypto` |
| `session` | `session`（编排器 + 动作/事件） | 上列全部 |
| `platform/*` | `radio/ link/ media/ audio/ input/` | 平台能力 |

C++ 边界头（草案）：

```cpp
struct Listen{int id;Channel ch;std::string host;int port;int acceptId;};
struct Connect{int id;Channel ch;std::string host;int port;};
struct Write{int id;std::vector<uint8_t> bytes;};
struct Close{int id;};
struct OpenUdp{int id;Channel ch;std::string localHost,remoteHost;int remotePort;};
struct BindUdp{int id;Channel ch;std::string localHost;int localPort;};
struct SendDatagram{int id;std::vector<uint8_t> bytes;};
// 回调：onListening/onAccepted/onConnected/onData/onDatagram/onClosed/onIoError/onTick
// 视频：struct AccessUnit{const uint8_t* data;size_t len;uint64_t pts90k;...};
//       class AccessUnitSink{ virtual void onAccessUnit(const AccessUnit&)=0; };
// 音频：AudioStreamListener{onAudioEvent,onAudioRawData,onAudioPacket}; MicStreamListener{onMicEvent}
// 信任：class TrustStore{load/save/put/get}  注入：SecureRandom, wallClock(), TimeZone
```

纪律：**先让 641 个 Kotlin 测试以"生成向量 → C++ 回放"的方式当回归基线**（帧格式、SPEKE、分帧器优先），再上车。

### 4.6 媒体管线与预算（数字已按证据修正）

```
视频 TCP → 分帧(PES/RTP) → 逐帧 AES-CTR → Annex-B 一帧
        → 硬解（MSDK/VAAPI）→ NV12
        → write /dev/shm/mgu-video-hicar（双缓冲 + 序号）
        → 应用壳 videoOp(19) 提交 → mgu-render 全屏
```

| 参照路径 | 数值 | 来源 |
|---|---|---|
| 仪表单帧 `map` 槽 | 1088×480 = **783 KB** YUV420 | `cluster-render/README.md:32-33` |
| 仪表上传预算 | 上限 **5500 KB/s**，拥塞时每档降 500 至 2000 KB/s；真车 8000 KB/s 会让仪表闪黑 | `cluster-render/README.md:168-190` |
| 仪表链路 | 全体共享约 **11.5 MB/s**，纹理写入 >约 8 MB/s 就丢场景 | `research/carplay-cluster-deepdive.md:171,213` |
| 中控 1080p30 若走视频通道 | 1920×1080×1.5 = **3.11 MB/帧 → ≈93 MB/s** | 计算值；**无脏区优化证据**（`PROTOCOL.md` 只说"画最新一帧"） |

结论与策略：**中控视频通道的吞吐是 UNKNOWN（本方案第一号技术风险）**；首期做 **720p30**（≈41 MB/s，仍高于仪表验证过的量级），并依靠 hisight SETUP 的分辨率/帧率协商降档；1080p 待实测 CPU/帧率/温度后再定。

### 4.7 音频（本版修正表述）

- **系统栈是 PulseAudio**（`/usr/bin/pulseaudio --system`，uid 1002，`idrive7-system-monitor/.../sample.js:27`）→ "音频全链路零证据"的旧表述**不准确**：**系统栈有证据，第三方注入/混音通路无证据**（`prior-art.md` §1.7）。
- CarPlay 的媒体框架是 **Cinemo**（`libNmeCarPlay.so`）；视频挂在其上，**音频无同类可复用证据**。
- 候选路线（M0 后定，按证据强度排序）：① **PulseAudio sink**（系统栈已在，最可能可用）② ALSA 直写（若有 `/dev/snd` 与 `libasound`）③ 私有接口/Cinemo（成本最高，最后考虑）。
- 麦克风：同样的探测；无麦克风时明确标注"HiCar 语音不支持"。
- 降级形态：先出画面与触摸、音频暂走手机扬声器，并在文档中显式标记，不假装完成。

### 4.8 输入

| 输入 | 路径 | 状态 |
|---|---|---|
| 触摸 | renderer `claim`/`grab` → 应用壳 → 服务 → hisight 回控包 | ✅ 通路已实证；~~多指受限（0.6.12 无多指）~~ ⇒ **车机 0.6.26 支持多指** ✓（≥0.6.21）；**坐标校准仍未在实机做** ⏳ |
| 旋钮/按键 | 同上（`FrontCCU` SOME/IP 或 `mgu-inputgate` preload） | ⚠️ 部分可用 |
| 方向盘 SWC | 待探测；候选 `FrontCCU` 或 preload 库 | ❓ 零证据，后置里程碑 |

### 4.9 配置、身份与信任

```
/var/opt/hicar7-recv/
├── identity.json     # openhc-identity.json，root:root 0600，不进仓库、不进包
├── trust.json        # TrustStore 落盘（免码回连记录）
├── config.json       # 清晰度/连接方式/自动连接等（应用壳写）
└── log/              # 轮转日志，供"导出诊断"
```

- `identity.json` 由车主/安装者在安装后提供（或经应用壳"导入"入口从 U 盘读）；改车型编号等于换一台车，**必须重新配对**——写进用户文档。
- 诊断导出对齐 OpenHC 的习惯（`设置 → 诊断 → 导出日志`）。

### 4.10 打包与发布（字段位置已按证据修正）

| 组件 | 形态 | 关键字段位置 |
|---|---|---|
| 原生服务 | `tool`，预编译提交在仓库 | **`mgu-repo.json` 的 `tools[]` 条目**里写 `service`（`exec`/`args`/`user:"dynamic"`/`groups:["video","tm_oap_app"]`/`environment.XDG_RUNTIME_DIR=/run/wayland`/`runtimeDirectory`/`after`/`wantedBy`），由车上 updater 合成 tool kit + systemd 单元（`docs/PUBLISHING.md:294-308`、`mgu-platform.md:140-160`）；`{app_gid}` → 12202；`exec` 从 `/var/opt/<id>/current/<exec>` 起，`Restart=always, RestartSec=3`。**`service`/`preload` 不在 `component.json` 里** |
| `component.json` | tool kit 清单 | `units`/`files`、`activate`/`deactivate`、`keepRunning`、`crashNames`、`preload`（`deploy/README.md:365-435,397-398,534-541`） |
| 应用壳 | `app`（`"build":"unit"` 或 `.tgz`） | `package.json`：`mguHmi:["ID7"]`、`mguInternet`（若需）、`mguAppStartType`；`requires`/`mguNeeds` 在 catalog/`mgu-repo.json` 条目或 `release.json` |
| 源描述 | `mgu-repo.json`（分支通道）或 `catalog.json`（schema 2） | 必填 `id`/`kind`/`version`/`artifact{name,size,sha256,url}`（`docs/PUBLISHING.md:142-155`） |

纪律：id 用自有前缀；**任意顺序更新**测试按 mgu-store `AGENTS.md:33-44`（只更新被改组件、重启后确认 updater 在跑、Store 有 tile、其余仍可更新）；id 冲突时只有车机构建的包能装成 `<id>2`；离线车走 `usb-repo`；发布物不含 BMW SDK/固件派生物（`require('oap-sdk')` 由车机从 donor 现场生成）。

### 4.11 稳定性、安全与数据去留

| 风险 | 对策 |
|---|---|
| 服务崩溃 | tool 的可执行 ELF **按文件名自动进崩溃名单**，不会被 errno 式拉起；服务自身也用看门狗退出（`deploy/README.md:534-541,550`） |
| 三次启动失败 → Safe mode | 不声明 `runsInSafeMode`；出问题由 Store 更新/回滚处理（`deploy/README.md:594-599`） |
| 卸载被依赖拒绝 | 应用壳与服务互相依赖要在文档里写清卸载顺序（先 app 后 tool；`deploy/README.md:296`） |
| 回滚 | `rollback` 只对 tool 生效，保留一个旧版本（`deploy/README.md:348`） |
| 固件升级后 | 单元与启动项消失 → 重新 install/Store 触发 Setup；文档必须写明（`deploy/README.md:618-628`） |
| 写坏 stock | 只写 `/var/opt/hicar7-recv/`、`/dev/shm/mgu-video-*`；不碰 `carplay`/`aapd`/`oapcontroller` |
| app manager 被顶崩 | 安装期避免频繁装/卸；连续三次崩溃会清掉所有 app 数据（`deploy/README.md:630-638`） |
| 资源失控 | 帧队列上限、日志上限、内存上限；`/dev/shm` 帧文件固定命名并复用 |

---

## 5. 路线图与里程碑（出口判据已改为可测量）

| 里程碑 | 内容 | 出口判据（可测量、可留证） | 离车/实机 |
|---|---|---|---|
| **M0 探测门** | 跑 [`tools/m0-probe.sh`](../tools/m0-probe.sh)（只读）：运行时/JVM、显示与视频通道与 renderer 版本 caps、**H.264 硬解**、**PulseAudio sink/source**、**蓝牙栈**、**Wi-Fi AP/P2P 与 CarPlay 占用**、**USB 口占用**、**`/dev/net/tun`**、**libssl 版本**、输入/仪表 | 12 个分节输出齐全；按 `m0-probe-guide.md` §3 模板填写：每项给出 yes/no/unknown + 证据行号 | 实机（只读，5–10 分钟） |
| **M1 核心骨架** | C++ `common` + `nearby` + `crypto` + 向量回归框架 | 与 OpenHC 生成的向量集**逐字节一致率 100%**；向量条目数与用例清单写进报告（目标 ≥200 条，覆盖帧编解码/SPEKE/分帧器） | 纯离车 |
| **M2 认证与控制通道** | `auth` + `dmsdp` 保活 + `session` 编排器 | 真机 ① 首次配对码成功 ② 第二次免码回连成功；日志打出 `Authenticated`、`DeviceSessionReady` 及时间戳；连续 3 次连接不失败 | 半实机（PC + 真机） |
| **M3 视频** | `hisight` 控制 + 分帧解密 → 落盘校验 → 硬解 → `/dev/shm` → renderer 全屏 | ① 落盘码流 `ffmpeg -v error -i out.h264 -f null -` **无错误输出** ② 上屏**720p30 连续 10 分钟**：应用内帧队列深度 **≤2 帧**、进程 RSS 增长 **≤10%**、音视频/刷屏漂移 **≤200 ms**（以首帧对齐 + 每 60 s 采样 pts 与墙钟差）③ 记录 CPU/温度采样值 | 实机 |
| **M4 触摸回控** | renderer `claim`/`grab` → 回控包 | 车机屏 20 次点击 + 20 次滑动：**命中率 ≥90%**、坐标偏差 ≤8 px；多指如实标注不支持 | 实机 |
| **M5 无线** | 按 M0 实现 W1 或 W3（或 W4 的对接） | 扫码配对 1 次后：熄火重启再上车，**自动免码连接成功 ≥3/5 次**；从 BT 连上到出画面 ≤30 s；无线 CarPlay 在本会话期间**未被中断**（主观 + `journalctl` 证据） | 实机 |
| **M6 音频** | 按 M0 实现输出（PulseAudio → ALSA → 私有）；麦克风按需 | 音乐路与导航路**可分别静音**且互不影响；系统焦点被其他 app 抢走时 **2 s 内**按协议暂停/恢复；无音频降级时文档显式标注 | 实机 |
| **M7 打包发布** | `mgu-repo.json` + `component.json`/`service` + app 包；任意顺序更新测试；卸载回滚 | ① Store 安装/更新/卸载各成功一次 ② 更新前后 `mgu-deploy.js status --read-only --json` 差异**只有预期项** ③ 卸载后残留清单为空（列 `/var/opt/<id>`、`/etc/systemd/system/<unit>`、帧文件）④ **任意顺序更新测试通过**（只更新被改组件，重启后 updater 在跑、Store 有 tile、其余仍可更新）⑤ 重启后功能仍可用 | 实机 |

**决策门**：M0 输出决定 ①W1/W3/W4 ②有线是否可用 ③音频走哪条 ④硬解是否存在；若 W 全否且不加硬件 → 方案 C（盒子）或 B（伴随设备）。

**实现进度（2026-11-26，快照；详细证据见 [`porting-notes.md`](porting-notes.md)）**

| 里程碑 | 离车侧 | 实机侧 |
|---|---|---|
| M0 探测门 | 探测脚本就绪（只读 14 节 + 上车三条命令 `--selfcheck` / `--smoke-listen` / `--smoke-video`） | **待你执行** |
| M1 核心骨架 | **完成**：11365 checks / 319 cases / 316 向量 / 0 失败，编译 0 告警 | — |
| M2 认证与控制通道 | **控制面离线完成**：nearby 会话、auth（SPEKE/STS，与参考向量逐字节一致）、dmsdp 全控制面（104→102 逐字节）、有线编排器（24 步关键流 + 15 条异常路径） | 配对/免码待 M0 后联调；**无线编排器未做**（WiFi 阶段要等 M0 实测）；回控（M4）接线待做 |
| M3 视频 | **数据面骨架完成**：帧文件读写（契约逐字节 + 防套圈限流）、视频通路策略层、**hisight 控制面**（RTSP/SETUP 全流程，差分回放上游向量 11412+125 步） | 真解码器待 M0 硬解结论；720p/1080p 帧率待实测；`VideoSink → video_pipeline` 接线待做 |
| M4 触摸 | hisight 回控编码已移植；**输入链路离线接线完成**（应用 op → 会话 → 层 → UIBC，cancel 按契约丢弃，坐标统一归一化 0..1） | 待实机（命中率 ≥90%、偏差 ≤8 px；坐标原点/缩放需实测校准） |
| M5 无线 | **编排器离线半边 + BLE 载荷/GATT 应答完成**（51 + 19 个用例）：蓝牙链路（RFCOMM/热点生命周期/主动回连）、BLE 广播载荷与 GATT 服务布局/应答、WiFi 阶段复用有线尾段 | 平台 I/O 待 M0：真开 RFCOMM、开热点/直连、平台 BLE（BlueZ D-Bus）。**探测 §9c 是成败点**：广播必须用公共地址（LE 隐私会让回连必然超时） |
| M6 音频 | **与平台无关的部分完成**：拆帧识别（8 候选/连续 3 包锁定）、两层解密、路号分路与失步处理、音频焦点与通话状态消息（44 个用例） | 播放/采集留空（`AudioSink` 端口）：探测 §7b 的三种结果（PulseAudio / 直写 ALSA / 私有通路）决定落法；**无结论不写代码** |
| M7 打包发布 | **离车侧完成**：`mgu-repo.json` / `component.json` / `catalog.json`（用上游校验器验证）+ app 的 RHMI 界面（tile + 首屏 + 6 语言）+ 可重复打包 | 安装/更新/卸载与任意顺序更新待实机 |

---

## 6. 方案对比与备选路线

### 6.1 与 `prior-art.md` 的结论分歧（必须正面回应）

`prior-art.md` 把「原生移植 HelloCar/OpenHC 到 MGU」列为**通路 5（不推荐）**，理由四条：glibc 2.27 vs 2.36、NetworkManager 缺失、OpenSSL 版本、蓝牙/电台互斥，以及**零先例**；其结论"最稳的是通路 6（伴随设备）"。逐条对照：

| prior-art 的理由 | 本方案的处置 | 残余风险 |
|---|---|---|
| glibc 2.27 | **工程可控**：用 2.27 时代的工具链/容器构建（约束 6） | 低 |
| NetworkManager 缺失 | **不适用**：我们不使用 NetworkManager，直接用 wpa_supplicant/hostapd 或 dongle | 低 |
| OpenSSL 版本 | **M0 探明**；不足则自带 mbedTLS/BearSSL 或自实现 | 中（体积 ≤16 MiB） |
| 蓝牙/电台互斥 | **正面承认**：这正是本版把 W1 降级、提出 W3/W4 的原因 | **高**（决定无线形态） |
| 零先例 | **承认是本方案最大进度风险**；用 M1 向量回归 + M2 早验证压缩 | 中高 |

**结论**：若坚持"协议栈跑在车上"（方案 A），仍有条件可行，但**无线必须绕开车机电台**；否则 **B（伴随设备）更稳**。本版将 **A 与 B 并列为一级方案**，由 M0 + 用户偏好二选一。

| 方案 | 做法 | 优点 | 代价/风险 | 建议 |
|---|---|---|---|---|
| **A 车机原生双组件** | 原生服务跑协议+媒体，OAP 壳跑 UI，mgu-render 上屏 | 单设备、体验完整、与 Store 一致 | 无线须绕开电台（W3/W4）；四大空白；工作量最大 | **并列一级**（需 M0 支持） |
| **B 伴随设备 + 车机只做收流解码上屏** | SBC 跑 BT/Wi-Fi/认证/解码，H.264 经有线/ENET 送车机 | 绕开全部车机电台互斥；`tools:desktop` 已证协议核心可跑；风险最低 | 多一个设备与供电；ENET 行驶中可用性未知 | **并列一级**（工程最稳） |
| **C HiCar→CarPlay 转换盒** | 不改车机代码，盒子把 HiCar 转 CarPlay 走原厂主屏 | 见效最快、零平台风险 | 放弃仪表；需 Remove patch；依赖盒子型号组合 | 临时/兜底 |
| **D 复用原厂 CarPlay 视频管线接管主屏** | 劫持 carplay 主屏画面替换 | — | 无先例、主屏持有者无证据、carplay 异常终止会整车重启（`waze-on-cluster/README.md:84-85`） | **否决** |
| **E 仪表/HUD 二屏** | cluster-render video layer（`map`0x100/`hud`0x323） | 双屏导航 | 预算 5500 KB/s、>8 MB/s 丢场景，只适合 1088×480 量级；与 Waze on cluster 争槽 | 二期可选 |

---

## 7. 风险登记表

| # | 风险 | 影响 | 概率 | 缓解 | 转向条件 |
|---|---|---|---|---|---|
| R1 | **车机自带热点能否被 HiCar 用**（数据套餐限制、频段、防火墙只放行已知端口） | W1a 不可用，无线要加硬件 | 中 | 首选 W1a：热点已与无线 CarPlay 并存；防火墙用带 `comment` 的 nft 规则放行自有端口（已实证做法）；不行则 W3/W4 | 实测确认热点不可用（或无套餐不开热点）→ W3/W4/有线 |
| R1b | **第三方自建 AP/GO 不可行** | 排除一条路线 | 高（已判定） | 不再尝试自建，直接用 W1a 或外挂电台（W3/W4） | — |
| R2 | **蓝牙栈不可用** | 无线控制通道无着落 | 中高 | M0 探测；W3 USB BT dongle；W4 | 车机 BT 与 dongle 都不可用 → 无线只剩 W4 |
| R3 | **USB dongle 驱动缺失**（btusb/cfg80211） | W3 不可行 | 中 | M0 探测；采购前先确认内核模块与 `lsusb` 结果 | 驱动缺失 → W4 或方案 C |
| R4 | **`/dev/net/tun` 不存在** | 有线数据面须自写用户态 TCP/IP 栈 | 中 | M0 探测；兜底 lwIP/picoTCP（+10~20 人日） | 无 TUN 且不愿加成本 → 有线放弃 |
| R5 | **手机 USB 口被原厂守护占用** | 有线不可行 | 中 | M0 看 `lsusb -t` 与 driver 归属；只在空闲态试验 | 无法 claim → 有线放弃 |
| R6 | **H.264 硬解接口不明** | 视频无法上屏 | 中 | M0 探测 `/dev/video*`/libmfx/libva/libgst/libav；软解 720p 兜底 | 硬解与软解都不行 → 方案 C |
| R7 | **视频通道吞吐不足**（1080p30 ≈93 MB/s，无脏区证据） | 卡顿/发热 | 中高 | 首期 720p30；清晰度协商降档；双缓冲+丢帧；实测 CPU/温度 | 720p30 也不稳 → 方案 B/C |
| R8 | **音频注入无先例** | 无音乐/播报 | 中 | 首选 PulseAudio sink（系统栈已在）；ALSA 兜底；降级显式标注 | 三条都不通 → 音频降级并重估产品 |
| R9 | **`openhc-identity.json` 拿不到** | 无法与真机建连 | 中 | 自有设备正式包提取 / 向维护者索取 | 拿不到 → 项目止于协议研究与框架 |
| R10 | **16 MiB / glibc 2.27 / 自带 crypto 体积** | 放不下或跑不起来 | 中 | 动态链接车机库；旧工具链容器构建；必要时拆分多个 tool 组件 | 超限无法拆 → 改用系统库或 B 方案 |
| R11 | **许可与合规**（GPL 组合、华为私有协议） | 法律风险 | 中 | 新项目 GPL-3.0、注明出处与改动；只做互操作；必要时专业意见 | — |
| R12 | **跨语言重写回归**（唯一基线 641 测试 + 向量） | 隐性协议错、难排查 | 中高 | 向量先行、逐层对齐、真机抓包比对；音频启发式分帧单独回归 | 向量不一致 → 停止上层开发 |
| R13 | ~~**mgu-render 版本缺口**（0.6.12 缺 NV12/整屏触摸区）~~ ⇒ **已关闭** ✓ | — | — | 2026-12-10 复核：车机**已是 0.6.26**，满足 NV12 ≥0.6.24 / 整屏 `touch_area` ≥0.6.25 / 多指 ≥0.6.21 / `grab` 部件 ≥0.6.22 / `alive()` ≥0.6.26 ⇒ **不需要升级** ✓（旧文建议升到 ≥0.6.29 基于一个浅克隆误读 ✗，见 `handoff.md` §11.4）；`catalog.json` 里 app 已声明 `mguNeeds: [renderer]`。**残余**：这几项能力是否真在这台车上可用，仍要上车看（属 §5 的实机验收）| — |
| R14 | **安装期 app manager 崩溃清数据** | 用户 app 数据被清 | 低 | 安装窗口内不重复装卸；按 deploy 的等待机制操作（`deploy/README.md:630-638`） | 出现两次以上 → 暂停上车，改离线 USB 路径 |
| R15 | **固件升级后功能消失** | 用户以为坏了 | 中 | 文档写明：升级后重新 install/Setup；单元与启动项会消失（`deploy/README.md:618-628`） | — |

---

## 8. 工作量与关键决策点

| 阶段 | 人日（**估算**，含不确定性） |
|---|---|
| M0 探测 + 结论 | 1–2 |
| M1 核心骨架（common/nearby/crypto + 向量框架） | 25–40 |
| M2 认证 + dmsdp + 编排器 | 45–70 |
| M3 视频（分帧/解密/硬解/上屏） | 30–50 |
| M4 触摸回控 | 8–15 |
| M5 无线（W1 或 W3；W4 另计 SBC 侧） | 25–45（强依赖 M0） |
| M6 音频（输出 + 麦克风） | 20–40 |
| M7 打包/更新/文档 | 10–18 |
| **A 合计** | **≈165–280** |
| **B 合计**（SBC 侧复用同一套协议移植 + 车机侧收流上屏） | **≈70–120** |

> 这些是**粗估**，不含硬件采购、真机往返等待与合规咨询；M5/M6 的区间主要来自 M0 的未知。

关键决策点（需用户拍板）：

1. M0 之后选 **A（车上跑协议栈）** 还是 **B（伴随设备）**；
2. 若选 A：是否接受 **W3（买 USB BT + Wi-Fi dongle）** 作为无线的现实路线；W1 只在实测共存时启用；
3. 音频若三条候选都断，是否接受"手机出声"的降级形态；
4. 仪表/HUD 二屏是否进一期（建议二期）；
5. 有线是否作为 M1–M2 的加速载体（不影响最终无线的产品目标）。

---

## 9. 立即要做的三件事（都不需要写车机）

1. **跑 M0 只读探测**：用 [`tools/m0-probe.sh`](../tools/m0-probe.sh)（严格只读），执行方式与决策表见 [`docs/m0-probe-guide.md`](m0-probe-guide.md)；
   先跑车机自带的 `node /var/opt/mgu-deploy/mgu-deploy.js check`，再按 12 个分节采集；**输出原样保留**（含时间戳与版本）作为决策与验收证据。
2. **取得 `openhc-identity.json`**：从自有设备的 OpenHC 正式安装包内提取或向维护者索取；同时确认测试手机型号与系统版本。
3. ~~**评估 mgu-render 升级**~~ ⇒ **不需要** ✓（2026-12-10 更正）：车机已是 **0.6.26**，我们全部功能门槛都已满足；**同时已确认 `mgu-deploy 0.8.36`**（≥0.8.36 是反复装/卸的安全前提 ✓）。

> 下一步（等你确认）：给我 M0 输出，我把本设计收窄成"选定路线 + 实施版里程碑"；或直接开始 **M1**（纯离车：`common` + `nearby` + 向量回归框架，不接触车辆）。

---

## 10. v2 变更记录（相对 v1）

| 变更 | 原因（复核条目） |
|---|---|
| 删除"W2 手机开热点、车机做 station"，改为 W1/W3/W4 并说明协议方向 | OpenHC 无线只有 `HOTSPOT`/`DIRECT`，连接串由车机发手机（复核 P0-1） |
| M0 增加 `/dev/net/tun`、`libssl` 版本、`pactl` sink/source、renderer 版本 caps、dongle 驱动相关探测 | 原稿把 TUN 与 OpenSSL 当既有能力（复核 P0-2） |
| 新增 §6.1 与 `prior-art` 通路 5 的差异论证；A/B 并列一级 | 原稿未回应"不推荐"结论（复核 P0-3） |
| 音频改为"系统栈 PulseAudio 有证据、注入无证据"，候选顺序改 PulseAudio 优先 | 原稿"零证据"被 PulseAudio 否证（复核 P0-4） |
| §4.6 数字改为 5500 KB/s 预算 / 11.5 MB/s 链路 / >8 MB/s 丢场景，1080p30≈93 MB/s 标为 UNKNOWN | 原稿把 23 MB/s 当"已验证上限"（复核 P0-5） |
| §4.10 修正 `service`/`preload` 位置（`mgu-repo.json` `tools[]`），补 id 冲突、离线 USB、卸载依赖拒绝、rollback 限 tool、固件升级 Setup、app manager 清数据 | 原稿字段位置错误且缺约束（复核 P0-6） |
| §5 M1/M3/M4/M5/M6/M7 全部改为可测量判据 | 原稿判据主观（复核 P0-6） |
| 新增 `tools/m0-probe.sh` 与 `docs/m0-probe-guide.md` | 让 M0 可执行 |

### v3（针对"车机自带蓝牙和 WiFi 能不能用"的追问）

| 变更 | 依据 |
|---|---|
| 推翻 v2 的"车机自带电台不能用于无线"：改为 **W1a 用车机自带热点（首选）** | `mgu-uplink/carwpa.go:3-10`：`wlan0` 空闲，车机热点与无线 CarPlay 都是车机 supplicant 下的 P2P GO，已在共存 |
| 明确 **W1b 第三方自建 AP/GO 不可行**（不是"抢台"，而是没有接口空间） | `carwpa.go:8-10` "the chip has no room for another interface" |
| 新增两条能力：车机 supplicant 的 **D-Bus 接口第三方可用**、**热点接口上可加 nft 放行规则** | `carwpa.go:6-7,11-13`；`waze-on-cluster/patch/logs_fw.js:14-31` |
| 风险表 R1 改写，新增 R1b；蓝牙仍是 W1a 的唯一未知项 | 见 §7 |

## 附录 A：证据索引

| 主题 | 报告 | 关键锚点 |
|---|---|---|
| OpenHC 模块/边界/密码学/风险 | `recon/openhc-portability.md` | §0 一页结论、§1 模块清单、§2 边界、§3 加密编解码、§6 对比表、§7 R1–R5 |
| MGU 运行时/部署/显示/音频/蓝牙/网络/输入 | `recon/mgu-platform.md` | §1 运行环境、§2 工具约束、§3 显示与视频、§4 音频、§5 网络外设、§6 输入、§7 安装更新、§9 能力矩阵、§10 unknown、§11 探测命令 |
| 投屏先例/上屏通路/仪表/通路 5 结论 | `recon/prior-art.md` | §1.5–1.7、§3 仪表预算、§5 通路 1–6、§6 差异、§7 实机确认点、§8 结论 |
| 本文档的独立复核 | `recon/design-review.md` | P0 六项 + 23 条事实问题 |

## 附录 B：术语

| 术语 | 含义 |
|---|---|
| MGU | BMW iDrive 7/8 的主机（Media Graphics Unit），本方案目标为 iDrive 7 |
| OAP | Online App Platform：车机的 JS 应用形态（`oap-sdk` + `rhmiData/`） |
| donor | 车机上原有的 BMW 应用包，用于现场生成 `oap-sdk` 模块或充当入口点 |
| mgu-render | 第三方渲染器工具，接管/叠加屏幕绘制，自带视频通道 |
| NTB16 | 华为 USB 网络的数据链路组帧格式（OpenHC 在用户态实现） |
| hisight / dmsdp / nearby | OpenHC 的三个协议层：投屏控制与视频、设备会话、近场发现与配对 |
| SPEKE | 基于口令的认证密钥交换（3072 位 MODP），OpenHC 中需自实现 |
| W1/W3/W4 | 本方案的无线子路线：车机自带电台 / USB 双 dongle / 伴随设备（原 W2 已删除） |
