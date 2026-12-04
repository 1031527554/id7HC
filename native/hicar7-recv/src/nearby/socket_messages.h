// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/SocketMessages.kt。
//
// 「建 socket」请求与应答。资源层（外层类型 4，有线用）和消息层（外层类型 2，蓝牙用）格式相同：
//   命令 3 请求 = EA(通道) EA(业务号) EA(标签长度) 标签 EA(协议) [EA(uuid 长度) uuid]
//   命令 4 应答 = EA(状态) EA(端口) EA(通道) EA(业务号) EA(标签长度) 标签 EA(协议) [EA(uuid 长度) uuid]
// 协议是能力位，bit0 = TCP。接受回状态 0、端口、协议 1；拒绝回状态 1、端口 0、协议 0。
#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "common/bytes.h"

namespace hicar7::nearby {

using Bytes = hicar7::common::Bytes;

struct SocketRequest {
  int channel = 0;
  int business_id = 0;
  Bytes tag;
  int protocol = 0;
  std::optional<Bytes> uuid;
};

struct SocketResponse {
  int status = 0;
  int port = 0;
  int channel = 0;
  int business_id = 0;
  Bytes tag;
  int protocol = 0;
  std::optional<Bytes> uuid;
};

struct SocketMessages {
  static constexpr int OUTER_TYPE_MESSAGE = 2;
  static constexpr int OUTER_TYPE_RESOURCE = 4;

  static constexpr int CMD_CREATE_REQUEST = 3;
  static constexpr int CMD_CREATE_RESPONSE = 4;

  static constexpr int PROTOCOL_TCP = 1;
  static constexpr int STATUS_ACCEPTED = 0;
  static constexpr int STATUS_REJECTED = 1;

  // 每个字段都做越界检查；uuid 之后还有多余字节也算不合法。
  static SocketRequest parse_request(const Bytes& value);
  static Bytes encode_request(const SocketRequest& request);

  // 组命令 4 应答的完整载荷（含外层 TLV）。uuid 只在 RFCOMM 子通道的应答里带。
  static Bytes response_payload(int status, int port, int channel, int business_id, const Bytes& tag,
                                int protocol, const std::optional<Bytes>& uuid = std::nullopt);

  static SocketResponse parse_response(const Bytes& value);
};

} // namespace hicar7::nearby
