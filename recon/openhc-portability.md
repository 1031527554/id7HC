# OpenHC 协议核心可移植性分析

- 分析对象：`hicar-id7/src/OpenHC`（下称 `OpenHC/`，下文所有 `path:line` 均相对该目录）
- 只读分析，未修改任何 OpenHC 源码；统计口径：非空行数（`pwsh` 逐文件 `Get-Content | Where-Object { $_.Trim() -ne '' }`）
- 采集时间：2026-11-26
- 上游版本：`app/build.gradle.kts:48-49` → `versionCode = 300`、`versionName = "0.3.0"`
- 许可证：GPL-3.0-only（`README.md:174`）

---

## 0. 一页结论

| 问题 | 结论 |
|---|---|
| core 是否脱离安卓 | **是**。167 个 `core/**/*.kt` 中 `android.` 零命中；构建期用 Animal Sniffer + Android API 23 签名强校验（`build.gradle.kts:33-40`、`gradle/libs.versions.toml`） |
| 可移植的「纯逻辑」规模 | core main **94 文件 / 16,477 非空行**；core test **73 文件 / 14,427 非空行 / 641 个 `@Test`** |
| 必须重实现的边界 | 只有 4 组类型：会话 I/O 动作+回调、`AccessUnitSink`（视频）、`AudioStreamListener`/`MicStreamListener`（音频）、`TrustStore` + 时钟/随机注入；**core 不定义日志接口** |
| 能拿到裸 H.264 吗 | **能**，`AccessUnit` 就是 Annex-B 一帧（`core/hisight/.../AccessUnit.kt:4`），但 RTP 分帧 + PES 重组必须自己写（`VideoDepacketizer.kt`，342 行） |
| 有 TLS/DTLS 吗 | **没有**。全仓无 `SSLContext`/`SSLSocket`；唯一 TLS 字样是 ADB 握手探测 `AdbClient.Access.TLS_ONLY`（`core/common/.../AdbClient.kt:37,54`），不建立 TLS |
| tools:desktop 能跑完整会话吗 | **能跑有线全流程到 H.264 落盘**，但 USB 拉起（发 carInfo、配网卡 IP）不在程序内，需要外部脚本（`tools/desktop/README.md:6-7,68-69`） |
| 最大阻塞 | MGU 的 oap/Node 环境拿不到 USB gadget/NCM 与 TUN，而这两样是有线通路的物理前提；其次是 `openhc-identity.json` 不随源码发布 |
| 建议目标 | **混合**：C/C++ 原生 root service 做 USB/NTB16/TUN + 媒体解码，协议层可留在 JS；若必须单语言，选 **C/C++** |

---

## 1. 模块清单

### 1.1 `core/*` 六个子模块

| 模块 | 职责（证据） | main 文件 | main 非空行 | test 文件 | `@Test` |
|---|---|---|---|---|---|
| `core/common` | 字节读写（`ByteReader`/`ByteWriter`）、CRC16-ARC、`Ea` 转义、`JsonCodec`、UTF-8、Base64、Hex、AES-CTR/CFB、ADB 协议族、身份资产解析 | 18 | 1,179 | 12 | 69 |
| `core/nearby` | carInfo 91 字节、配对二维码、BLE 广播载荷与 GATT 布局、控制帧格式与帧加密、无线消息（RFCOMM 子通道、数据通道、WiFi 组网） | 20 | 2,196 | 13 | 127 |
| `core/auth` | HiCar 认证外层 JSON（`oper_type` 1/3）、OpenHarmony deviceauth_lite 的 Kotlin 移植（PAKE + STS）、`TrustStore` | 11 | 2,030 | 8 | 58 |
| `core/dmsdp` | 设备会话：能力交换、服务通告、加密切换、保活、时间同步应答、文件分享、扬声器与麦克风数据会话 | 20 | 5,453 | 17 | 192 |
| `core/hisight` | 投屏控制 RTSP、视频 TCP 分帧 + RTP 解包 + PES 重组 + AES-CTR 解密 → H.264 ES、回控（触摸/按键/媒体键） | 13 | 2,145 | 10 | 66 |
| `core/session` | 编排器（`ReceiverSession` / `WirelessReceiverSession`）、动作/事件类型、`SocketRunner`（java.net 阻塞 I/O） | 12 | 3,474 | 13 | 129 |
| **合计** | | **94** | **16,477** | **73** | **641** |

职责证据：
- `core/common`：`core/common/src/main/kotlin/.../common/` 下 `codec/`、`crypto/`、`identity/`、`adb/` 四个子包（目录树）；`IdentityAssets.parse` 在 `core/common/.../identity/IdentityAssets.kt:100`
- `core/nearby`：`core/nearby/README.md:1-13`（carInfo / 二维码 / BLE+GATT / 控制帧 / 无线消息）
- `core/auth`：`core/auth/README.md:3-8`
- `core/dmsdp`：`core/dmsdp/README.md:1-21`
- `core/hisight`：`core/hisight/README.md:3-8`
- `core/session`：`core/session/README.md:8-14`

依赖关系（`docs/ARCHITECTURE.md:45-50`、`settings.gradle.kts:25-46`）：
`core:session → {nearby, auth, dmsdp, hisight} → core:common`；`platform → core:common + core:hisight + core:nearby`；`app → platform + core:session`；`tools:desktop → core:session`（唯一）。

### 1.2 `platform/*` 各包职责范围

main 共 **81 文件 / 11,678 非空行**（不含 `src/test`、`src/debug`、`src/testDebug`）。

| 子包 | 文件 | 非空行 | 职责范围（证据） |
|---|---|---|---|
| `media` | 38 | 5,750 | 视频 `MediaCodec` 硬解上屏（`VideoDecoder.kt:107` 实现 `AccessUnitSink`）、SPS 解析、帧缓存与上屏节拍、触摸换算；音频 `AudioTrack` 播放、抖动队列、AAC 配置、音频焦点策略；车机麦克风采集与 AAC 编码、媒体键会话 | `platform/README.md:9,132-256` |
| `wifi` | 9 | 2,141 | 车机本地热点申请/回收与规则、WiFi 状态、MAC 文本整理 | `platform/README.md:11,66-87` |
| `bluetooth` | 8 | 1,295 | 经典蓝牙 RFCOMM 服务端/客户端/通道号读取、BLE 广播、GATT 服务端、补 LE 配对入口 | `platform/README.md:10,52-130` |
| `net` | 12 | 1,264 | USB 网卡数据面：NTB16 组帧/拆帧、以太网/ARP/IPv4 最小处理、`VpnService` TUN 与系统 TCP 栈对接 | `platform/README.md:8`；`platform/.../net/Ntb16.kt`、`NcmDataPath.kt`、`TunInterface.kt` |
| `usb` | 13 | 1,190 | 识别华为手机、申请 USB 权限、发 carInfo 控制传输、抢占网卡接口 | `platform/README.md:7`；`platform/.../usb/HuaweiPhone.kt`、`NcmUsbLink.kt`、`WiredSession.kt` |
| `log` | 1 | 38 | 替代 `android.util.Log`，输出到 `Sink`（`platform/log/Log.kt:12-21`）——**注意：core 完全不使用它** |

---

## 2. core ↔ platform 边界：移植的「必须重实现」清单

core 不定义任何 I/O 抽象，只定义**数据结构 + 回调用例 + 纯函数**。因此边界不是「一组接口」，而是 4 组类型：

### 2.1 会话 I/O 面（执行器侧，必须提供等价运行时能力）

`core/session/.../SessionOutput.kt` 定义 7 个动作，全部由调用方执行：

| 动作 | 构造签名 | 行 |
|---|---|---|
| `Listen` | `(id: Int, channel: SessionChannel, host: String, port: Int, acceptId: Int, requireLocalHost: String?)` | `SessionOutput.kt:65-72` |
| `Connect` | `(id, channel, host, port)` | `:77` |
| `Write` | `(id, bytes: ByteArray)` | `:82` |
| `Close` | `(id)` | `:87` |
| `OpenUdp` | `(id, channel, localHost, remoteHost, remotePort)` = bind 临时端口 + connect | `:95-101` |
| `BindUdp` | `(id, channel, localHost, localPort)` = bind 固定端口、不 connect | `:110-115` |
| `SendDatagram` | `(id, bytes)` | `:120` |

执行结果按 10 个方法交回编排器（`core/session/.../SessionLogic.kt:10-46`）：
`start(nowMillis)`、`onListening(id, port, now)`、`onAccepted(id, remoteHost, now)`、`onConnected(id, now)`、`onData(id, data, offset, length, now)`、`onDatagram(...)`、`onClosed(id, now)`、`onIoError(id, message, now)`、`onTick(now)`、`stop(now)`。
约束：**单线程串行调用、非线程安全、时间一律单调毫秒参数**（`SessionLogic.kt:7-8`）；`data` 缓冲区在返回后可被复用、实现方不得保留（`:29,32`）。

通道枚举 `SessionChannel` 10 项（控制/认证/设备会话/设备控制/保活/投屏控制/视频/回控/音频/麦克风）见 `SessionOutput.kt:15-45`。
平台侧真正的实现者是 `core/session/.../SocketRunner.kt`（java.net 阻塞 I/O，`:3-16` 导入、`:554-555` 每资源一线程），**不是 platform** —— 移植时这一层等于「Node/原生 socket 运行时 + 线程模型」。

### 2.2 视频 sink

```kotlin
fun interface AccessUnitSink { fun onAccessUnit(unit: AccessUnit) }   // core/hisight/.../AccessUnit.kt:95-97
```
`AccessUnit` 语义（`AccessUnit.kt:4-41`）：Annex-B 一帧（带起始码）、`data/offset/length` 缓冲**回调期间有效且被复用**、`rtpTimestamp`、`pts90k`、`presentationTimeUs = pts90k*100/9`、`firstSequence/lastSequence`、`gapBefore: VideoGap?`、`copyBytes()`、`nalTypes()`。

实现者：
- `platform/.../media/VideoDecoder.kt:107`（`: AccessUnitSink, Closeable`）
- `app/.../connection/ConnectionController.kt:472`、`app/.../wireless/WirelessController.kt:1057`（转发 sink）
- `tools/desktop/.../VideoFileSink.kt:15`

### 2.3 音频 sink

```kotlin
interface AudioStreamListener {                    // core/dmsdp/.../audio/AudioStream.kt:367-382
    fun onAudioEvent(event: AudioEvent) {}
    fun onAudioRawData(stream: AudioStreamInfo, data: ByteArray, offset: Int, length: Int) {}
    fun onAudioPacket(packet: AudioPacket) {}      // AudioPacket 带 bus/usage/route
}
interface MicStreamListener { fun onMicEvent(event: MicEvent) {} }   // core/dmsdp/.../audio/MicStream.kt:171-179
```
两者都提供 `NONE` 空实现（`AudioStream.kt:377-381`、`MicStream.kt:174-178`）；回调在协议线程同步调用、异常被吞成诊断（`AudioStream.kt:363-366`）。
实现者：`app/.../audio/AudioOutput.kt:50`、`app/.../audio/MicInput.kt:34`；`core/session/.../Layers.kt:117-118` 默认注入 `NONE`。

### 2.4 存储注入

`core/auth/.../TrustStore.kt`：core 只给接口 + `InMemoryTrustStore`（`:149`）+ 版本化字节格式 `TrustStoreCodec.kt`；落盘与私钥保护由外部实现。
实现者：`app/.../trust/FileTrustStore.kt:30`、`tools/desktop/.../FileTrustStore.kt:25`。

### 2.5 时钟 / 随机 / 时区注入

全部集中在 `ReceiverConfig`（`core/session/.../ReceiverConfig.kt`）：

| 注入点 | 签名 | 行 |
|---|---|---|
| 随机源 | `val random: SecureRandom = SecureRandom()` | `:52` |
| 墙上时钟 | `wallClock: () -> Long = { System.currentTimeMillis() }` | `:54` |
| 时区 | `timeZone: TimeZone = TimeZone.getDefault()` | `:56` |
| 首次配对码 | `pin: String? = null` | `:58` |
| 认证外层版本 | `authEnvelopeVersion: String`（仓库里不写，调用方给） | `:37` |
| 单调时间 | 一律以 `nowMillis` 参数传入 | `SessionLogic.kt:18-45` |

各层都吃同一个 `SecureRandom`：`NearbySession(..., config.random)`（`Layers.kt:121`）、`HiCarAuthSession(..., config.random)`（`:127`）、`DmsdpSession(..., config.random, ...)`（`:135`）、`HiSightReceiver(..., config.random, sink, config.timeZone)`（`:158`）。

> **移植要点**：`SecureRandom` 与 `TimeZone` 是 **JVM 类型**，不是接口 —— 移植时必须换成目标语言的 RNG/时区类型，并保持「确定性随机序列可注入」以便回放向量（`core/auth/README.md:46-47` 明确靠注入同一序列做逐字节比对）。
> 投屏控制消息的 `Date` 头只用墙上时钟（`core/hisight/README.md:16`），与单调时钟分离。

### 2.6 日志

**core 没有日志接口**：诊断以事件形式交出（`SessionEvent.Diagnostic`，`SessionOutput.kt:210`；`DmsdpEvent.Note/AudioNote`；`HiSightOutput.Note`，`HiSightOutput.kt:70-73`），由调用方决定写哪。`platform/log/Log.kt` 是安卓专用件，不在 core 边界上。移植时日志可自由设计，不影响协议。

### 2.7 分层内部接口（参考，不必逐字对应）

`core/session/.../Layers.kt:28-112` 定义 `Layers` / `NearbyLayer` / `AuthLayer` / `DmsdpLayer` / `HiSightLayer`（均 `internal`），生产实现 `ProductionLayers`（`:115-175`）把各层会话对象包一层。这是「层间交接契约」，移植时建议保留同样的划分以复用 641 个测试的断言结构。

---

## 3. 加密 / 编解码

### 3.1 密码学原语与协议（全部为自建协议，无 TLS/DTLS）

| 原语 | 用途 | 实现/证据 |
|---|---|---|
| SHA-256 | deviceId、服务身份摘要、签名前摘要、PhoneRef | `core/common/.../identity/DeviceId.kt:54`；`TrustStore.kt:10`；`AuthCrypto.kt:18-24`；`SpeakerPlan.kt:37` |
| HMAC-SHA256 | nearby 帧密钥派生、HiChain 确认值 | `AuthCrypto.kt:26-35`；`NearbyFrameCipher.kt:70-72`；`KeyAgreement.kt:111` |
| HKDF-SHA256（RFC 5869） | 会话密钥派生（`hichain_*` info 串） | `AuthCrypto.kt:37-56`；`KeyAgreement.kt:145,164,239-242` |
| AES-128-GCM（tag 16，带 AAD） | 认证消息机密性+完整性 | `AuthCrypto.kt:58-82` |
| AES-128-CTR（计数器自实现，128 位大端进位） | dmsdp 控制连接全程、音频/视频载荷、回控包 | `core/common/.../crypto/AesCtr.kt:9-22,30`；dmsdp/hisight 各有薄封装（`core/dmsdp/AesCtr.kt`、`core/hisight/.../crypto/AesCtr.kt`） |
| AES-128-CFB128 | nearby 控制帧载荷（每帧独立密钥/IV） | `core/common/.../crypto/AesCfb.kt:8,15`；`NearbyFrameCipher.kt:11-16` |
| X25519（RFC 7748） | STS 免码认证的临时密钥协商 | `AuthCrypto.kt:179-195`；`KeyAgreement.kt:239-242,276-280` |
| Ed25519（RFC 8032） | 长期身份签名/验签 | `AuthCrypto.kt:150-177`；`KeyAgreement.kt:192` |
| MODP DH 3072/2048（RFC 3526）+ `BigInteger.modPow` | 首次配对 PAKE（SPEKE）：基点 = HKDF(PIN,…)² mod p | `AuthCrypto.kt:84-148`；`KeyAgreement.kt:108-111` |

其它事实：
- 会话密钥 **16 字节**，由认证层产出后复制给 dmsdp 与 hisight，编排器随即清零自己那份（`docs/ARCHITECTURE.md:108`）。
- 依赖 **BouncyCastle bcprov-jdk18on 1.79**，只用轻量 API（老安卓无 X25519/Ed25519 曲线）：`core/auth/build.gradle.kts:9-10`；版本在 `gradle/libs.versions.toml`（`bouncycastle = "1.79"`）。
- nearby 帧密钥派生链（`NearbyFrameCipher.kt:11-16`）：`h1 = rol3(constA) XOR constB` → `H = ror5(h1) XOR rootKey` → `E = HMAC-SHA256(H, seed)` → `key=E[0,16)`、`IV=E[16,32)`。三段材料全部来自 `openhc-identity.json`，**代码里不写常量**（`core/nearby/README.md:13`）。
- HiChain 消息/错误码移植自 OpenHarmony `security_device_auth`（Apache-2.0），文件头保留声明：`docs/THIRD_PARTY_NOTICES.md:23-25`、`core/auth/README.md:51-54`。
- **TLS/DTLS：无。** 全仓 `grep SSLContext|SSLSocket|DTLS` 零命中；`TLS_ONLY` 只在 ADB，见 `core/common/.../adb/AdbClient.kt:37,54`。

### 3.2 H.264：能拿到裸 Annex-B，但分帧要自己写

- **输出形态**：`AccessUnit` 就是「已解密的 H.264 访问单元（一帧，Annex-B 格式，带起始码）」（`AccessUnit.kt:4`）；`nalTypes()` 直接扫 `00 00 01` / `00 00 00 01` 起始码并按 `&0x1F` 取 NAL 类型（`AccessUnit.kt:49-69`）。
- **输入形态**：视频连接是 TCP，流上格式为 `BE32 RTP 包长 ‖ RTP 包`（`VideoDepacketizer.kt:10`）；RTP 载荷按 marker 拼成 PES，**PES 头是明文**，其后的 ES 是 `IV16 ‖ AES-CTR 密文`（`:11`）。即：**不能直接拿到 NAL，必须先做 RTP 解包 + PES 重组 + 逐帧解密**。
- 复杂度：`VideoDepacketizer.kt` 342 行；只在变长 RTP 头暂存小数组，CSRC/扩展按计数跳过，PES 与 ES 两块缓冲复用、上限 10 MiB（`:13-15`）；序号在 64999 后回 0 而非 65535（`:22`）；序号跳变不判失败（手机拥塞时会整批丢 P 帧），但要丢半帧并从下一个 PES 起始码重新同步（`:17-20`），跳变信息随下一帧以 `gapBefore` 交出（`AccessUnit.kt:72-92`）。
- 解码/上屏**不在 core**：core 只交 ES，`platform/media/VideoDecoder.kt` 用 MediaCodec 硬解并做上屏节拍（`FrameCache`/`FramePacer`/`VsyncGrid`/`DisplayTiming`），SPS 尺寸解析在 `platform/media/H264Sps.kt`，Annex-B 拼接工具在 `platform/media/AnnexB.kt`（`platform/README.md:132-179`）。
- 关键限制：协议里没有「立即发关键帧」的消息，丢帧后只能等下一个 GOP，所以应用按约 2 秒声明 GOP（`platform/README.md:160`）。

### 3.3 音频：编码、RTP 载荷类型、载体

| 项 | 事实 | 证据 |
|---|---|---|
| 编码 | PCM(16bit) 或 AAC-LC；SETUP `Codec` 头 0=PCM、1=AAC | `core/dmsdp/.../audio/AudioStream.kt:19-23` |
| AAC 帧粒度 | 每包 1024 采样 | `AudioStream.kt:19-20` |
| 实际编码判定 | 以载荷为准（合法 ADTS 头 → AAC，否则 PCM），不看车机要什么 | `core/dmsdp/README.md:86` |
| 下行 RTP PT | 未固定声明；按 SSRC 分路（低 16 位 = 1000+路号，高 16 位 = 安卓 `USAGE_*`） | `core/dmsdp/README.md:33` |
| 上行（麦克风）RTP PT | **PCM PT=0**，一包最多 4096 字节、每片 ≤1024 字节、最后一片 marker；**AAC PT=96**，一帧一包并置 marker | `core/dmsdp/README.md:121-123` |
| 上行 SSRC | 固定 `0x0000044C` | `core/dmsdp/README.md:120` |
| 上行载荷外壳 | `0xAB ‖ 长度 BE16（含 IV）‖ IV16 ‖ AES-128-CTR(sessionKey)(RTP)` | `core/dmsdp/README.md:119-120` |
| 上行时间戳 | 90 kHz，取手机时间同步估计，无则本机时钟 | `core/dmsdp/README.md:121` |
| 传输 | TCP（自定义帧）或 UDP（一报一帧，外壳与 TCP 相同） | `core/dmsdp/.../DmsdpOutput.kt:79-88` |
| TCP 分帧 | **未确定**，启发式试 4 种帧头 × 2 种内容，需连续 3 个 RTP 包自洽才认；识别不出转原始模式且不抛异常 | `core/dmsdp/README.md:82-90`（实现 `AudioDepacketizer.kt`，825 行） |
| 数据端口协商 | 车机监听偶数 P（20000～59998 随机），SETUP 写 `client_port=P--1`（`-1` = 不建 RTCP） | `core/session/README.md:42-45` |
| 麦克风端口协商 | 手机发 SETUP，车机开监听后在 200 里给 `server_port=S--1`，数据由车机流向手机 | `core/dmsdp/README.md:110-112` |
| 车机侧重采样/解码 | PCM 直接 `AudioTrack`；AAC 用 `MediaCodec`（无 ADTS 头时按 48k 双声道配置） | `platform/README.md:186-206` |
| 麦克风采集 | 20 ms 一块、16bit 小端交错；AAC 时经 `MicAacEncoder` 出 ADTS | `platform/README.md:241-255` |

> 移植含义：音频侧没有标准容器可依赖（不是 RFC 6184 / 不是标准 RTP over TCP），**分帧与编码判定都是启发式、且注释明确写「TCP 上的分帧还没有确定的说法」**（`core/dmsdp/README.md:82`）。这是最容易在重写中丢精度的一块。

---

## 4. 依赖可移植性

### 4.1 core 严格无 `android.*`

- 对 `core/**/*.kt`（167 文件）检索 `android\.` → **0 命中**。
- 构建期双重保证：Animal Sniffer 插件 + `net.sf.androidscents.signature:android-api-level-23:6.0_r3` 只校验 main 源集（`build.gradle.kts:33-40`；`gradle/libs.versions.toml`）。
- 设计声明：`settings.gradle.kts:25`「协议核心：纯 Kotlin/JVM，不依赖安卓，可在电脑上直接跑测试」；`docs/ARCHITECTURE.md:52`「只处理字节；收发、计时由调用方注入」；`README.md:155`。
- 产物：Java 11 字节码（`build.gradle.kts:17-25`），测试用 JUnit 4（`:27`）。

### 4.2 core 用到的 JVM 标准库 / 并发原语（移植成本清单）

| 类别 | 具体 API | 出现位置（示例） |
|---|---|---|
| 密码 | `java.security.MessageDigest`、`SecureRandom`、`KeyPair/RSAPublicKey`；`javax.crypto.Cipher`、`Mac`、`GCMParameterSpec`、`SecretKeySpec` | `core/auth/.../crypto/AuthCrypto.kt:6-11`；`core/common/.../crypto/AesCtr.kt:4-6`；`core/common/.../adb/AdbClient.kt:9-11` |
| 大整数 | `java.math.BigInteger.modPow`（3072/2048 位） | `AuthCrypto.kt:5,92-147` |
| I/O | `ByteArrayOutputStream`、`IOException`、`InputStream`/`OutputStream`（ADB） | `core/auth/.../AuthJsonFramer.kt:5`；`core/common/.../adb/AdbClient.kt:4-8` |
| 网络（仅 session 执行器） | `Socket`、`ServerSocket`、`DatagramSocket`、`InetAddress`、`InetSocketAddress` | `core/session/.../SocketRunner.kt:3-11` |
| 并发 | `Thread`、`synchronized`、`@Volatile`、`ArrayBlockingQueue`、`LinkedBlockingQueue`、`CountDownLatch`、`TimeUnit`、`AtomicBoolean` | `SocketRunner.kt:12-16,141-162,554-555`；`core/hisight/.../HiSightReceiver.kt:81,95-241`（三把锁） |
| 工具 | `java.util.UUID`、`TimeZone`、`Calendar`、`Locale`、`ArrayDeque`、`java.text.Normalizer` | `core/session/.../WirelessReceiverSession.kt:16`；`core/hisight/.../control/RtspTemplates.kt:3-5`；`core/dmsdp/.../IncomingFileTransfer.kt:12-13` |
| 序列化 | `kotlinx.serialization.json`（`core:common` 通过 `api` 暴露，全 core 可用） | `core/common/build.gradle.kts:8`；`IdentityAssets.kt:4-8` |
| 协程 | **零**。core 没有任何 `kotlinx.coroutines` 引用；`kotlinx-coroutines-core` 只被 `app` 使用（`app/build.gradle.kts` dependencies） | 检索结果 |
| 平移性 | `org.bouncycastle.math.ec.rfc7748.X25519` / `rfc8032.Ed25519`（唯一非 JDK 运行期依赖，仅 `core:auth`） | `AuthCrypto.kt:3-4`；`core/auth/build.gradle.kts:10` |

对两个目标语言的直接含义：
- **Node.js 8.16.2**：`crypto` 提供 SHA-256/HMAC/AES-GCM/AES-CTR/AES-CFB；**缺** BigInt（无原生 3072 位模幂）、X25519/Ed25519（Node 12+）、`crypto.hkdf`（Node 15+）、Worker threads（Node 10+）。需要引入纯 JS 实现（如 tweetnacl 做 X25519/Ed25519、bn.js 做 MODP）或自己写 HKDF——都是小工作量，但都是**供应链新增依赖**。
- **C/C++**：OpenSSL/libsodium 全覆盖（X25519/Ed25519/AES-GCM/CTR/CFB/HMAC/HKDF/BN_mod_exp），这一块反而是两者中最省力的。

### 4.3 Gradle 模块与测试情况

- 模块清单：`settings.gradle.kts:25-46` → `:core:common`、`:core:nearby`、`:core:auth`、`:core:dmsdp`、`:core:hisight`、`:core:session`、`:platform`、`:app`、`:tools:desktop`、`:tools:btprobe`。
- **core 有完整单元测试**：73 文件 / 641 `@Test`，纯 JVM 无需安卓（`settings.gradle.kts:25`；JUnit 4 配置 `build.gradle.kts:27`）。分布：common 12/69、nearby 13/127、auth 8/58、dmsdp 17/192、hisight 10/66、session 13/129。
- 行为基线向量（重写时应当直接拿来做验收）：
  - `core/auth/src/test/resources/.../accessory-vectors.json` — 由 OpenHarmony C 实现注入确定性随机数产出，逐条对照（`core/auth/README.md:43-49`）
  - `core/hisight/src/test/resources/hisight-vectors.json` — 控制帧/视频访问单元/回控包逐字节（`core/hisight/README.md:29-31`）
  - `core/session/src/test/resources/session-vectors.json`
- 其它模块测试：platform 31 文件/287 `@Test`（含 24 个纯逻辑测试，`platform/README.md:13-14`）、app 30/248、tools:desktop 3/9、tools:btprobe 1/8。
- **tools:desktop 能做什么**：`application` 插件、`mainClass = io.github.gcbond.openhc.tools.desktop.MainKt`、唯一依赖 `core:session`（`tools/desktop/build.gradle.kts:3-15`）；能力见第 5 节。

---

## 5. tools/desktop 现状

### 5.1 能跑到哪一层

**能在 PC（macOS/Linux）的 JVM 上直连真手机跑完整有线会话，从控制通道一直到 H.264 落盘**：
`tools/desktop/README.md:3`（完整有线投屏会话，视频写 H.264 文件）、`:57-72`（一次运行的全过程：读身份 → 生成 carInfo → 先开控制监听 → 外部 USB 拉起 → 控制通道 → 认证 → 设备会话 → 投屏 → 收视频 → 结束时 TEARDOWN 与统计）、`:82-91`（输出与退出码：收到帧 0、参数失败 1、无画面 2）。
实现上就是 `ReceiverSession` + `SocketRunner`（`tools/desktop/.../Main.kt:67-68,81`），所以**验证的是 core:session 以下的全部协议层**。

### 5.2 需要什么外部通路

| 通路 | 谁负责 | 证据 |
|---|---|---|
| USB 控制传输发 91 字节 carInfo（请求类型 0x40、请求 0x34、值 0、索引 0xA0） | **外部脚本，不在程序内** | `tools/desktop/README.md:6-7,68-69`；`core/nearby/README.md:19-21` |
| 手机切成 USB 网卡后，给 PC 侧网卡配 `--ip/24` | **外部脚本**（维护者自己的脚本） | `tools/desktop/README.md:6-7,69` |
| 控制监听（通配 `0.0.0.0` + 本端地址筛选） | 程序内 | `tools/desktop/README.md:74-80` |
| NTB16 组帧/拆帧 + ARP 应答 + TUN 接系统 TCP 栈 | **程序内没有** → PC 上依赖操作系统自带 USB 网卡驱动 | `docs/ARCHITECTURE.md:10`；`platform/README.md:8`（该实现只存在于 `platform/net` 与 `platform/usb`） |

即：PC 上跑得通的前提是「OS 直接认这块 NCM 网卡、并且能手动配 IP」。这正是 Android 上要写 `VpnService` 的原因（`platform/README.md:16-45`），PC 上换成了系统网络栈。

### 5.3 离车能验证到哪一层

- **有真手机 + 一条能配 IP 的 USB 网卡**：验证到「视频帧落盘 + 帧数/关键帧/首帧耗时统计」（`tools/desktop/README.md:84-88`），即协议层全部。不解码、不上屏（`VideoFileSink` 只写 Annex-B）。音频/麦克风未接（`Main.kt:67` 只传 `video`，`audio`/`mic` 走默认 `NONE`，见 `Layers.kt:117-118`）。
- **没有真手机**：只能跑 core 的 641 个 `@Test` 与三个向量文件；仓库里**没有**抓包回放夹具（只有合成向量），所以「离线端到端回放」目前不存在，想离线验证必须自己造夹具。
- Android 专属部分（USB 权限、VpnService、MediaCodec、蓝牙、WiFi）desktop 一概不覆盖。

---

## 6. 移植对比表

工作量以「已熟悉该协议栈的 1 名工程师」计（人日），含对照测试。参照规模：core main 16,477 非空行，core test 14,427 非空行。

### 6.1 分层工作量

| 层 | (a) Node.js 8.16.2（MGU 的 oap） | (b) C/C++ 原生 root service | (c) 混合（原生媒体/USB + JS 协议/UI） |
|---|---|---|---|
| L1 `core/common`（字节/编码/ADB） | 8–12 | 8–12 | 8–12（JS 或原生皆可） |
| L2 `core/nearby`（帧/密钥/carInfo/无线消息） | 15–22 | 15–22 | 15–22 |
| L3 `core/auth`（PAKE+STS+JSON 外层，含逐字节向量） | 15–25（tweetnacl + bn.js + 自写 HKDF） | 8–12（OpenSSL 现成） | 15–25（JS） |
| L4 `core/dmsdp`（含启发式音频分帧 825 行） | 22–35 | 22–35 | 22–35 |
| L5 `core/hisight`（RTSP + RTP/PES + 回控） | 18–28 | 18–28 | 18–28 |
| L6 `core/session`（编排 + socket 运行时） | 15–25（Node 事件循环 + 自建定时/背压） | 12–20（epoll/线程） | 15–25 |
| 向量/回归对齐（641 `@Test` → 等价套件） | 25–40 | 25–40 | 25–40 |
| USB 主机 + NCM/NTB16 + ARP + TUN | **不可行**（oap 沙箱无 USB/TUN）→ 必须原生 helper 20–35 | 25–40（libusb + TUN） | 25–40（原生） |
| 蓝牙 RFCOMM / BLE / WiFi 热点（无线路径） | **不可行** → 原生 15–30 | 20–35 | 20–35（原生） |
| H.264 解码上屏 | 不可行（无解码器）→ 交原生渲染器 10–15 | 20–35（FFmpeg/V4L2 或对接 MGU 渲染） | 10–20（对接 `mgu-render` video） |
| AAC 解码 / PCM 播放 | 不可行 → 原生 8–12 | 10–15 | 10–15 |
| 管道协议定义与联调（仅混合） | — | — | 10–15 |
| **合计** | **≈140–220（且仍缺 USB/媒体）** | **≈180–280** | **≈175–275** |

### 6.2 风险与建议

| 目标 | 主要风险 | 建议 |
|---|---|---|
| (a) Node 8.16.2 | ① Node 8 太老（无 BigInt/X25519/Worker/TUN）；② oap 沙箱大概率不给 USB gadget 与 TUN；③ 单线程 + 老 V8 GC 抖动影响 30fps 分帧与上屏节拍；④ 新增 tweetnacl/bn.js 供应链依赖；⑤ oap-sdk 本身不可再分发，必须来自车机（`mgu-store/docs/PUBLISHING.md:23-24,92-94`） | 只把**协议层**放 JS；USB/NTB/TUN/媒体一律原生 |
| (b) C/C++ 原生 | ① 一次性重写 16.5k 行协议核心，内存/并发/字符串处理是最容易出错处（原实现刻意零分配复用缓冲，重写要保留这个设计）；② 需要 root 与设备节点权限；③ 无线路径还要重写蓝牙/WiFi 适配 | 若目标是「一台车、长期可用」的最稳路径：选它 |
| (c) 混合 | ① 管道协议是新增接口面，要定义帧边界、背压、错误传播；② 两边都要各自跑一份各自语言的测试，641 个测试无法直接复用；③ 进程崩溃的恢复语义（OpenHC 有 `EndReason.InternalError` 与严格关闭顺序，`docs/ARCHITECTURE.md:136-146`）要重新设计 | **推荐**：原生做 USB/NTB16/TUN + H.264/AAC，JS 做协议编排与 UI；把 `AccessUnit`/`AudioStreamListener` 的语义直接映射成进程间帧协议 |

**建议目标语言（单一选择时）**：C/C++。理由：必须重实现的都是原生能力（USB gadget、NCM/NTB16、TUN、编解码），协议层用 C++ 重写的增量成本低于在 Node 8.16.2 上补三个缺失原语并外挂两个原生 helper；且 OpenSSL 覆盖全部密码学，而 Node 8 需要额外纯 JS 实现。JS 的价值集中在 UI/设置，那部分与协议低耦合。

---

## 7. Top 5 风险

### R1（阻塞级）`openhc-identity.json` 不随源码发布 —— 获取方式与合规

**事实**：
- 文件不进仓库，构建时从本机目录注入：环境变量 `OPENHC_IDENTITY_DIR` 或 `local.properties` 的 `openhc.identity.dir`（`app/build.gradle.kts:24-35`），且要求目录里**只有**这一个文件（`:34-35`，防夹带）。
- `.gitignore` 末行显式排除 `/app/src/main/assets/openhc-identity.json`；CI 在构建前跑 `tools/check_public_tree.py`（`.github/workflows/android.yml:12-14`），脚本把 `openhc-identity.json` 列入禁止名（`tools/check_public_tree.py:18`）、对含 `nearbyKeys` 的 JSON 除示例外一律拒绝（`:44-50`）。
- 文档三处声明不随源码发布：`README.md:140-141`、`docs/ARCHITECTURE.md:196`、`tools/desktop/README.md:12`。
- 文件内容（`docs/identity.example.json:1-19` + `IdentityAssets.kt:100-131`）：`format`、`host.modelId`(6 hex)/`subModelId`(2 hex)/`brand`/`deviceName`、`nearbyKeys.rootKey`/`constA`/`constB`（Base64，≥5 字节且等长，`IdentityAssets.kt:45-65`）、`authService.packageName`/`serviceType`、`auth.envelopeVersion`。
- 这些值是**与手机侧一致的约定值**：换了车型编号手机就当成另一台车并要重新配对（`docs/ARCHITECTURE.md:197`）；`authEnvelopeVersion` 不一致则认证根本不开始（`ReceiverConfig.kt:34-37`）；nearby 三段密钥决定控制帧能不能解开（`NearbyFrameCipher.kt:11-16`）。因此**无法从公开源码推导，必须外部取得**。
- 仓库同时明确：不要提交反编译得到的代码，代码/注释/提交说明里也不要写厂商应用类名与文件路径（`README.md:152`）；安全说明要求不要公开贴配对记录（`SECURITY.md:3`）。

**风险**：任何移植（Node/C++/混合）都必须先拿到这份文件，否则连第一阶段握手都过不去——这是第一号阻塞。
**合规建议**：优先从**用户自有/已授权设备上已发布的 OpenHC 安装包**（assets 里的同一份文件）或直接向维护者索取；**不要**重新反编译华为侧应用提取常量（那样既违反仓库自己的规则，也触碰 EULA/著作权）。取得后按秘密材料管理：不进任何公开仓库、不写日志（core 现有实现已刻意不让密钥进 `toString`，如 `IdentityAssets.kt:43,60`、`SessionEvent.ShowPinCode` 的 `toString` 不显示码值 `SessionOutput.kt:167-169`）。

### R2（可管理）GPL-3.0 传染性与 mgu-store（GPL-3.0-or-later）的兼容性结论

**事实**：
- OpenHC 自述 **GPL-3.0-only**（`README.md:174`）；`LICENSE` 是 GPLv3 全文，其中 638–640 行的 "or any later version" 属于附录的标准套用模板文字，不是本项目给出的授权选择。
- mgu-store 自述 **GPL-3.0-or-later**：`mgu-store/README.md:317`「Copyright (C) 2026 Robert Nisipeanu and IterioDev. GPL-3.0-or-later」。
- mgu-store 的分发模型是「独立应用包」：每个应用有自己的 `mgu-app.json`、应用 id 全局唯一、独立 uid 与 home（`/var/opt/public/oap/<uid>`）：`mgu-store/docs/PUBLISHING.md:28-31`、`mgu-store/deploy/CHANGELOG.md:42`。
- 另有一个单向兼容事实：`core/auth` 的 hichain 部分本身移植自 OpenHarmony（Apache-2.0），保留版权头（`docs/THIRD_PARTY_NOTICES.md:23-25`）。

**结论**：
1. **许可证本身兼容**。GPLv3-only 与 GPLv3-or-later 可以组合：组合作品的可用版本取交集，即 **GPLv3**；由于 only 部分不允许升版，**组合后不能再对外给「or later」的选项**。
2. **构成衍生作品时（把 OpenHC 代码编译/改写进 mgu-store 自身的程序或工具链）**：整个 mgu-store 对外必须以 GPLv3（不再含 v4 选项）发布，并保留 OpenHC 的版权与 GPL-3.0-only 声明与修改说明（GPLv3 §5a）。
3. **以独立应用包分发时（推荐）**：移植件作为独立 OAP 应用由 mgu-store 安装、独立进程运行、通过既有接口通信，更接近 GPLv3 §5 末段的「聚合（aggregate）」，OpenHC 代码不会传染 mgu-store 其余部分。这也是 mgu-store 文档描述的既有形态。
4. 操作要求：在 mgu-store 仓库里**不要把包含 OpenHC 代码的组合整体重新声明为 GPL-3.0-or-later**（会造成授权表述不实）；在 `THIRD_PARTY_NOTICES` 里登记 OpenHC（GPL-3.0-only）来源、版本（0.3.0）与是否修改。

### R3（法律，需专业确认）华为 HiCar 私有协议的合法使用边界

**事实**：
- 项目声明：HiCar 是华为商标，本项目与华为及任何车企无关、未获授权或认可、按现状提供（`README.md:170`）。
- 协议知识来源是互操作观察 + 开源实现：只在比亚迪车机 + 纯血鸿蒙手机上验证（`README.md:7-10,49`）；认证算法与消息格式移植自 OpenHarmony `security_device_auth`（Apache-2.0）（`docs/THIRD_PARTY_NOTICES.md:25`、`core/auth/README.md:51-54`）。
- 仓库自设的干净度规则：不提交反编译产物、注释不写厂商类名与路径、测试数据一律编造（`README.md:152-154`）。
- 连接参数（R1）显然来自厂商侧约定值，而项目自身的规则又禁止从反编译产物取常量——两者之间的张力是真实存在的。

**边界判断（要点）**：
- 以**互操作性**为目的、依据公开协议行为自行实现，通常是可辩护的；OpenHC 现在就是这么做并公开分发。
- **不可做**：使用华为未公开的 SDK/私有库/证书；反编译华为应用提取常量或代码；以「兼容/授权/官方」名义宣传；把从设备抓取的序列号、真实地址与日志对外发布（`README.md:154`、`SECURITY.md:3`）。
- **未决**：在欧盟/德国与中国，GPL 代码叠加私有协议实现的再分发判例并不一致；DMCA §1201 类「规避技术措施」的争议在部分地区可能被主张。
- 建议：移植与再分发前做一次书面法律审查；对外材料统一沿用 `README.md:170` 的免责写法；保留「未使用华为代码/SDK」的可核查证据链（第三方声明 + 干净度检查脚本）。

### R4（高）Node 8.16.2 目标平台的能力缺口

**事实**：
- 目标环境的构建/运行脚本跑在 **Node 8.16.2**：`mgu-store/docs/PUBLISHING.md:242`「Node **8.16.2** (`node`), or Python **3.12**」；更老的 2019 MGU 固件上甚至只有 Node 8.9.4，且 `Atomics` 与 `module.builtinModules` 都不存在（`mgu-store/deploy/CHANGELOG.md:153`）。
- oap 应用要求 `oap-sdk`，而它**不可再分发、必须来自车机**（`mgu-store/docs/PUBLISHING.md:23-24,92-94`），本地开发时缺它连构建都不完整。
- OpenHC 需要的原生能力：USB 主机控制传输、NCM/NTB16 数据面、TUN（`docs/ARCHITECTURE.md:8-11`）、MediaCodec 解码、AudioTrack、蓝牙 RFCOMM/BLE、WiFi 热点 —— 在 oap 沙箱中没有任何一条有现成 API。

**影响**：纯 JS 移植可以过编译、过单测，但**跑不到真实链路的物理层**；而且 Node 8 缺 BigInt/X25519/Ed25519/HKDF，必须引第三方纯 JS 实现，等于给一个已经 EOL 的运行时再叠供应链。
**缓解**：把 JS 限定在协议编排与 UI；USB/媒体走原生 helper；先做「原生管道 + JS 协议」的最小闭环验证（用 `tools:desktop` 的逻辑在 PC 上对齐一次），再上 MGU。

### R5（中高）跨语言重写的行为回归风险（唯一基线是 641 个测试与三份向量）

**事实**：
- core 的行为基线完全依赖测试与向量：auth 要求「注入同一随机数序列、收到同样的手机消息时，发出的每一条消息逐字节相同（字段顺序、空白、十六进制大小写），结果码序列和会话密钥相同」（`core/auth/README.md:43-47`，对照 `accessory-vectors.json`）；hisight 做控制帧/访问单元/回控包的逐字节比对与解析器差分（`core/hisight/README.md:29-31`）。
- 这类逐字节敏感点在移植中最容易悄悄丢：JSON 紧凑输出与非 ASCII 原样（`core/auth/README.md:48-49` 要求与 Python `json.dumps(separators=(",",":"))` 一致）、HEX 大小写、字段顺序、`Date` 头时区（`ReceiverConfig.kt:54-56`）、AES-CTR 的 128 位大端进位（`core/common/.../crypto/AesCtr.kt:11-13`）、nearby 的字节轮转位移（`NearbyFrameCipher.kt:29-30`）。
- 音频 TCP 分帧本身是启发式、无规范（`core/dmsdp/README.md:82-90`），重写时「略作优化」极易改变识别结果。
- 项目自身也承认部分路径未在真机验证：麦克风整套流程与载荷格式未验证（`core/dmsdp/README.md:94`）、通话与车机麦克风未验证（`README.md:55`）、FillP 未实现（`core/dmsdp/.../audio/AudioStream.kt:15-16`）。

**缓解**：
1. 把三份向量与 core 的 641 个 `@Test` 作为**跨语言验收契约**，先移植测试、再移植实现（测试即规格）。
2. 明确「未验证路径」清单，移植时同步标注为 unknown，不要因为「看起来更合理」而改行为。
3. 保留缓冲复用与零分配的关键设计（`AccessUnit.kt:5-8`、`VideoDepacketizer.kt:13-15`、`AesCtr.kt:17-18`），否则实时路径的性能与旧行为都会变。

---

## 附：本报告的取证方式

- 行数：`pwsh` 逐文件统计非空行（`Get-Content | Where-Object { $_.Trim() -ne '' }`），按模块聚合；core main/test 用路径正则拆分。
- `android.` 零命中：对 `OpenHC/core/**/*.kt` 全文检索 `android\.`。
- 密码学清单：全仓检索 `SSLContext|SSLSocket|DTLS|AES/GCM|AES/CTR|AES/CFB|HmacSHA|SHA-256|ECDH|X25519|Curve25519|PBKDF2|HKDF|curve` 等关键字后逐条读源码确认。
- 未执行 Gradle 构建（本机无 JDK/Android SDK 验证条件），因此「测试全部通过」这一命题**未在本报告中被声称**；报告只声称测试文件与 `@Test` 存在及其规模。
