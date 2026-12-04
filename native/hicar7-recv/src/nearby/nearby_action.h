// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/NearbyAction.kt。
//
// NearbySession 每次调用返回的动作，**按列表顺序**处理：
//   · SendAction：要写到控制通道上的一帧（一帧一次写）；
//   · 其余都是解析出来的事件（日志与上层决策用）。
//
// 两层关系：nearby 层出的是**自己的**动作/事件；上层的 `ReceiverSession`（本仓库 src/session/，
// 未实现）负责把它们翻译成 `session::SessionAction`（写到 control 通道）与 `session::SessionEvent`。
// 带设备标识的字段（对端摘要、蓝牙地址）不进 to_string，日志里可以直接打印。
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "common/bytes.h"
#include "nearby/data_channel.h"

namespace hicar7::nearby {

using Bytes = hicar7::common::Bytes;

// 要写到控制通道上的一帧。
struct SendAction {
  Bytes frame;
};

struct HandshakeCompleted {
  std::optional<std::int64_t> peer_version;
  std::optional<std::string> peer_summary;
  bool encrypted = false;
};

struct HandshakeTimedOut {};

struct PeerBluetoothAddress {
  std::string address;
};

// 对端请求车机为某项业务新开一条 TCP（蓝牙控制通道上协议 0 的请求是开 RFCOMM 子通道）。
struct SocketRequested {
  int outer_type = 0;
  int channel = 0;
  int business_id = 0;
  Bytes raw_tag;
  int protocol = 0;
  std::optional<Bytes> uuid;
  std::string tag; // raw_tag 按 UTF-8 解
};

// 会话按协议规则自动回的拒绝。
struct SocketRequestRejected {
  int channel = 0;
  int business_id = 0;
  std::string tag;
  std::string reason;
};

struct DataChannelRequested {
  int data_channel = 0;
  WifiCapability capability;
};

struct DataChannelResult {
  int data_channel = 0;
  int result = 0;
  std::optional<int> peer_role;
  std::optional<int> frequency_mhz;
  bool accepted() const { return result == DataChannelMessages::RESULT_OK; }
};

struct WifiPeerAddress {
  std::string address;
};

struct WifiPeerBusy {};

struct WifiDisconnectRequested {};

struct WifiDisconnectAnswered {};

// 还没弄懂、会话不处理的条目，原样交出来。
struct Unhandled {
  int outer_type = 0;
  std::optional<int> tag; // 拆不成 TLV 时为空，value 是整个载荷
  Bytes value;
};

// 收到的数据不合法被丢弃（连接不断）。
struct InputDiscarded {
  std::string reason;
  int byte_count = 0;
};

// 车机主动回连时手机同意为认证开子通道。
struct AuthChannelReady {
  int port = 0;
  std::optional<Bytes> uuid;
};

struct AuthChannelRejected {
  int status = 0;
};

using NearbyAction =
    std::variant<SendAction, HandshakeCompleted, HandshakeTimedOut, PeerBluetoothAddress,
                 SocketRequested, SocketRequestRejected, DataChannelRequested, DataChannelResult,
                 WifiPeerAddress, WifiPeerBusy, WifiDisconnectRequested, WifiDisconnectAnswered,
                 Unhandled, InputDiscarded, AuthChannelReady, AuthChannelRejected>;

using NearbyActions = std::vector<NearbyAction>;

// 事件/动作的日志文本；带设备标识的字段不显示（与上游 toString 同风格）。
std::string to_string(const NearbyAction& action);

} // namespace hicar7::nearby
