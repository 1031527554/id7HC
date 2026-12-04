// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/dmsdp/DmsdpOutput.kt。
//
// DmsdpSession 各方法的返回：动作与事件按产生顺序混排在同一个列表里，调用方按顺序处理。
// 上游用 sealed class；这里用一个扁平 std::variant（顺序不变，取值用 is_action/describe 或
// std::holds_alternative / std::get_if）。
//
// **本轮范围**：只包含"首轮协商 + 控制监听 + 加密切换 + 保活 + 时间同步"用到的动作与事件。
// 音频/麦克风/文件分享的动作与事件（OpenAudioListeners、FileOffered 等）留到对应切片，
// 届时再按上游补齐。设备消息由 `DeviceMessageHandler`（**已移植** ✓）产出下面的 PeerXxx 事件 ✓。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include "common/bytes.h"
#include "common/json.h"
#include "dmsdp/audio/audio_session.h"
#include "dmsdp/audio/mic_session_state.h"   // MicActions（麦克风动作透传用 ✓）
#include "dmsdp/dmsdp_message.h"

namespace hicar7::dmsdp {

using common::Bytes;

// DmsdpOutput.kt:8-26
enum class DmsdpChannel {
  SESSION,       // 业务 20 的 TCP：只承载首轮 16 字节协商
  CONTROL,       // 控制连接：文本控制消息与 `$` 设备消息，协商后全程加密
  FILE_CONTROL,  // 文件分享控制（**未移植** ✓ —— 确实是空白项）
  FILE_DATA,     // 文件分享数据（**未移植** ✓）
  AUDIO,         // 音频数据（**已移植** ✓：音频数据会话 + 拆包 + 播放）
  MIC,           // 麦克风数据（**已移植** ✓：采集 + 上行打包 + 会话）
};

const char* channel_label(DmsdpChannel channel);

// DmsdpOutput.kt:29-35
enum class KeepAliveMode { TCP, UDP };
const char* keep_alive_mode_name(KeepAliveMode mode);

// ── 动作（DmsdpOutput.kt:41-…）
struct SendAction {
  DmsdpChannel channel = DmsdpChannel::CONTROL;
  Bytes bytes; // 已是完整线上字节
};
struct SendDatagramAction {
  Bytes bytes;
};
struct OpenControlListenerAction {};
/** 开一个**麦克风**数据监听（端口由系统分配；开好后调用 `mic_listener_ready(port)` ✓）。 */
struct OpenMicListenerAction {};
struct OpenKeepAliveSocketAction {
  int remote_port = 0;
};
struct ConnectAction {
  DmsdpChannel channel = DmsdpChannel::CONTROL;
  int port = 0;
};
struct CloseAction {
  DmsdpChannel channel = DmsdpChannel::CONTROL;
};

// ── 音频数据会话（M6b）：把 AudioSession 决定的动作原样带出，I/O 由调用方做。
// 音频状态机自己不做 I/O（见 docs/audio.md §7），所以这里不重新定义一套动作，
// 直接把 `audio::AudioSessionAction` 透传（含 StartListener/SendText/DataPlaneReady/Note/StopListener）。
struct AudioActionOutput {
  audio::AudioSessionAction action;
};

// ── 麦克风数据会话：同理**透传** `audio::MicActions`（要发的文本、开监听/关连接两个标志、推流帧）。
// 麦克风状态机也不做 I/O（见 src/dmsdp/audio/mic_session_state.h）✓
struct MicActionOutput {
  audio::MicActions actions;
};

// ── 事件
struct EncryptionEnabledEvent { // DmsdpOutput.kt:116
  KeepAliveMode mode = KeepAliveMode::TCP;
};
struct TimeSyncRequestedEvent { // DmsdpOutput.kt:124：三个值原样字符串，本层不解释
  std::string time_server_port;
  std::string time_us_high;
  std::string time_us_low;
};
struct UnhandledControlMessageEvent { // DmsdpOutput.kt:132
  DmsdpMessage message;
};
struct UnrecognizedControlPayloadEvent { // DmsdpOutput.kt:146
  static constexpr std::size_t HEAD_BYTES = 48;
  int count = 0;
  std::size_t size = 0;
  Bytes head;
};
struct KeepAlivePeriodChangedEvent { // DmsdpOutput.kt:161
  bool extended = false;
};
struct KeepAliveTimeoutEvent { // DmsdpOutput.kt:166
  KeepAliveMode mode = KeepAliveMode::TCP;
};
struct UnhandledDeviceDataEvent { // DmsdpOutput.kt:219
  std::uint32_t module = 0;
  std::int32_t type = 0;
  Bytes data;
};
struct UnsupportedDeviceCommandEvent { // DmsdpOutput.kt:211
  std::uint32_t module = 0;
  int command = 0;
  Bytes body;
};

// ── 设备与服务消息（DeviceMessageHandler 产出；DmsdpOutput.kt 的 PeerDeviceInfo 等）
// 手机的设备信息（命令 101）。device_id 是手机标识，**不参与 describe**（不进日志）。
struct PeerDeviceInfoEvent {
  std::string device_id;
  std::int64_t device_type = 0;
  common::JsonValue device; // 整条 JSON 原样交出（未知属性保留）
};
// 手机的服务信息（命令 102）。
struct PeerServiceInfoEvent {
  std::int64_t service_type = 0;
  std::string service_id;
  common::JsonValue service;
};
// 手机请求服务列表（命令 104）。mask 是 32 位无符号掩码；answered_service_ids 是这次回了 102 的本机服务。
struct ServicesRequestedEvent {
  std::uint32_t mask = 0;
  std::vector<std::string> answered_service_ids;
};
// 服务状态通知（命令 103），不需要应答。action 的取值含义未确认，原样交出。
struct ServiceStatusChangedEvent {
  std::int32_t action = 0;
  std::int64_t service_type = 0;
  std::string service_id;
  common::JsonValue service;
};
// 手机告知的断开类型（命令 105）。
struct DisconnectTypeNotifiedEvent {
  std::int32_t disconnect_type = 0;
};
// 手机给出 HiSight 投屏控制端口（module 5 的命令 101）：车机去连「手机 IP : port」。
struct DisplayPortAnnouncedEvent {
  int port = 0;
};

using DmsdpOutput =
    std::variant<SendAction, SendDatagramAction, OpenControlListenerAction, OpenKeepAliveSocketAction,
                 ConnectAction, CloseAction, AudioActionOutput, MicActionOutput, EncryptionEnabledEvent,
                 TimeSyncRequestedEvent, UnhandledControlMessageEvent, UnrecognizedControlPayloadEvent,
                 KeepAlivePeriodChangedEvent, KeepAliveTimeoutEvent, UnhandledDeviceDataEvent,
                 UnsupportedDeviceCommandEvent, PeerDeviceInfoEvent, PeerServiceInfoEvent,
                 ServicesRequestedEvent, ServiceStatusChangedEvent, DisconnectTypeNotifiedEvent,
                 DisplayPortAnnouncedEvent>;
using DmsdpOutputs = std::vector<DmsdpOutput>;

// 前八个是动作（要调用方做 I/O），其余是事件。麦克风不另立动作：`MicActionOutput` 整体透传
// `MicActions`（文本/开监听/关连接/帧），调用方直接读它的字段 ✓（与音频同一套做法 ✓）。
bool is_action(const DmsdpOutput& output);
// 是否属于事件（与 is_action 互补）。
inline bool is_event(const DmsdpOutput& output) { return !is_action(output); }

// 日志用（不含密钥、不含载荷原文）。
std::string describe(const DmsdpOutput& output);

} // namespace hicar7::dmsdp
