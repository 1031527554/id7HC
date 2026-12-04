# hisight 控制面（RTSP / SETUP / 能力协商 / 视频接入）

- 日期：2026-11-26
- 上游：OpenHC `core/hisight`（GPL-3.0-only）——`RtspParser.kt`、`RtspTemplates.kt`、`ParameterText.kt`、
  `ControlFraming.kt`、`Capabilities.kt`、`HiSightReceiver.kt`、`HiSightOutput.kt`、`HiSightConfig.kt`、`AccessUnit.kt`
- 本轮新增：`src/hisight/{rtsp,parameter_text,control_framing,capabilities,hisight_config,hisight_receiver}.{h,cpp}`
- 已有（更早的切片）：`src/hisight/{video_depacketizer,uibc_encoder,access_unit,input}.*`

## 1. 分层与职责

| 模块 | 职责 |
|---|---|
| `hisight_config.h` | 车机声明的投屏能力（`GET_PARAMETER` 应答的取值来源）与取值校验 |
| `parameter_text.{h,cpp}` | `GET/SET_PARAMETER` 正文：按 CRLF 切行、查询名、`名字: 值`、分号分隔的整数列表 |
| `rtsp.{h,cpp}` | 控制消息解析（含上游兼容的 7 种非标准写法）与车机侧固定模板（ANNOUNCE/OPTIONS/SETUP/PLAY/TEARDOWN/Date） |
| `control_framing.{h,cpp}` | 控制连接分帧：`BE32 载荷长度 ‖ 载荷`，长度 1..65000 |
| `capabilities.{h,cpp}` | 能力协商：应答生成、手机选择的校验（严格/宽松规则）、`SETUP` 应答的 `Transport` 解析 |
| `hisight_receiver.{h,cpp}` | 会话状态机（明文 ANNOUNCE → 加密切换 → 能力查询/选择 → SETUP → 连视频/回控 → PLAY → 收视频 → 收尾），**实现 `session::HiSightLayer` 端口** |

编排器（`src/session/receiver_session.*`）看到的只有 `session::HiSightOutputs`（`Send`/`Connect`/
`StreamNegotiated`/`PlayAccepted`/`CloseAll`/`Note`/`Ended`），与上游的 `HiSightOutput` 一一对应。

## 2. 怎么替换 `UnavailableHiSightLayer`

`src/session/layers.cpp` 现在的生产实现是：

```cpp
HiSightLayer* ProductionLayers::hisight(const Bytes& /*session_key*/, VideoSink& /*sink*/) {
  hisight_layers_.push_back(std::unique_ptr<HiSightLayer>(new UnavailableHiSightLayer()));
  return hisight_layers_.back().get();
}
```

换成真层（`src/session/**` 不在本切片写范围内，留给编排器/服务侧接线）：

```cpp
HiSightLayer* ProductionLayers::hisight(const Bytes& session_key, VideoSink& sink) {
  HiSightConfig config(/*scr-w*/ 1280, /*scr-h*/ 720, /*width*/ 1280, /*height*/ 720, /*fps*/ 30,
                       /*dpi*/ 160, /*gop*/ std::nullopt, /*bitrate*/ std::nullopt,
                       /*touchInput*/ true, /*keyInput*/ true);
  hisight_layers_.push_back(std::unique_ptr<HiSightLayer>(new HiSightReceiver(
      session_key, config, random_, sink, /*utcOffsetMinutes*/ 480)));   // 东八区
  return hisight_layers_.back().get();
}
```

要点：`session_key` 是认证得到的 16 字节；`random_` 需活得过层（`common::RandomSource&`，可用
`session::RandomBridge` 与 auth 侧共用一份序列）；`utcOffsetMinutes` 用于 `Date` 头（上游取系统时区，
这里显式传入，测试与实机都能钉住）。`HiSightConfig` 的尺寸应按**车机屏幕**与 M0 的硬解上限填。
回控输入（`send_input`/`release_inputs`）是 `HiSightReceiver` 上的**具体类型方法**：端口里没有这两个，
编排器要发触摸时需要持有具体类型（或后续扩端口）——这是本轮明确留下的接线项。

## 3. 差分回放（本轮的主要验证手段）

上游生成了 `src/test/resources/hisight-vectors.json`（合成数据：密钥 `00..0f`、确定的 IV 序列、构造的
H.264、保留域名）。本切片把它复制到 `tests/vectors/hisight-vectors.json` 并**直接回放**：

| 段 | 条数 | 比对方式 |
|---|---|---|
| `dates` | 7 | `RtspTemplates::date(millis, UTC)` 逐字符一致（另加东八区样例） |
| `requestLines` | 18 | 方法名一致 / 该拒绝的拒绝 |
| `parser.entries` | 190 | 首行、CSeq、正文、每个头逐一比对；"更严格"的拒绝必须是**头部含控制字符**（上游允许的唯一一处更严格），且这类恰好 4 条 |
| `parser.derived` | **11412** | 逐字节截断 + 头部区域单字节替换，按上游同样的规范化摘要（SHA-256 前 12 位）比对 |
| `capabilities.get` | 7 配置 × 17 查询 | 应答正文逐字节一致 |
| `capabilities.set` | 7 配置 × ~113 正文 | 选择的视频参数、SETUP 的输入事件/vendor/源设备类型一致；`parse-error`/`trigger`/`rejected` 分类一致 |
| `capabilities.transport` | 22 | 接受/拒绝与 `server_port`/`remotectl_port` 一致 |
| `control` | **21 个会话 / 125 步** | 每一步期望的控制帧**逐字节**比对（整段线上字节累积比对，与上游 `ReceiverVectorTest` 同口径），并核对 **IV 用量**、协商尺寸与端口、结束时的 `CloseAll`/`Ended` 顺序 |
| `video` | 33 | 经 `feed_video` → `VideoSink`：帧内容（大帧按 `esSha256`）、长度、关键帧标记（NAL 5）；并验证**整段喂与逐字节喂结果相同** |

**与上游测试一致的两处容差**（都是"本实现比参考实现宽"）：
1. 不带结尾空行、Date 带时间的空 `GET_PARAMETER` 保活；
2. 少了头部结束空行、`Content-Length` 正好等于其后字节数的请求。

**参考实现报错处**（`steps[].error=true`）：共 15 步。其中 8 步本实现也报错（线上字节仍按顺序对齐，
出错前生成的应答由 `shutdown()` 补发）；7 步本实现不报错但必须写出 `Note`，此时按上游口径**只核对到
这一步之前**（各版本手机写法不一，上游 `HiSightReceiverTest` 有同样的说明）。

## 4. 与上游的差异（如实记录）

| # | 差异 | 原因 |
|---|---|---|
| 1 | `java.util.TimeZone` → `utc_offset_minutes` | 车机上没有 JVM；显式传更可测 |
| 2 | `SecureRandom` → `common::RandomSource&` 注入 | 测试要确定性的 IV 序列；实机用真随机源 |
| 3 | `MalformedMessageException` → `common::MalformedMessage`；`IllegalStateException` → `common::StateError`；`IllegalArgumentException` → `common::RangeError` | 沿用本仓库既有的错误分层（见 `common/error.h`） |
| 4 | sealed class → `session::HiSightOutputs` 的 `std::variant` | 端口类型由 `session/layers.h` 定义（编排器只认这一套） |
| 5 | `AccessUnitSink` → `session::VideoSink`；`keyframe` 由 NAL 5 推导，`gap_before` 用 `VideoGap::to_string()` | 端口里没有 `nalTypes()`；关键帧语义按"含 IDR"取 |
| 6 | `HiSightEndReason` 枚举 → `HiSightEnded{reason}` 字符串 | 端口如此；文案："本机结束""手机要求结束""手机关闭了投屏控制连接""视频连接结束""回控连接被关闭" |
| 7 | 上游向量文件里有**不成对的代理项转义**（`"\ud800"`）：本端 JSON 解码器按严格规则拒绝 | 测试侧只把**不成对**的代理项改写为 WTF-8 三字节，其余转义（含 `\u0000`）原样保留；不改向量文件、也不放松解码器 |

## 5. 未做项

- **回控接线**：`send_input`/`release_inputs` 已实现且 `UibcEncoder` 有独立测试，但端口没有这两个方法，
  编排器还没接（触摸回控是 M4）。
- **音频/麦克风**：hisight 侧没有这类通道（声音走 dmsdp，见 `docs/dmsdp.md`）。
- **真解码器与帧率**：`VideoSink` → `src/media/video_pipeline` 的接线与实测等 M0。
- **`splits` 的多种切分模式**没有逐一回放（只做了"整段"与"逐字节"两种并要求结果一致）；
  上游 `VideoDepacketizerTest` 的那些切分由 `test_hisight.cpp` 覆盖。
- **`remote` 段（UIBC 包）**没有从向量回放（`UibcEncoderTest` 的期望已在 `test_hisight.cpp` 里镜像）。

## 6. 怎么重跑

```sh
wsl -d Ubuntu-22.04 -- bash -lc 'EXCLUDE="" TEST_EXCLUDE="" sh .../tools/build/isolated.sh'
wsl -d Ubuntu-22.04 -- bash -lc 'RUNS=10 sh .../tools/build/repeat-tests.sh'
```

本次实测（2026-11-26）：

```
parser differential: 11412 cases (1765 accepted, 8427 rejected, 1218 stricter)
video wiring: 33 cases, 7 frames through the sink, 22 feed errors, 4 cases skipped (reference errors mid-stream)
control sessions: 21 sessions, 125 steps, 15 reference-error steps (7 tolerated as intentional, 8 also thrown)
16472 checks, 0 failures, 340 cases
TOTAL vector cases: 316, failures: 0
```

重复跑 **10/10 全绿**；服务二进制 564 KB、`--selftest` ok、**MAX_GLIBC=GLIBC_2.17 ≤ 2.27**；编译 0 告警。

## 7. 下一步（给编排器/服务侧）

1. 把 `ProductionLayers::hisight` 换成 `HiSightReceiver`（上面第 2 节）；
2. 编排器接回控：要么扩 `HiSightLayer` 端口加 `send_input`/`release_inputs`，要么让编排器持有具体类型；
3. `VideoSink` → `src/media/video_pipeline`（访问单元已经在端口上，形状一致）；
4. 实机联调：M0 之后确认手机侧 SETUP/PLAY 与视频端口行为（向量只覆盖到协议层）。
