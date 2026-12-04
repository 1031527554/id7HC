# dmsdp 核心：已交付的层次（编解码 + 保活 + 会话状态机 + 设备消息分派）

- 日期：2026-11-26
- 任务：`task-27`（编解码，已交付）+ `task-29`（会话状态机最小切片，已交付）+ **`task-32`（DeviceMessageHandler，本次交付）**
- 上游依据：`hicar-id7/src/OpenHC/core/dmsdp/`（只读；`git status` 0 改动）
- 结论速览：**编解码、保活规则、会话状态机（首轮协商 → 控制监听 → 加密切换 → 保活 → 时间同步）与设备消息分派（101/102/103/104/105 + 显示端口 + 服务声明）都已逐字节验证**；
  **只剩音频/麦克风/文件分享**（见 §3）。

## 1. 已交付

### 1.1 task-27：纯编解码 + 保活规则

| 文件 | 对应上游 | 内容 |
|---|---|---|
| [`src/dmsdp/framing.{h,cpp}`](../native/hicar7-recv/src/dmsdp/framing.h) | `Framing.kt`(159)、`Codecs.kt`(64) | 业务 20 会话帧 `0x7F‖EA(module)‖EA(len)‖载荷‖CRC16`（编码/协商应答/流式拆帧）；控制帧 `标志‖BE16 长度‖载荷`（编码/流式拆帧）；设备记录 `$‖module‖type‖BE16 长度‖数据`（多条解析/编码）；`put/read_s32_be`、严格 UTF-8 |
| [`src/dmsdp/dmsdp_message.{h,cpp}`](../native/hicar7-recv/src/dmsdp/dmsdp_message.h) | `DmsdpMessage.kt`(124) | RTSP 风格文本消息：`parse`、`looks_like_text`、`encode`、`header`（大小写不敏感）、`has_duplicate_headers`、`content_length_matches`；含"缺空行/只用 LF/只有首行"三种容错 |
| [`src/dmsdp/keep_alive.{h,cpp}`](../native/hicar7-recv/src/dmsdp/keep_alive.h) | `KeepAlive.kt`(128) | `TcpKeepAlive`（1 秒一轮、连续 10 轮无 GET 判失活、首个 GET 后主动发、停顿不追补）；`UdpKeepAlive`（兼容/扩展格式与周期参数、偶数轮连发、窗口 = 周期×retry÷2）；UDP 保活数据报的 `seal`/`open`（`0xAB‖BE16‖IV‖密文`） |
| [`tests/test_dmsdp.cpp`](../native/hicar7-recv/tests/test_dmsdp.cpp) | 见下 | 20 个用例 / 372 条断言 |

### 1.2 task-29：会话状态机最小切片

| 文件 | 对应上游 | 内容 |
|---|---|---|
| [`src/dmsdp/dmsdp_output.{h,cpp}`](../native/hicar7-recv/src/dmsdp/dmsdp_output.h) | `DmsdpOutput.kt`(339) | 通道枚举、保活方式、动作（`Send`/`SendDatagram`/`OpenControlListener`/`OpenKeepAliveSocket`/`Connect`/`Close`）与事件（含 task-32 新增的 `PeerDeviceInfo`/`PeerServiceInfo`/`ServicesRequested`/`ServiceStatusChanged`/`DisconnectTypeNotified`/`DisplayPortAnnounced`）。音频/文件分享的动作与事件留到对应切片 |
| [`src/dmsdp/dmsdp_config.{h,cpp}`](../native/hicar7-recv/src/dmsdp/dmsdp_config.h) | `DmsdpConfig.kt`(236) | 主机/网络字段 + **声明服务所需的子配置**：`Display`（含 `videoWidth/videoHeight/codec/gop/bitrate` 与校验）、`Service`（服务类型/ID/属性/状态）、`Speaker`（本轮只取"哪种编码 + 是否多音频总线"与属性 2102 的组装）、`Mic`（可选 profile）、扩展服务；服务 ID 唯一性校验。`FileShare` 与扬声器的传输方式/按手机退回 AAC 属音频、文件分享切片 |
| [`src/dmsdp/dmsdp_session.{h,cpp}`](../native/hicar7-recv/src/dmsdp/dmsdp_session.h) | `DmsdpSession.kt`(611) | 状态机：`feed(SESSION/CONTROL)`、`control_listener_ready`、`on_connected`、`on_closed`、`on_datagram`、`on_tick`、`send_device_data`、`close`、`next_tick_at_millis`。含 AesCtr 加密切换、逐帧加密状态判定、认不出载荷的计数上报（前 3 个 + 之后每第 100 个）、`failed`/`closed` 生命周期，**以及设备记录分派**（见 1.3） |
| [`tests/test_dmsdp_session.cpp`](../native/hicar7-recv/tests/test_dmsdp_session.cpp) | 见下 | **21 个用例** |
| [`tests/dmsdp_cross_vectors.h`](../native/hicar7-recv/tests/dmsdp_cross_vectors.h) | `CrossVectors.kt` | **脚本生成**（`tools/vectors/make_dmsdp_cross_vectors.py`）：33 个上游交叉向量常量，含出处与字节数注释 |

### 1.3 task-32：DeviceMessageHandler（设备消息分派）

| 文件 | 对应上游 | 内容 |
|---|---|---|
| [`src/dmsdp/device_message_handler.{h,cpp}`](../native/hicar7-recv/src/dmsdp/device_message_handler.h) | `DeviceMessageHandler.kt`(231) | 命令分派 **101 设备信息 / 102 服务信息 / 103 服务状态 / 104 服务请求 / 105 断开类型**、其余命令交 `UnsupportedDeviceCommand`；本机 101（字段顺序与取值都是线上格式）、服务声明（显示 → 扬声器 → 麦克风 → 扩展）、`service_object`（102 的内容）、`parse_service`、**`parse_display_port`（module 5 的 101，端口必须精确匹配）**、EA 完整解码（`decode_complete`） |
| [`tests/test_dmsdp_handler.cpp`](../native/hicar7-recv/tests/test_dmsdp_handler.cpp) | `DeviceMessageHandlerTest.kt`(216) + `ControlSessionTest` | **13 个用例** |

**镜像的上游期望值**：
- `DeviceMessageHandlerTest` **全部 9 个用例**，其中 6 条**与另一份实现逐字节一致**：`DEVICE_101_REPLY_DISPLAY`、`DEVICE_101_REPLY_PLAIN`、`DEVICE_101_REPLY_MIN`（最小显示 800×480/1.0/160/60）、`DEVICE_102_DISPLAY`、`DEVICE_102_DISPLAY_MIN`、`PHONE_101`（输入）。另有 JSON 类型（deviceType=4、port=-1、businessId=1、2003=完整车型编号、4001 是浮点且整数值也带小数点）、"同一连接只回一次本机 101 + 设备 ID 钉住"、104 只回已声明服务（显示/扩展服务各按服务类型位）、103/105 只出事件不应答、未知命令（106/110/0/0x3FFF）、**21 条格式错误**、重复 JSON 键取最后一个、异常信息不带手机标识。
- `ControlSessionTest`：`deviceRecordsAreDispatchedInOrder`（5 条记录按序分派 + 半条记录报错）、`displayPortMustBeExact`（4 个合法端口逐字节 + 5 条非法 + 命令非 101 交 `UnsupportedDeviceCommand`）。
- **本任务的验收条件**：加密控制连接上"手机 104 请求 → 车机回 102"（`session_service_request_answers_service_info_over_control`）——解出的记录数据与交叉向量 `DEVICE_102_DISPLAY` **逐字节一致**，且应答先于 `ServicesRequested` 事件（与上游 reply/emit 顺序一致）。

## 2. 实测

| 项 | 结果 |
|---|---|
| 全部单元测试 | **11014 checks，0 failures，261 cases**（task-32 本轮 +127 checks / +13 cases，原有 10887 无回归） |
| 机器向量 | **316 条，0 failures**（无回归） |
| 编译告警 | **0**（`-Wall -Wextra -Wpedantic`） |
| 重复跑 | `repeat-tests.sh` **10/10** 全绿（本切片的测试全部注入时间与随机，无线程、无 sleep） |
| 服务二进制 | 524 KB、`--selftest` ok、**MAX_GLIBC=2.17 ≤ 2.27**；`build-zig.sh` 另报 `VERDICT: OK` |
| 上游 | `OpenHC` / `mgu-store` 均 **0 改动** |

重跑：

```sh
wsl -d Ubuntu-22.04 -- bash -lc 'EXCLUDE="" TEST_EXCLUDE="" sh /mnt/c/Users/<本机用户目录>/Documents/deepseek-harness/default-workspace/hicar-id7/tools/build/isolated.sh'
wsl -d Ubuntu-22.04 -- bash -lc 'RUNS=10 sh /mnt/c/Users/<本机用户目录>/Documents/deepseek-harness/default-workspace/hicar-id7/tools/build/repeat-tests.sh'
```

## 3. **仍未做**的部分（诚实清单）

| 未做 | 上游体量 | 原因 / 影响 |
|---|---|---|
| 音频（`SpeakerSession`、`MicSession`、`audio/*`）、文件分享（`IncomingFileTransfer`、文件控制/数据连接） | ~2500 行 | 设计文档标为实验性；音频注入链路要等 M0 实测（[`media-input-path.md`](media-input-path.md) §5）。相关动作/事件（`OpenAudioListeners`、`FileOffered`）也**未**放进 `DmsdpOutput` |
| 扬声器声明里的"按手机退回 AAC / 传输方式选择 / 按手机改 UDP" | `DmsdpConfig.Speaker` 其余部分 | 需要记录手机设备信息（101）并按手机编号决策，属音频切片；本轮 `SpeakerConfig` 只提供 `audioProfile` 与多音频总线开关 |
| `DmsdpConfig.FileShare`（文件分享时限） | 30 行 | 同上 |
| 音频/麦克风/文件分享相关的上游用例（`AudioSessionTest`、`SpeakerSessionTest`、`MicSessionTest`、`FileShareTest` 等） | — | 依赖上面几项 |

## 4. 与上游的差异（已记档）

| 差异 | 说明 |
|---|---|
| sealed class / sealed interface → 扁平 `std::variant` | 动作与事件在同一个 `DmsdpOutputs`（`vector<variant>`）里按产生顺序混排，语义与上游一致；取值用 `holds_alternative`/`std::get_if`，判断用 `is_action`/`is_event` |
| `DeviceMessageHandler` 的 `reply`/`emit` 回调 → 一个 reply 回调 + 直接向 `out` 追加事件 | 顺序与上游一致（101：先应答再事件；104：逐条应答后再 `ServicesRequested`）。**不变量**：`handle()` 只把事件写进 `out`，应答只走回调 |
| `DeviceMessageHandler` **按值保存 config** | 上游是 Kotlin 引用；C++ 里 `DeviceMessageHandler(config())` 会悬垂（本项目已踩过"临时对象"的坑），所以构造时拷贝一份并在文档里写明 |
| **重复 JSON 键取最后一个** | kotlinx 的树解析遇重复键取最后一个；我们的 `JsonValue::find` 取第一个。处理器内部用局部 `last_member()` 取最后一个（`duplicateJsonKeysKeepLastValue` 用例锁住这一点）。`JsonValue`/`JsonCodec` 本身没改（属 `src/common`，不在本切片范围） |
| 缩放比例格式化用 `format_density` | 上游 `Double.toString`：整数值也带小数点（`2.0`）。我们取"最短往返十进制 + 整数补 `.0`"；**局限**：极大/极小值上游写 `1.0E20`、我们写 `1e+20`（缩放比例不会到那个量级） |
| `strict_utf8` 复用 `dmsdp::strict_utf8` | 与上游 `strictUtf8` 同源（`framing.{h,cpp}` 已有），错误文案一致 |
| 交叉向量由脚本从上游 Kotlin 生成 | `tools/vectors/make_dmsdp_cross_vectors.py` → `tests/dmsdp_cross_vectors.h`；**本轮新增的 6 条设备向量**用同样的机械提取写进 `test_dmsdp_handler.cpp`（见 §5 第 6 条） |
| 严格 UTF-8 / 错误文案 | 保持上游中文原文，便于与上游日志逐字对照 |
| 测试里不用真 sleep/真随机 | 时间与随机全部注入（`SequenceRandom` 与上游同构：(index+k)×37+11） |

## 5. 踩到并修掉的坑（留给后来者）

1. **对临时 `optional` 取 `*` 交给断言宏会悬垂**（task-27 记的）：`CHECK_EQ(*msg.header("CSeq"), …)` 里临时对象在声明结束即销毁，`-Wdangling-gsl` 会报。测试里统一"先落到具名变量"。
2. **`Bytes` 没有 `operator+`**：拼接要用显式 helper（`cat()`），顺手也避免把临时对象传下去。
3. **长度不全的控制帧不是错误，是半包**：`hex("ab002041424344")`（声明 32 字节、实际只有 4 字节后续）不会抛异常，解码器会继续等——想构造"加密协商完成前的密文帧"必须用**格式完整**的帧（`ControlFrames::encode(FLAG_ENCRYPTED, 16 字节)`）。
4. **"看起来合法"的用例要对着上游核对**：我一开始把 `Content-Length` 与正文**相符**的加密选择请求当成非法用例，实际它合法（那一刻它会正常切到加密）。镜像上游用例时不要凭直觉加料。
5. **别用 PowerShell 的 `Get-Content -Raw` + `Set-Content` 往返带中文的源码**（可能按 ANSI 解释再按 UTF-8 写出，把注释变成乱码）。非 ASCII 文件优先用编辑工具改；批处理用 `[System.IO.File]::ReadAllText/WriteAllText` + 显式 `UTF8Encoding($false)`。
6. **长十六进制常量必须机械提取，手抄必错**：本轮 6 条设备交叉向量从 `CrossVectors.kt` 提取后，我**手抄进测试文件时把其中一条（`kDevice102DisplayMin`）抄多了两个十六进制字符**（应为 402 个、写成 404 个，第一个不同处落在第 119 个字符），表现为断言失败、很容易被误判成实现问题。做法：脚本提取 → 写入 → **再用脚本把测试文件里的常量与上游逐一复核**（六条全 OK 才算数）。
7. **"截断"要截在明文上**：`deviceRecordsAreDispatchedInOrder` 最后的半条记录用例，上游截的是**明文记录**（`phone.record(...).copyOf(12)` 后再包成完整控制帧）；我先是把**外层控制帧**截短，结果被当成半包继续等、不报错。语义差别：外层帧不完整 = 等更多数据；内层记录声明长度 > 实际 = 格式错误。

## 6. 下一步（给接手的切片）

1. **编排器接线**：`ReceiverSession` 把 nearby/auth/dmsdp 的动作事件翻译成 `src/session` 的 `SessionAction/Event`，驱动 `src/io` 的 `SocketRunner`（`DMSDP_SESSION`/`DMSDP_CONTROL`/`KEEPALIVE` 通道已预留）。dmsdp 这一层现在已经"控制连接上的设备与服务协商闭环"，可以接线了。
2. **hisight 控制面**（RTSP/SETUP）——投屏前的最后一块协议；`DisplayPortAnnounced` 已经能把端口交给上层。
3. 最后才是音频/麦克风/文件分享——**继续等 M0 的音频链路实测结论**；但 `SpeakerSession` 的纯编解码部分（`audio/AudioDepacketizer.kt` 825 行）可以先做，它有独立向量。
