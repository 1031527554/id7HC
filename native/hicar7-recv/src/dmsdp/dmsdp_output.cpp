// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/dmsdp/DmsdpOutput.kt（toString 风格照抄，但不含载荷原文）。
#include "dmsdp/dmsdp_output.h"

#include <cstdio>

#include "common/bytes.h"

namespace hicar7::dmsdp {

const char* channel_label(DmsdpChannel channel) {
  switch (channel) {
    case DmsdpChannel::SESSION: return "业务20";
    case DmsdpChannel::CONTROL: return "控制连接";
    case DmsdpChannel::FILE_CONTROL: return "文件控制";
    case DmsdpChannel::FILE_DATA: return "文件数据";
    case DmsdpChannel::AUDIO: return "音频数据";
    case DmsdpChannel::MIC: return "麦克风数据";
  }
  return "未知通道";
}

const char* keep_alive_mode_name(KeepAliveMode mode) {
  return mode == KeepAliveMode::TCP ? "TCP" : "UDP";
}

bool is_action(const DmsdpOutput& output) {
  return std::holds_alternative<SendAction>(output) ||
         std::holds_alternative<SendDatagramAction>(output) ||
         std::holds_alternative<OpenControlListenerAction>(output) ||
         std::holds_alternative<OpenKeepAliveSocketAction>(output) ||
         std::holds_alternative<ConnectAction>(output) || std::holds_alternative<CloseAction>(output) ||
         std::holds_alternative<AudioActionOutput>(output) ||
         std::holds_alternative<MicActionOutput>(output);
}

/** 麦克风动作的一行摘要：**不打印载荷内容** ✓（只有条数/标志/帧数）。 */
std::string describe_mic_actions(const audio::MicActions& actions) {
  return "Mic(文本 " + std::to_string(actions.texts.size()) + " 条, 开监听=" +
         (actions.open_listener ? "是" : "否") + ", 关连接=" +
         (actions.close_transport ? "是" : "否") + ", 帧 " + std::to_string(actions.frames.size()) +
         " 个)";
}

/** 音频动作的名字（动作本身在 audio 层已带人类可读的 note）。 */
const char* audio_action_name(audio::AudioSessionAction::Kind kind) {
  using Kind = audio::AudioSessionAction::Kind;
  switch (kind) {
    case Kind::StartListener: return "StartListener";
    case Kind::StopListener: return "StopListener";
    case Kind::SendText: return "SendText";
    case Kind::DataPlaneReady: return "DataPlaneReady";
    case Kind::Focus: return "Focus";
    case Kind::Note: return "Note";
  }
  return "?";
}

std::string describe_audio_action(const audio::AudioSessionAction& action) {
  using Kind = audio::AudioSessionAction::Kind;
  switch (action.kind) {
    case Kind::StartListener:
      return std::string("Audio(StartListener") +
             (action.transport == audio::AudioTransport::TCP ? ", TCP)" : ", UDP)");
    case Kind::StopListener:
      return "Audio(StopListener)";
    case Kind::SendText:
      return "Audio(SendText, " + std::to_string(action.text.size()) + " 字节)";
    case Kind::DataPlaneReady:
      return "Audio(DataPlaneReady)";
    case Kind::Focus:
      return "Audio(Focus: " + action.focus.to_string() + ")";
    case Kind::Note:
      return "Audio(" + action.message + ")";
  }
  return "Audio(?)";
}

std::string describe(const DmsdpOutput& output) {
  return std::visit(
      [](const auto& value) -> std::string {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, SendAction>) {
          return std::string("Send(") + channel_label(value.channel) + ", " +
                 std::to_string(value.bytes.size()) + " 字节)";
        } else if constexpr (std::is_same_v<T, SendDatagramAction>) {
          return "SendDatagram(" + std::to_string(value.bytes.size()) + " 字节)";
        } else if constexpr (std::is_same_v<T, OpenControlListenerAction>) {
          return "OpenControlListener";
        } else if constexpr (std::is_same_v<T, OpenKeepAliveSocketAction>) {
          return "OpenKeepAliveSocket(" + std::to_string(value.remote_port) + ")";
        } else if constexpr (std::is_same_v<T, ConnectAction>) {
          return std::string("Connect(") + channel_label(value.channel) + ", " +
                 std::to_string(value.port) + ")";
        } else if constexpr (std::is_same_v<T, CloseAction>) {
          return std::string("Close(") + channel_label(value.channel) + ")";
        } else if constexpr (std::is_same_v<T, AudioActionOutput>) {
          return describe_audio_action(value.action);
        } else if constexpr (std::is_same_v<T, MicActionOutput>) {
          return describe_mic_actions(value.actions);
        } else if constexpr (std::is_same_v<T, EncryptionEnabledEvent>) {
          return std::string("EncryptionEnabled(") + keep_alive_mode_name(value.mode) + ")";
        } else if constexpr (std::is_same_v<T, TimeSyncRequestedEvent>) {
          return "TimeSyncRequested";
        } else if constexpr (std::is_same_v<T, UnhandledControlMessageEvent>) {
          return "UnhandledControlMessage(" + value.message.start_line() + ")";
        } else if constexpr (std::is_same_v<T, UnrecognizedControlPayloadEvent>) {
          return "UnrecognizedControlPayload(第 " + std::to_string(value.count) + " 个，" +
                 std::to_string(value.size) + " 字节，开头 " + common::to_hex(value.head) + ")";
        } else if constexpr (std::is_same_v<T, KeepAlivePeriodChangedEvent>) {
          return std::string("KeepAlivePeriodChanged(extended=") +
                 (value.extended ? "true" : "false") + ")";
        } else if constexpr (std::is_same_v<T, KeepAliveTimeoutEvent>) {
          return std::string("KeepAliveTimeout(") + keep_alive_mode_name(value.mode) + ")";
        } else if constexpr (std::is_same_v<T, UnhandledDeviceDataEvent>) {
          return "UnhandledDeviceData(module=" + std::to_string(value.module) + ", type=" +
                 std::to_string(value.type) + ", " + std::to_string(value.data.size()) + " 字节)";
        } else if constexpr (std::is_same_v<T, UnsupportedDeviceCommandEvent>) {
          return "UnsupportedDeviceCommand(module=" + std::to_string(value.module) + ", command=" +
                 std::to_string(value.command) + ", " + std::to_string(value.body.size()) + " 字节)";
        } else if constexpr (std::is_same_v<T, PeerDeviceInfoEvent>) {
          // 上游 toString 只带 deviceType：设备标识不进日志
          return "PeerDeviceInfo(deviceType=" + std::to_string(value.device_type) + ")";
        } else if constexpr (std::is_same_v<T, PeerServiceInfoEvent>) {
          return "PeerServiceInfo(serviceType=" + std::to_string(value.service_type) + ")";
        } else if constexpr (std::is_same_v<T, ServicesRequestedEvent>) {
          char mask[16];
          std::snprintf(mask, sizeof mask, "%x", value.mask);
          return std::string("ServicesRequested(mask=0x") + mask + ", 回应 " +
                 std::to_string(value.answered_service_ids.size()) + " 个)";
        } else if constexpr (std::is_same_v<T, ServiceStatusChangedEvent>) {
          return "ServiceStatusChanged(action=" + std::to_string(value.action) +
                 ", serviceType=" + std::to_string(value.service_type) + ")";
        } else if constexpr (std::is_same_v<T, DisconnectTypeNotifiedEvent>) {
          return "DisconnectTypeNotified(" + std::to_string(value.disconnect_type) + ")";
        } else {
          return "DisplayPortAnnounced(" + std::to_string(value.port) + ")";
        }
      },
      output);
}

} // namespace hicar7::dmsdp
