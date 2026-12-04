# M6 音频：已移植的与平台无关部分（以及与 M0 的边界）

- 日期：2026-11-26
- 上游：OpenHC `core/dmsdp/audio/`（`AudioDepacketizer.kt` 825、`AudioStream.kt` 326、`AudioFocusMessages.kt` 221、`AudioRouting.kt` 125…）
- 代码：`native/hicar7-recv/src/dmsdp/audio/{audio_types,audio_focus,audio_depacketizer}.{h,cpp}`
- 测试：`native/hicar7-recv/tests/test_audio_depacketizer.cpp`（**44 个用例**）
- 重跑：`wsl -d Ubuntu-22.04 -- bash -lc 'EXCLUDE="" TEST_EXCLUDE="" sh tools/build/isolated.sh'`

## 1. 已移植什么（全部是纯逻辑，与平台无关）

| 模块 | 内容 |
|---|---|
| `AudioDepacketizer` | 音频数据连接的拆包：**分帧识别**（4 种帧头 × 整帧加密/帧内明文共 8 个候选，同一路连续 3 包对得上才锁定；识别期间允许 2 个前导非 RTP 帧、RTCP 不打断、最多 4 路）、两层解密（整帧 `IV16‖AES-CTR`、载荷再一层）、**载荷头剥离**（12 字节头 / 4 字节包尾路号）、载荷编码判断（按载荷而不是按车机要的：ADTS→AAC、像 PCM→PCM）、PCM 字节序判断、按 SSRC 的**路号/用途号**分路与序号跳变统计、失步转原始模式 |
| `AudioBus` / `AudioRoute` / `AudioRouter` | SSRC 低 12 位=1000+路号、高 16 位=用途号；用途 → 出声通道；多音频总线的分流判定（分流焦点消息 / 带 `multiPolicy` 的策略消息 / 第 8 路的包）与第 0 路的去向 |
| 焦点消息 | `PhoneAudioFocus`（type 1–4 要焦点、5 放弃、14/16 分流 JSON、15 多路策略、57 放弃全部、其他原样记录；**格式不对不抛异常**，只记 `problem`）、`PhoneStateMessages`（504 通话 / 505 语音助手）、`CarAudioFocus`（车机 → 手机的焦点变化） |

**内部统计**（实机排查用）：`bytes/packets/rtcp_packets/sequence_gaps/bad_frames/pcm_headers_stripped/pcm_without_header/aac_headers_stripped/trailer_bus_packets`、`conclusion`（一句话结论）、`streams()`（各路包数）。

## 2. `AudioSink` 端口（"这一帧交给谁放"）

```cpp
class AudioSink {
public:
  virtual ~AudioSink() = default;
  // 一包音频。packet 与其载荷**只在回调期间有效**（要留就 copy_payload）。
  virtual void on_audio_packet(const AudioPacket& packet) = 0;
  virtual std::string describe() const { return "AudioSink(播放实现待 M0)"; }
};
```

- 拆包器的出口是上游同名的四个回调（`on_framing`/`on_unknown`/`on_packet`/`on_note`）；`SinkOutput` 把 `on_packet` 接到 `AudioSink`（测试里就是这么驱动的：`audio_sink_receives_packets_through_the_adapter`）。
- `AudioPacket` 里带了播放端需要的一切：序号/时间戳/SSRC/PT/marker、**路号 + 用途 + 该放的通道**、字节序、`playable`（PCM 前几包像噪声时为 false，别放）、实际编码、载荷指针与长度。
- **实现留空**：真正的播放（PulseAudio / 直写 ALSA / 私有通路）与采集（麦克风）都没做——它们必须按 M0 结论选路，见 §3。

## 3. 等 M0 的清单（探测脚本 §7b 的三种结果分别怎么落）

| §7b 的观察 | 落地方式 |
|---|---|
| **有 PulseAudio socket**（`/run/user/*/pulse` 或 `$XDG_RUNTIME_DIR/pulse` 存在、`pactl info` 能用） | 实现 `AudioSink` 为"写 PulseAudio 流"：按 `AudioStreamInfo`（48kHz/16bit/声道数）建 `pa_simple`（或原生 API）流；每条 `AudioRoute` 一个流（通话/媒体/导航要能分别静音）；焦点消息直接映射到流操作（DUCK→音量压低、LOST→暂停）。 |
| **只能直写 ALSA**（`/dev/snd/pcmC*D*` 可写、`aplay -l` 列得出设备） | 实现 `AudioSink` 为"打开 PCM 设备 + 写帧"：`snd_pcm_open`/`writei`，自己管重采样与缓冲；多路声音靠**软件混音**（通话/媒体/导航在我们这边混，因为 ALSA 的 dmix 不一定可用）；焦点消息映射到每路的增益与暂停。 |
| **两者都不行**（没有 socket、设备被别的进程占着、或权限不足） | 走**私有通路**：先查 M0 §7b 里"谁占着 `/dev/snd/*`"（`fuser`）；若是 mgu 自己的音频服务，需要它留出的接口（M0 未探明 = 未决）；若是 D-Bus 服务，走它的 API。**没有结论前不写这段代码**（写了也只能靠猜）。 |

另外两件等 M0/后续的事：**音频数据会话**（上游 `SpeakerSession`/`ControlChannelAudio`：开会话端口、SETUP、控连接上的声音）与**麦克风**（`MicPacketizer`/`MicStream`）本轮都没做——前者要平台 I/O，后者要 M0 的采集结论。
> **2026-11-27 更新**：M0 已有结论（**无 PulseAudio** → 直写 ALSA），播放实现已完成，见 §6；**音频数据会话层仍未接**（会话里还没实例化拆包器），见 §6.2。

## 4. 未覆盖项（明确清单）

| 未做 | 原因 |
|---|---|
| 真正的播放与采集 | 等 M0 §7b（见 §3） |
| `SpeakerSession` / `ControlChannelAudio` / `MicStream` / `MicPacketizer` / `SpeakerPlan` | 属于"音频数据会话"与"播放计划"，与平台 I/O 和 M0 结论绑定 |
| 与 dmsdp 设备会话的接线 | 音频数据连接在设备会话里开（`src/dmsdp/dmsdp_session.*` 已有控制面）；接进来属于服务主循环，等音频通路选型 |
| 上游 `AudioEvent` 密封类（会话级事件） | 只保留了拆包器需要的四个回调；会话级事件属于上面那层 |
| 随机数据用例的逐字节对齐 | 上游用 `java.util.Random`，测试用自己的确定性 PRNG；验证的是**性质**（噪声不像声音、随机数据认不出分帧），不是同一串字节 |

## 5. 移植中发现并修掉的三处（值得记档）

1. **glibc 的 `LITTLE_ENDIAN`/`BIG_ENDIAN` 是宏**：`enum class PcmByteOrder { LITTLE_ENDIAN, … }` 直接编译不过（宏替换后成 `1234`）。枚举值改名 `LITTLE`/`BIG`。
2. **成员函数名会隐藏同名自由函数**：`AudioStreamInfo::to_string()` 里再调 `to_string(codec)` 会解析到自己（编译报"参数太多"）。自由函数一律限定 `audio::to_string(...)`。
3. **我们的 `JsonValue` 对象成员在 `members()` 不在 `items()`**：`{"multiPolicy":{"a":1}}` 的"非空对象"判断一开始写成 `items().empty()` → 对象永远算空、`multiPolicy` 判成 false（被测试抓到）。对象看 `members()`、数组看 `items()`。

另有一处是**我的测试期望写错**（不是实现错）：`route(bus=0, usage=媒体)` 在已看出分流时**仍然**返回第 0 路的去向（上游同此语义）；已按上游行为改正断言，并另外断言"音乐那一路（第 8 路）始终是媒体"。

## 6. M0 结论落地：ALSA 播放实现（2026-11-27）

M0 实测（[`m0-findings.md`](m0-findings.md) §3）：**没有 PulseAudio/PipeWire**；声卡 `aplmgu`（播放 `pcmC0D0p`/`pcmC0D1p`、采集 `pcmC0D2c`/`D3c`）；库 `libasound.so.2` + 厂商插件 `smartx`；**没有 alsa-lib 开发头文件**。
→ 按 §3 第二行落地：**直写 ALSA**。

| 件 | 内容 |
|---|---|
| `src/media/alsa_api.{h,cpp}` | `dlopen("libasound.so.2")` + **可注入函数表**（`snd_pcm_open/set_params/writei/drain/close/recover/strerror`）；缺库/缺符号**点名报错** |
| `src/media/alsa_audio_sink.{h,cpp}` | 实现 `dmsdp::audio::AudioSink`：懒打开设备（第一个包才知道采样率/声道）→ `snd_pcm_set_params(S16_LE, RW_INTERLEAVED, ch, rate, soft_resample, 120ms)` → 写帧；**大端样本交换**；采样率/声道变化**重开设备**；写入失败先 `snd_pcm_recover` 重试一次（欠载恢复），仍失败则计数并继续（不崩、不阻塞协议线程）；析构 drain+close |
| 计数器 | `packets / frames_written / bytes_written / recoveries / unsupported / write_errors` + `last_error` + `last_unsupported_reason` |

**测试**（`tests/test_alsa_audio_sink.cpp`，**6 个用例**，假表驱动）：打开参数与帧数、**大端交换**、AAC 与 24 位/非法参数**如实计入且不开设备**、欠载恢复（recover 成功→继续；失败→计数但不崩、后续包照放）、采样率变化重开设备、析构 drain+close、库/符号缺失可定位。→ 全量 **24125 checks / 520 用例 / 0 告警**。

### 6.1 明确限制（不静默吞）
- **只支持 16 位 PCM**；`AAC` 需要额外解码器 → 计入 `unsupported` 并给出原因；
- **多路声音未做软件混音**：当前"先到先写"，多路同时来会交错写进同一 PCM（要混音需按 `AudioRoute` 分路 + 增益）；
- 采集（麦克风）**当时未做** —— **现已实现** ✓（见 §16；默认关闭 ✓）。

### 6.2 下一步：音频数据会话层（差这一层声音才会流起来）
`AudioDepacketizer` 已移植（44 用例）但**会话里从未实例化**（`src/session` 内 0 处 audio）。接通需要（对齐上游 `AudioStream.kt`/`SpeakerSession`）：
1. 控制连接上协商音频数据会话（`ParaAudio`/SETUP、`data_session_id`）→ 拿到 `AudioStreamInfo`；
2. 打开音频数据连接（按 `transport` 走 TCP/UDP/FILLP）→ 字节喂给 `AudioDepacketizer`（`SinkOutput(sink)` 已就位）；
3. 焦点消息（`PhoneAudioFocus`）接到 `AudioRouter` → 映射成每路增益/暂停（配合 §6.1 的混音）。

**上车验收判据**：`packets>0 且 frames_written>0`、PCM 流下 `unsupported==0`、听得到声音；AAC 流则 `unsupported>0` 且原因明确。

## 7. 音频数据会话：消息层已落地（2026-11-27）

上游对应件是 **`core/dmsdp/SpeakerSession.kt`（~590 行）**，不是 `audio/AudioStream.kt`（那个只有类型 + `AudioEvent` 密封类 + listener 接口，类型部分我们早已移植）。

**握手流程**（上游文件头注释 + `sendSetup`/`onSetupAnswer`）：
1. 车机开好数据端口 → `listenersReady(port)`
2. 车机发 **SETUP**（带 `CSeq`、`DataSessionID`、`Codec`、端口）
3. 手机应答（按 `CSeq` 对应）；选 TCP 时先回 200、**再连车机的数据端口推流**
4. 一条连接上可能有多路；手机不接受 SETUP 时约 8 秒后拆除并反复重试；TCP 的"应答了却不连"累计 2 次就改 UDP

**两个服务类型号不能混用**：服务声明（102）里扬声器 = **4**（`dmsdp_config.h:SERVICE_TYPE_SPEAKER`），数据会话消息（SETUP / 200）里 = **3**（`DATA_SERVICE_TYPE`）。

**`Codec` 线值**：**0 = 不压缩 PCM，1 = AAC**（上游 `AudioCodec(wire)`）。

**SETUP 的头部顺序是线上格式的一部分**（错序手机不认）：
`ServiceID, ServiceType, DataSessionID, CSeq, Simple, CryptoVer, CryptoAbility, CryptoAlg, Fillp, [只有 TCP 时] TCP, Codec, Transport`
- UDP **不写 `TCP: 0`**，而是**不带这个头**；
- `Transport` **两种方式都写** `RTP/AVP/UDP;unicast;client_port=<port>--1` —— 第二个口是 RTCP 口，**必须写 `-1`**（手机建发送端前检查它 < 0，只写一个口会被当成 0 而直接失败）。

**已实现**（`src/dmsdp/audio/audio_session_messages.{h,cpp}`，纯逻辑、字节精确）：
`setup_message` / `reply_message` / `is_speaker_request` / `data_session_id`（`-?[0-9]{1,19}`）/ `valid_cseq`（≤9 位数字）/ `trigger_method`（先正文 `msdp_trigger_method:` 再同名头部）/ `audio_parameter` / `codec_wire`。
**测试**：`tests/test_audio_session_messages.cpp`（**8 个用例**，含 TCP/UDP/FillP 三种 SETUP 的**逐字节**断言、200 应答逐字节、校验与触发字段边界）→ 全量 **24163 checks / 529 用例 / 0 告警**。

**已完成（状态机）**：`src/dmsdp/audio/audio_session.{h,cpp}` —— 只做决定、不做 I/O：需要平台做的事以**动作**返回（`StartListener / StopListener / SendText / DataPlaneReady / Note`），因此整条控制流程可逐条断言。
- 触发（带 `DataSessionID`/`AudioParameter`）→ 回 200 + 开监听；`on_listener_ready(port)` → 发 SETUP（CSeq 自增并记录）
- 应答按 `CSeq` 归属；200 → 建立；非 200 → 记 `setups_refused`
- `on_connected` → 发 `DataPlaneReady`（平台创建数据面）；`feed` 计字节并转发
- `OPTIONS` → 只回 200；`TEARDOWN`/`CLOSE` → 回 200 + 收尾；`tick` 判"应答了却不连"（默认 5s，累计 2 次 → 改用 UDP）
- 老手机（HiCar 主版本 < 15）**一开始就用 UDP**；摘要含 `setups_sent/answers/refused/accepted_no_connect/teardowns/bytes/udp_fallback`
- 数据面用 `AudioDataPlane` 协作者注入：生产实现接 `AudioDepacketizer` + `SinkOutput` + `AlsaAudioSink`，测试注入假实现

**测试**：`tests/test_audio_session.cpp`（**8 个用例**，动作序列 + SETUP 字节精确 + 拒绝/拆除/回退）→ 全量 **24211 checks / 537 用例 / 0 告警**。

**下一步（接线）**：把 `AudioSession` 接进 `dmsdp` 会话与 serve（手机触发消息转发、`StartListener` → 平台的 SocketRunner 监听、连接字节 → `feed`）；随后是焦点与多路混音。

## 8. 参数协商与数据面（2026-11-27）

**`ParaAudio` 的格式**（上游 MicSession/SpeakerSession 文件头注释 + `streamInfo()`）：`名=值` 以**分号**隔开（也接受**逗号**），键**不区分大小写**；值必须是 **1..6 位十进制且在范围内**，否则当作没写：

| 键 | 范围 | 缺省 |
|---|---|---|
| `SampleRate` | 8000..192000 | **48000** |
| `ChannelNum` | 1..8 | **2** |
| `Format`（位深） | 8..32 | **16** |
| `Codec` | 0..99 | 无（`requested_codec` 空；**车机实际用的编码**来自配置，写进 `AudioStreamInfo.codec`） |

`parameters` 原文最多留 **200** 字。

**已实现**：
- `parse_para_audio()` / `stream_info()`（`audio_session_messages.*`）—— 语义与上游逐条对齐；
- `AudioSession::negotiated()` —— 触发消息里的 `ParaAudio` 变成会话的**协商结果**（`AudioStreamInfo`：会话号/采样率/声道/位深/编码/传输），供平台建数据面；
  **故意不叫 `stream_info()`**：那会遮蔽同名自由函数（§5.2 记过的坑，本轮差点再踩）。
- `AudioDepacketizerPlane`（`audio_data_plane.h`，**头文件实现**）—— `AudioDataPlane` 的生产实现：
  `feed/finish` → `AudioDepacketizer`，出口 `SinkOutput` 把 `on_packet` 接到播放实现（车上 = `media::AlsaAudioSink`）。
  它不做 I/O 决策，连接开/关由会话层通知。

**测试**：`test_audio_para_audio.cpp`（6 个用例：全字段/缺省/逗号与空格与大小写/越界与非法值/200 字截断/`stream_info` 拼装）、
`test_audio_session_negotiation.cpp`（2 个：`ParaAudio` → `negotiated()`；无 `ParaAudio` 走缺省）、
`test_audio_data_plane.cpp`（3 个：字节转交并计数、半截数据 `finish()` 不炸、空 feed 忽略）→
全量 **24274 checks / 548 用例 / 0 告警**。

**还差**：把 `AudioSession` 接进 `dmsdp` 会话与 serve（消息转发、`StartListener` → SocketRunner、连接字节 → `feed`、`DataPlaneReady` → 建 `AudioDepacketizerPlane`），音频密钥的取得方式（`CryptoVer/Ability/Alg` 对应的密钥派生）也要在接线时定；随后是焦点与多路混音。

## 9. 平台接线（2026-11-27，已完成一层）

**已接**（编译 + 全量回归通过）：
- `DmsdpLayer` 接口新增 `audio_listener_ready / audio_connected / audio_closed / audio_feed / audio()`，**全部带默认实现**（既有测试替身不必改写；没有音频能力的实现 `audio()` 返回空指针）；`ProductionDmsdpLayer` 五项转发给 `DmsdpSession`。
- `ReceiverSession` 记住音频端点（`dmsdp_audio_listener_` / `dmsdp_audio_`）与可注入的数据面 `audio_plane_`：
  - `on_listening`（监听绑定拿回端口）→ `audio_listener_ready(port, now)` → 状态机发出**带真实端口**的 SETUP（走加密控制连接）；
  - `on_accepted`（手机连上）→ `audio_connected(now)` → 状态机给出 `DataPlaneReady`；
  - `on_data` → `audio_feed(...)`；`on_closed` → `audio_closed(now)`；
  - `handle_dmsdp` 新增 `AudioActionOutput` 分支 → `handle_audio_action()`：`SendText` 写控制连接、`StartListener/StopListener` 开/关 `SessionChannel::AUDIO` 监听、`DataPlaneReady` **注入数据面（没注入就如实记一条诊断并继续只计数）**、`Note` 记诊断。

**还差**（下一轮）：真正的数据面工厂（**音频密钥派生**仍是未定项）+ serve 的 `--audio [--audio-device]` 选项 + 一条端到端（真加密控制连接 → 触发 → 监听 → 连接 → 喂字节）的编排器用例；之后是焦点与多路混音。

### 9.1 过程如实记录
本轮三处返工都在我这边，且都**被编译器当场抓住**：① 两次编辑实际只删了空行（没达到目的）；② 一次把两行 `#include` 粘成一行；③ 把 `AudioSession` 的前向声明放进了 `namespace hicar7::session` 内，造出 `session::dmsdp` 并**遮蔽**了真正的 `hicar7::dmsdp`（所有 `DmsdpOutputs` 立刻报错）。

## 10. 音频密钥：**没有单独派生**（2026-11-27 定案）

上游读法：`DmsdpSession` 里 `private val cipher = AesCtr(sessionKey)`，而 `SpeakerSession` 的**构造参数就是同一个 `cipher`**（`SpeakerSession.kt:51`），并在 `AudioStream` 里 `AudioDepacketizer(cipher, stream.info, this)`。SETUP 里的 `CryptoVer/CryptoAbility/CryptoAlg` 只是**能力声明**（`aes128-ctr`），不是密钥交换。
→ **音频数据连接用的就是控制连接那一个会话密钥**。

我们的落地：`ProductionDmsdpLayer` 用**同一会话密钥另建一个 `AesCtr`** 给音频数据面。这样做与"共用同一实例"**等价**，因为 `AesCtr::transform` 是 `const` 且**每次调用都带 IV**（逐帧 IV 在帧头），没有跨调用的计数器状态；另建实例则彻底避免共享状态。密钥**不外泄到编排器**（`build_audio_plane()` 在层内部建面）。

## 11. 可达性：`--serve --audio [--audio-device <name>]`

- `serve` 侧：`--audio` 时用 `media::AlsaAudioSink::create()`（`dlopen libasound.so.2`），成功就 `layers.set_audio_sink(sink.get())`；**失败明确报告并继续**——数据连接照样建立、字节照样计数，只是不放声音。
- **已验证**（离车，本机没有 libasound）：
  ```
  hicar7-recv: --audio：打不开 libasound.so.2：cannot open shared object file: No such file or directory
               ——本次不播声音（数据连接仍会建立并计数）
  hicar7-recv: serving on …   →  摘要 JSON 正常写出（decoder:"absent"）
  ```
- `DataPlaneReady` 时若没配播放实现，编排器记一条 `音频数据连接已建立，但播放未配置（--audio / 音频设备）：先只计数`。

**还差**：摘要里加音频计数（`packets/frames_written/unsupported`）、一条端到端编排器用例（真加密控制连接 → 触发 → 监听 → 连接 → 喂字节）、以及**焦点与多路混音**。

## 12. 车上可见的证据：摘要里的音频字段（2026-11-27）

`--summary-json` 现在带音频（**区分"没要求播声音"与"配了却一包没解出来"**——后者正是实机排查最需要的信号）：

| 字段 | 含义 |
|---|---|
| `audio` | `not-configured`（没给 `--audio`）/ `unavailable`（给了但打不开 libasound 或设备）/ `active`（已打开） |
| `audio_packets` / `audio_frames_written` / `audio_bytes_written` | 真正写进声卡的量 |
| `audio_unsupported` | 被如实拒绝的（如 AAC 需额外解码器、非 16 位、参数不合理） |
| `audio_write_errors` / `audio_recoveries` | 写失败次数 / 欠载恢复次数 |

**已验证**（离车）：
```
--audio（本机无 libasound）→ … "decoder":"absent","audio":"unavailable" …
默认                        → … "decoder":"absent","audio":"not-configured" …
```
**整链测试**：`audio_session_feeds_the_injected_data_plane`（会话 `feed` → `make_audio_plane` 建的数据面 → 拆包器计数）→ 全量 **24303 checks / 551 用例 / 0 告警**。

**还差**：编排器级端到端用例（需要 harness 的 listening/accept 助手）、焦点与多路混音。

## 13. 编排器级接线已验证（2026-11-27）

`tests/test_receiver_session.cpp` 里用**假 dmsdp 层**把音频动作喂进编排器，断言编排器**确实做了 I/O**（不是"看着接上了"）：

| 动作 | 编排器的可观测行为 |
|---|---|
| `StartListener` | 输出 `listen AUDIO <本机 ip>:0` |
| `SendText`（SETUP/200） | `write DMSDP_CONTROL <动作里的字节>` |
| `Note` | 一条诊断 |
| 监听绑定 | 调层 `audioListenerReady(<真实端口>)`（层据此发带端口的 SETUP） |
| 手机连上 | 调层 `audioConnected()` → 层给 `DataPlaneReady` → 调 `buildAudioPlane()`；**建不了就一条诊断，不假装出声** |
| 数据连接上的字节 | 调层 `audioFeed(<字节>)` |
| `StopListener` | `close AUDIO` |
| 数据连接被关 | 调层 `audioClosed()`（单独用例：上面那条路径里端点已先被 StopListener 关掉） |

→ 新增 2 个用例，全量 **24317 checks / 553 用例 / 0 告警**。
**测试设计上的两个教训**：① "关闭"必须在**没被 StopListener 抢先**的场景里断言（端点一旦关掉，`on_closed` 就不再产生输出）；② "面建好/没建好"两种分支在 harness 里都被压成 `diag` 字符串 → **无法区分**，所以只断言"调了 `buildAudioPlane()`"，分支差异留给层自己的用例（见 §9/§12）。

**还差**：焦点与多路混音（通话/媒体/导航分路 + 增益，消掉"多路交错写同一 PCM"这个已知限制）。

## 14. 焦点与多路增益（2026-11-27，已落地一半）

**已实现**（`media::AlsaAudioSink`，全部有测试）：
- **每路增益**：`set_route_gain / route_gain`（按 `AudioRoute`：MEDIA/NAVIGATION/VOICE/CALL/RINGTONE），16 位样本**四舍五入 + 饱和**缩放；
- **每路静音**：`set_route_muted / route_muted` —— **静音的路不写、也不开设备**，但**如实计数** `muted_packets`（"没声音"这件事必须查得出来）；
- **焦点策略**：`apply_focus(action, route)`（`on_focus(message)` 只是它的壳，便于直接测）：
  - `REQUEST` 且 route 是 **CALL/VOICE** → 把 **MEDIA 与 NAVIGATION 压低到 `DUCK_GAIN=0.3`**（ducking）；
  - `REQUEST` 其它 route → 该路恢复 1.0；
  - `ABANDON` → 该路恢复；`ABANDON_ALL` → 全部恢复；
  - `POLICY`/分流消息 → **不改增益**（分流是路由层的事）。
- 计数：`scaled_packets`、`muted_packets`、`focus_requests`。

测试：`test_alsa_audio_sink.cpp` 新增 3 个用例（增益缩放与饱和、静音丢弃且不开设备、焦点压低/恢复）→ 全量 **24341 checks / 556 用例 / 0 告警**。

**明确还没做的（限制）**：这**不是采样级跨路混音**。同时到达的不同路仍按到达顺序写同一 PCM；真正的混音需要**按路同步时间轴 + 必要的重采样**（各路的采样率可能不同）——那是独立的一块，工作量不小于"三种塞音模式的校准"。**已经把这件事的边界写在头文件里**，不假装已经混音。

**还差（接线）**：手机焦点消息是**设备消息 module 4**，而 `dmsdp` 目前只分派 module 3（设备/服务）与 module 5（显示端口）；需要把 module 4 接到 `AudioSession` → 再回调到 `AudioSink`（`set_focus_handler`），这才是"焦点真正生效"的最后一段。

## 15. module 4 焦点消息接线（2026-11-27，已完成）

**焦点消息的载荷**（`audio_focus.cpp`）：type 1..4 = **要焦点**，数据是**十进制用途文本**（如 `2` = 通话）；type 5 = 放弃、type 57 = 放弃全部；14/16 = 分流、15 = 多路策略（JSON）。

**接线路径**（每一段都有测试）：
```
手机 module 4 记录
  → DmsdpSession::on_device_record（新增 module 4 分支；此前落到"未处理"）
  → AudioSession::on_focus_message(type, data)：PhoneAudioFocus::parse → 带出 **Focus 动作**
     （解析有 problem 时**另附一条诊断**，不抛异常、不中断会话）
  → DmsdpOutput::AudioActionOutput{Focus}
  → ReceiverSession::handle_audio_action → DmsdpLayer::apply_audio_focus(focus)（默认空实现）
  → ProductionDmsdpLayer → AudioSink::on_focus(focus)（接口新增默认空实现）
  → AlsaAudioSink::on_focus → apply_focus（每路增益/静音，见 §14）
```
同时：摘要里加 `focus_messages` 计数；编排器为每条焦点消息记一条**脱敏诊断**（只有动作/用途/通道，没有密钥与载荷）。

**测试**：dmsdp 级 2 个用例（用途 2 → `Focus{REQUEST, CALL}`；type 57 → `ABANDON_ALL`）+ 摘要计数断言。
**过程中被测试打回来一次**：type 57 我传了**空记录体**，被帧层正确拒绝（"设备记录数据长度非法: 0"）→ 改成 1 字节。
→ 全量 **24353 checks / 558 用例 / 0 告警**；服务重建 1,531,728 B、打包 687,124 B（catalog 同步、装机干跑 OK）。

**M6 至此收口**（除"采样级跨路混音"这一项明确未做，见 §14）。

> **数字说明**：本文各阶段写的"全量 X checks / Y 用例"是**当时**的快照 ✓ —— 当前基线以 [`handoff.md`](handoff.md) 为准 ✓。

## 16. 麦克风（车机 → 手机上行，`--mic` 选开）

**状态：代码侧已收束，默认关闭；采集节点与设备可用性需上车校准（见 §16.4）。**

### 16.1 对外行为：只在"真的能用"时才声明
设备会话里声明麦克风（服务 `mic1` + 属性 **2102**）**不是无条件的** ✗，而是**声明与能力一致** ✓：

| 情况 | 行为 |
|---|---|
| 不带 `--mic`（**默认** ✓） | **完全不声明** ✓ —— 手机侧看不到麦克风，也不会出现"宣称有却收不到声音" ✗ |
| `--mic` 且采集设备**打开成功** ✓ | **才声明**（2102 = 16kHz 单声道、只给 PCM ✓），并把采集交给平台层 |
| `--mic` 但打开失败（无设备 / 被厂商栈占用 / alsa-lib 缺 `snd_pcm_readi` ✓） | **不声明** ✓，启动时**如实打印原因** ✓，**投屏与控制完全不受影响** ✓ |

这条语义由用例守住：`receiver_config_declares_mic_only_when_capture_is_ready`（默认无 `MicConfig` ✓；就绪后出现且 2102 逐字节一致 ✓）。

### 16.2 链路（逐段都有独立用例）
```
ALSA 采集(plughw:0,2 默认) → 20ms 一块 → 麦克风状态机 → 上行打包 → MIC 数据连接
     ①capture                ⑦c pump         ⑤session      ②packetizer      ⑦c endpoints
```
- **①采集**：`media/alsa_audio_capture.*`（`open(rate, channels)` 用**采集流** ✓；缺 `snd_pcm_readi` **明确拒绝、绝不假读** ✗；`-EPIPE`/`-ESTRPIPE` 先 `snd_pcm_recover` 恢复一次 ✓）。
- **②打包**：`dmsdp/audio/mic_packetizer.*` —— 逐字节镜像上游 `MicPacketizer.kt` ✓：帧 `0xAB‖长度BE16‖IV16‖AES-128-CTR(RTP)` ✓、RTP `0x80‖PT(高位 marker)‖序号‖时间戳‖SSRC` ✓、**SSRC `0x0000044C`**（录音流 ✓）、PCM 每片 ≤1024 + **12 字节分片头** ✓、只有**最后一片**置 marker ✓、AAC 一帧一包 ✓。
- **⑤状态机**：`dmsdp/audio/mic_session_state.*` —— `SET_PARAMETER: OPTIONS` ⇒ 回 200 + 发 11 头能力协商 ✓；`SETUP` ⇒ 开监听 ⇒ 回 200（`client_port` 原样带回 + `server_port=S--1` ✓）⇒ 手机连入 ⇒ **时间戳对齐手机时钟** ✓；`AudioParameter` ⇒ 回 200 并从当前时间戳接着数 ✓；`TEARDOWN`/`CLOSE` ⇒ 回 200 + 汇总 ✓。
- **⑥条件声明**：`ReceiverConfig::set_mic_profile_json()` ✓（`dmsdp_config()` 唯一的注入点 ✓）。
- **⑦平台**：`receiver_session` 的 `handle_mic_actions`（文本→加密控制连接 ✓、开/关 MIC 监听 ✓、帧→MIC 数据连接 ✓）+ 四个端点分支 ✓；`ProductionDmsdpLayer` 的 `mic_pump` 借 runner 节拍每 **20ms** 取一块 ✓（`next_tick_at_millis` 推流时把下一次取声音的时刻一并报上 ✓，否则声音会断续 ✓）。

### 16.3 参数与上限（都取自已移植的上游规格）
- 声明：**16 kHz / 单声道 / 16 位**、`codecs` 只列 PCM ✓。手机侧规则：**采样率×声道×位深 ≤ 520000 ⇒ 用 PCM** ✓（256000 ✓）。
- 20ms 一块 = `16000/50 × 2` = **640 字节** ✓；一块上限 **4096** 字节 ✓；每片 ≤1024 字节数据 ✓。
- 手机收端每帧最多读 **1500** 字节（含 IV ✓）⇒ AAC 帧上限 **1472** ✓。
- 两套 `Codec` 编号**不通用** ✓：手机侧 `0=AAC / 1=PCM`；车机 OPTIONS 的 `Codec` 头 `1=压缩 / 0=PCM` ✓。

### 16.4 上车要定的三件事（只读探针 `5b` 段已备好）
1. **哪个采集节点是车厢麦克风**：车机 `/proc/asound/pcm` 有 `pcmC0D2c`、`pcmC0D3c`（厂商标为 "BT Capture 1/2"，**不代表必须走蓝牙** ✓）；默认取 `plughw:0,2`（`--mic-device` 可改 ✓）。
2. **alsa-lib 是否导出 `snd_pcm_readi`** ✓（不导出 ⇒ 我们的采集会**明确拒绝**，此时**不该**声明麦克风 ✓ —— 这正是条件声明的意义 ✓）。
3. **是否被厂商栈占用** ✓（探针会列出打开 `/dev/snd/pcmC*c` 的进程 ✓，只读、不杀进程 ✓）。

三项都确认后，再考虑把 `--mic` 写进组件默认参数 ✓；在此之前**保持默认关** ✓。

### 16.5 无线模式：**已接通** ✓（与有线同一套语义；实机未验 ✗）

无线阶段内嵌的就是**有线那套** `ReceiverConfig` ✓（`WirelessReceiverConfig::wifi_phase_config()` 返回它 ✓），
所以麦克风只需把**同一份 2102** 与同一个采集实现接到无线那套上 ✓：

- `WirelessReceiverConfig::set_mic_profile_json()` ✓ ⇒ 转发进 WiFi 阶段的 `ReceiverConfig` ✓；
- `ProductionWirelessLayers::set_mic_capture()` ✓ ⇒ 转给 `WifiPhaseLayers` ✓ ⇒ 再转给内嵌的 `ProductionLayers` ✓；
- `serve` 只在**采集真的打开了**才设这两样 ✓（与有线同一个条件 ✓）⇒ 否则无线阶段**不声明** ✓。

⇒ **"声明"与"能不能收到"在无线也绑在一起** ✓，不存在"声明了却收不到" ✗。
**如实说明**：这条链**只有用例覆盖**（配置层：默认无 `MicConfig` ✓、设了就有且 2102 逐字节一致 ✓），
**还没有在车上走通无线 + 麦克风** ✗ ⇒ 上车时按 §16.6 的摘要字段判读 ✓。

### 16.6 摘要字段（上车排查的抓手 ✓）
与音频同风格 ✓（见 §12）—— **`--summary-json` 里现在有**：

| 字段 | 取值 / 含义 |
|---|---|
| `mic` | `not-configured`（**没给 `--mic`** ✓，也是默认 ✓）/ `unavailable`（给了但采集打不开 ✓，启动日志有明确原因 ✓）/ `opened`（采集开着、还没推流 ✓）/ **`streaming`**（手机已连、正在推流 ✓）|
| `mic_frames_read` · `mic_bytes_read` · `mic_read_errors` · `mic_recoveries` | 采集侧计数（ALSA ✓）|
| `mic_packets` · `mic_bytes` | 上行打包侧计数（RTP 包数 / 线上字节 ✓）|

**典型判读**：`streaming` 但手机听不到 ⇒ 问题在手机侧或编码协商 ✓；`opened` 且计数不动 ⇒ 手机没连上数据端口 ✓（看状态机诊断里的 `client_port`/`server_port` ✓）；`unavailable` ⇒ 采集没打开 ✓（先看启动那行的原因 ✓）；`not-configured` ⇒ **没开 `--mic`** ✓。
这些字段由门禁里的常驻回归**真跑断言**守住 ✓：不给 `--mic` ⇒ 必须 `not-configured` 且**没有** `mic_*` 计数 ✓；给了 `--mic`（离车机没有 libasound ✓）⇒ 必须 `unavailable` 且仍**没有**计数 ✓（不假装在读 ✓）。

## 17. 面向车机厂商 sink 的三项能力（2026-12-02 加）

MGU 上第三方应用出声要走厂商插件 **SmartX**（`plug:smartx:<Sink>`）；外部实战（**未在我们车上验证** ✗）
给出两种写法：iD8+Harman Kardon 用 **8 声道**的 `...COMBINED_STEREO_MULTICHANNEL`，iD7+HiFi 用**立体声**的
`CarLifeMedia_CF_48_STEREO`。为把两种都试得动，`AlsaSinkConfig` 加了三个选项（**默认全关 ⇒ 行为与以前完全一致** ✓）：

| 选项 | 命令行 | 作用 |
|---|---|---|
| `device_channels` | `--audio-channels N`（1..8，不合法退出 2） | **强制设备声道数**（0 = 跟随手机协商的流 ✓） |
| `fill_pairs` | `--audio-fill-pairs` | 强制多声道时把 **L/R 复制进每一对** ✓；关着则只有第一对出声、多出来的对写 0 ✓ |
| `prefill_ms` | `--audio-prefill-ms N`（0..2000） | 打开后先写 N 毫秒**静音**把缓冲填上 ✓（外部经验：某些 sink"启动阈值＝整个缓冲"，不填满就不排空 ✗） |

**声道映射规则**（`on_audio_packet`，只在"设备声道 ≠ 流声道"时发生 ✓）：
源是单声道 ⇒ 复制到每个声道 ✓；源是立体声 ⇒ 按对写，`fill_pairs` 决定其余对是 L/R 还是 0 ✓；
设备比源少 ⇒ 每帧截断取前 N 个样本，并单独计数（`channel_truncated_packets` ✓）。

**摘要字段**（`--summary-json`）：`audio_device_channels` / `audio_source_channels` / `audio_upmixed_packets` / `audio_prefill_bytes` ✓
—— 上车排查"写进去了但没声音"时，用它们区分**没写进去**还是**写了没排空** ✓。

**用例**（`tests/test_alsa_audio_sink.cpp`，假表驱动 ✓）：强制 8 声道 ⇒ 设备按 8 声道打开 ✓；
`fill_pairs` 开 ⇒ 每一对都是 L/R ✓、关 ⇒ 其余对全 0（**逐帧**查 ✓）；预填 ⇒ 先一笔全 0 再一笔真音频且字节数可算 ✓；
**三个选项全默认 ⇒ 与以前完全一致** ✓（回归护栏 ✓）。