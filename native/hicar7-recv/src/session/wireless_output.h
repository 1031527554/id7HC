// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/session/WirelessOutput.kt：无线编排器每个方法的返回。
//
// 一份输出里可能混着三类，**按顺序处理**：
//   · SessionOutput（与有线相同的 TCP 动作和会话事件）——照有线的规则执行；
//   · WirelessAction——要平台层执行的蓝牙、WiFi 动作；
//   · WirelessEvent——无线特有的事件，Ended 总在最后。
// 用 SocketRunner 执行时经 WirelessRunnerBridge 分流，它保证两边按这里的顺序执行（见 wireless_layers.h）。
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "auth/hicar_auth_session.h"
#include "nearby/wifi.h"
#include "session/session_types.h"

namespace hicar7::session {

// 无线连接里的平台资源，日志和结束原因里用（WirelessOutput.kt:23-35）。
enum class WirelessChannel {
  BLUETOOTH_CONTROL, // 蓝牙控制连接：扫码时手机连进来，主动回连时车机连手机
  BLUETOOTH_AUTH,    // 认证用的 RFCOMM 子通道
  WIFI_NETWORK,      // 车机开的热点
};

const char* wireless_channel_label(WirelessChannel channel);
const char* wireless_channel_name(WirelessChannel channel); // 枚举名（与上游 channel.name 一致）

// RFCOMM 子通道用 16 字节原始 UUID（与上游 java.util.UUID 的等价物）。
using RfcommUuid = common::Bytes;

// 要平台层做的蓝牙、WiFi 动作（WirelessOutput.kt:41-101）。
struct ListenRfcomm {
  int id = 0;
  WirelessChannel channel = WirelessChannel::BLUETOOTH_CONTROL;
  RfcommUuid uuid;
  int accept_id = 0;
  bool need_channel_number = false;
};

struct ConnectRfcomm {
  int id = 0;
  WirelessChannel channel = WirelessChannel::BLUETOOTH_CONTROL;
  std::string address;
  RfcommUuid uuid;
  std::optional<int> rfcomm_channel; // 有值按通道号直连，否则按 UUID 查 SDP
};

struct RfcommWrite {
  int id = 0;
  common::Bytes bytes;
};

struct RfcommClose {
  int id = 0;
};

struct StartWifiNetwork {
  int id = 0;
};

struct StopWifiNetwork {
  int id = 0;
};

using WirelessAction = std::variant<ListenRfcomm, ConnectRfcomm, RfcommWrite, RfcommClose,
                                    StartWifiNetwork, StopWifiNetwork>;

std::string to_string(const WirelessAction& action);

// 平台建好网络后交回的实际信息，全部原样写进给手机的连接串（WirelessOutput.kt:104-119）。
struct WifiNetwork {
  std::string local_ip;   // 车机在这个网络上的 IPv4，手机连它
  std::string ssid;
  std::string bssid;
  std::string passphrase;
  int frequency_mhz = 0;  // 实际中心频率；平台读不到真实信道时只能交回推测值
  nearby::WifiMode mode = nearby::WifiMode::Hotspot;

  std::string describe() const;
};

// 无线特有的事件（WirelessOutput.kt:122-174）。
struct PairingReady {
  std::string qr_code;
  std::string pin_code;
};

struct PhoneBluetoothConnected {
  std::string address;
};

struct BluetoothHandshakeCompleted {
  bool encrypted = false;
};

struct DataChannelNegotiated {
  int frequency_mhz = 0;
};

struct WifiNetworkReady {
  int frequency_mhz = 0;
};

struct ConnectionInfoSent {
  int port = 0;
  std::string phone_mac;
  std::optional<int> channel; // 只有热点格式有；直连为空
};

struct ReconnectAwaitingPhone {
  int status = 0;
};

// ── 结束原因（WirelessOutput.kt:177-218）

enum class WirelessStep {
  BLUETOOTH,
  AUTH,
  NEGOTIATION,
  WIFI_NETWORK,
  PHONE_JOIN,
};

const char* wireless_step_label(WirelessStep step);

struct WirelessEndReason {
  enum class Kind {
    LOCAL_STOP,        // 本机调用了 stop
    WIRED,             // WiFi 阶段（与有线相同的设备会话和投屏）结束了
    AUTH_FAILED,       // 认证失败
    FAILED,            // 建立 WiFi 数据通道之前的某一步失败
    RECONNECT_FAILED,  // 车机主动回连没成
    INTERNAL_ERROR,    // 编排器自己出了不该出的错
  };

  Kind kind = Kind::INTERNAL_ERROR;
  EndReason wired;         // Kind::WIRED
  auth::AuthFailure auth_failure; // Kind::AUTH_FAILED
  WirelessStep step = WirelessStep::BLUETOOTH; // Kind::FAILED
  std::string detail;      // Kind::FAILED / RECONNECT_FAILED / INTERNAL_ERROR
  bool needs_pairing = false; // Kind::RECONNECT_FAILED

  static WirelessEndReason local_stop();
  static WirelessEndReason wired_reason(const EndReason& reason);
  static WirelessEndReason auth_failed(const auth::AuthFailure& failure);
  static WirelessEndReason failed(WirelessStep step, std::string detail);
  static WirelessEndReason reconnect_failed(std::string detail, bool needs_pairing = false);
  static WirelessEndReason internal_error(std::string message);
};

std::string to_string(const WirelessEndReason& reason);

struct WirelessEnded {
  WirelessEndReason reason;
};

using WirelessEvent =
    std::variant<PairingReady, PhoneBluetoothConnected, BluetoothHandshakeCompleted,
                 DataChannelNegotiated, WifiNetworkReady, ConnectionInfoSent,
                 ReconnectAwaitingPhone, WirelessEnded>;

std::string to_string(const WirelessEvent& event);

// 与有线相同的输出（SessionOutput）也在这份列表里；用 variant 嵌套表达（WirelessOutput.kt:15-20）。
using WirelessOutput = std::variant<SessionOutput, WirelessAction, WirelessEvent>;
using WirelessOutputs = std::vector<WirelessOutput>;

// 记录用：把一条输出写成一行（与上游测试的 describe 同风格）。
std::string describe(const WirelessOutput& output);

} // namespace hicar7::session
