// SPDX-License-Identifier: GPL-3.0-only
#include "session/wireless_output.h"

#include <string>
#include <type_traits>

#include "common/bytes.h"
#include "nearby/wifi.h"

namespace hicar7::session {
namespace {

using common::to_hex;

// 通道名（与上游枚举名一致；本文件只用于日志/记录，不参与协议）。
const char* channel_name(SessionChannel channel) {
  switch (channel) {
  case SessionChannel::CONTROL: return "CONTROL";
  case SessionChannel::AUTH: return "AUTH";
  case SessionChannel::DMSDP_SESSION: return "DMSDP_SESSION";
  case SessionChannel::DMSDP_CONTROL: return "DMSDP_CONTROL";
  case SessionChannel::KEEPALIVE: return "KEEPALIVE";
  case SessionChannel::HISIGHT_CONTROL: return "HISIGHT_CONTROL";
  case SessionChannel::VIDEO: return "VIDEO";
  case SessionChannel::REMOTE_CONTROL: return "REMOTE_CONTROL";
  default: return "SESSION_CHANNEL";
  }
}

std::string quoted_bool(bool value) { return value ? "true" : "false"; }

std::string describe_action(const SessionAction& action) {
  return std::visit(
      [](const auto& concrete) -> std::string {
        using T = std::decay_t<decltype(concrete)>;
        if constexpr (std::is_same_v<T, ListenAction>) {
          return std::string("listen ") + channel_name(concrete.channel) + " " + concrete.host + ":" +
                 std::to_string(concrete.port);
        } else if constexpr (std::is_same_v<T, ConnectAction>) {
          return std::string("connect ") + channel_name(concrete.channel) + " " + concrete.host + ":" +
                 std::to_string(concrete.port);
        } else if constexpr (std::is_same_v<T, WriteAction>) {
          return "write " + std::to_string(concrete.id) + " " +
                 std::string(concrete.bytes.begin(), concrete.bytes.end());
        } else if constexpr (std::is_same_v<T, CloseAction>) {
          return "close " + std::to_string(concrete.id);
        } else if constexpr (std::is_same_v<T, OpenUdpAction>) {
          return "udp " + concrete.local_host + " -> " + concrete.remote_host + ":" +
                 std::to_string(concrete.remote_port);
        } else if constexpr (std::is_same_v<T, BindUdpAction>) {
          return std::string("bind-udp ") + channel_name(concrete.channel) + " " + concrete.local_host +
                 ":" + std::to_string(concrete.local_port);
        } else {
          return "datagram " + std::string(concrete.bytes.begin(), concrete.bytes.end());
        }
      },
      action);
}

} // namespace

const char* wireless_channel_label(WirelessChannel channel) {
  switch (channel) {
  case WirelessChannel::BLUETOOTH_CONTROL: return "蓝牙控制通道";
  case WirelessChannel::BLUETOOTH_AUTH: return "蓝牙认证子通道";
  case WirelessChannel::WIFI_NETWORK: return "WiFi 网络";
  }
  return "无线资源";
}

const char* wireless_channel_name(WirelessChannel channel) {
  switch (channel) {
  case WirelessChannel::BLUETOOTH_CONTROL: return "BLUETOOTH_CONTROL";
  case WirelessChannel::BLUETOOTH_AUTH: return "BLUETOOTH_AUTH";
  case WirelessChannel::WIFI_NETWORK: return "WIFI_NETWORK";
  }
  return "WIRELESS";
}

const char* wireless_step_label(WirelessStep step) {
  switch (step) {
  case WirelessStep::BLUETOOTH: return "蓝牙控制通道";
  case WirelessStep::AUTH: return "认证";
  case WirelessStep::NEGOTIATION: return "数据通道协商";
  case WirelessStep::WIFI_NETWORK: return "WiFi 组网";
  case WirelessStep::PHONE_JOIN: return "手机加入 WiFi";
  }
  return "无线阶段";
}

std::string to_string(const WirelessAction& action) {
  return std::visit(
      [](const auto& concrete) -> std::string {
        using T = std::decay_t<decltype(concrete)>;
        if constexpr (std::is_same_v<T, ListenRfcomm>) {
          return "ListenRfcomm(" + std::to_string(concrete.id) + ", " +
                 wireless_channel_name(concrete.channel) + ", " + to_hex(concrete.uuid) + ", 接受为 " +
                 std::to_string(concrete.accept_id) + ")";
        } else if constexpr (std::is_same_v<T, ConnectRfcomm>) {
          const std::string how = concrete.rfcomm_channel.has_value()
                                      ? ("通道 " + std::to_string(concrete.rfcomm_channel.value()))
                                      : "按 SDP";
          return "ConnectRfcomm(" + std::string(wireless_channel_label(concrete.channel)) + ", " + how +
                 "，地址不显示)";
        } else if constexpr (std::is_same_v<T, RfcommWrite>) {
          return "RfcommWrite(" + std::to_string(concrete.id) + ", " +
                 std::to_string(concrete.bytes.size()) + " 字节)";
        } else if constexpr (std::is_same_v<T, RfcommClose>) {
          return "RfcommClose(" + std::to_string(concrete.id) + ")";
        } else if constexpr (std::is_same_v<T, StartWifiNetwork>) {
          return "StartWifiNetwork(" + std::to_string(concrete.id) + ")";
        } else {
          return "StopWifiNetwork(" + std::to_string(concrete.id) + ")";
        }
      },
      action);
}

std::string WifiNetwork::describe() const {
  const std::string mode_text = mode == nearby::WifiMode::Direct ? "直连组" : "热点";
  return "WifiNetwork(" + mode_text + " " + local_ip + ", " + std::to_string(frequency_mhz) +
         " MHz，网络名与密码不显示)";
}

std::string to_string(const WirelessEvent& event) {
  return std::visit(
      [](const auto& concrete) -> std::string {
        using T = std::decay_t<decltype(concrete)>;
        if constexpr (std::is_same_v<T, PairingReady>) {
          return "PairingReady(内容不显示)";
        } else if constexpr (std::is_same_v<T, PhoneBluetoothConnected>) {
          return "PhoneBluetoothConnected(地址不显示)";
        } else if constexpr (std::is_same_v<T, BluetoothHandshakeCompleted>) {
          return "BluetoothHandshakeCompleted(加密=" + quoted_bool(concrete.encrypted) + ")";
        } else if constexpr (std::is_same_v<T, DataChannelNegotiated>) {
          return "DataChannelNegotiated(" + std::to_string(concrete.frequency_mhz) + " MHz)";
        } else if constexpr (std::is_same_v<T, WifiNetworkReady>) {
          return "WifiNetworkReady(" + std::to_string(concrete.frequency_mhz) + " MHz)";
        } else if constexpr (std::is_same_v<T, ConnectionInfoSent>) {
          const std::string channel = concrete.channel.has_value()
                                          ? ("信道 " + std::to_string(concrete.channel.value()))
                                          : "直连";
          return "ConnectionInfoSent(" + std::to_string(concrete.port) + "，" + channel + ")";
        } else if constexpr (std::is_same_v<T, ReconnectAwaitingPhone>) {
          return "ReconnectAwaitingPhone(状态=" + std::to_string(concrete.status) + ")";
        } else {
          return "Ended(" + to_string(concrete.reason) + ")";
        }
      },
      event);
}

WirelessEndReason WirelessEndReason::local_stop() {
  WirelessEndReason reason;
  reason.kind = Kind::LOCAL_STOP;
  return reason;
}

WirelessEndReason WirelessEndReason::wired_reason(const EndReason& wired) {
  WirelessEndReason reason;
  reason.kind = Kind::WIRED;
  reason.wired = wired;
  return reason;
}

WirelessEndReason WirelessEndReason::auth_failed(const auth::AuthFailure& failure) {
  WirelessEndReason reason;
  reason.kind = Kind::AUTH_FAILED;
  reason.auth_failure = failure;
  return reason;
}

WirelessEndReason WirelessEndReason::failed(WirelessStep step, std::string detail) {
  WirelessEndReason reason;
  reason.kind = Kind::FAILED;
  reason.step = step;
  reason.detail = std::move(detail);
  return reason;
}

WirelessEndReason WirelessEndReason::reconnect_failed(std::string detail, bool needs_pairing) {
  WirelessEndReason reason;
  reason.kind = Kind::RECONNECT_FAILED;
  reason.detail = std::move(detail);
  reason.needs_pairing = needs_pairing;
  return reason;
}

WirelessEndReason WirelessEndReason::internal_error(std::string message) {
  WirelessEndReason reason;
  reason.kind = Kind::INTERNAL_ERROR;
  reason.detail = std::move(message);
  return reason;
}

std::string to_string(const WirelessEndReason& reason) {
  switch (reason.kind) {
  case WirelessEndReason::Kind::LOCAL_STOP:
    return "本机停止";
  case WirelessEndReason::Kind::WIRED:
    return session::to_string(reason.wired);
  case WirelessEndReason::Kind::AUTH_FAILED:
    return "认证失败（" + reason.auth_failure.to_string() + "）";
  case WirelessEndReason::Kind::FAILED:
    return std::string(wireless_step_label(reason.step)) + "失败（" + reason.detail + "）";
  case WirelessEndReason::Kind::RECONNECT_FAILED:
    return "主动回连没成（" + reason.detail + "）";
  case WirelessEndReason::Kind::INTERNAL_ERROR:
    return "内部错误（" + reason.detail + "）";
  }
  return "未知结束原因";
}

std::string describe(const WirelessOutput& output) {
  if (std::holds_alternative<SessionOutput>(output)) {
    const SessionOutput& common = std::get<SessionOutput>(output);
    if (std::holds_alternative<SessionEvent>(common)) {
      return "event " + std::get<SessionEvent>(common).to_string();
    }
    return describe_action(std::get<SessionAction>(common));
  }
  if (std::holds_alternative<WirelessAction>(output)) {
    const WirelessAction& action = std::get<WirelessAction>(output);
    if (std::holds_alternative<ListenRfcomm>(action)) {
      const ListenRfcomm& listen = std::get<ListenRfcomm>(action);
      return "rfcomm-listen " + std::string(wireless_channel_name(listen.channel)) + " " +
             to_hex(listen.uuid);
    }
    if (std::holds_alternative<ConnectRfcomm>(action)) {
      const ConnectRfcomm& connect = std::get<ConnectRfcomm>(action);
      const std::string how = connect.rfcomm_channel.has_value()
                                  ? ("通道 " + std::to_string(connect.rfcomm_channel.value()))
                                  : "按 SDP";
      return "rfcomm-connect " + std::string(wireless_channel_name(connect.channel)) + " " +
             to_hex(connect.uuid) + " " + how;
    }
    if (std::holds_alternative<RfcommWrite>(action)) {
      const RfcommWrite& write = std::get<RfcommWrite>(action);
      return "rfcomm-write " + std::to_string(write.id) + " " +
             std::string(write.bytes.begin(), write.bytes.end());
    }
    if (std::holds_alternative<RfcommClose>(action)) {
      return "rfcomm-close " + std::to_string(std::get<RfcommClose>(action).id);
    }
    if (std::holds_alternative<StartWifiNetwork>(action)) return "wifi-start";
    return "wifi-stop";
  }
  return "event " + to_string(std::get<WirelessEvent>(output));
}

} // namespace hicar7::session
