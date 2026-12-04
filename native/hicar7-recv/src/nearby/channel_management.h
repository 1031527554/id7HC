// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/ChannelManagement.kt。
//
// 通道管理（外层类型 0）的载荷：一串 TLV，tag 成对出现，奇数是请求、偶数是对应应答。
//   1/2 通道管理版本（小端无符号整数，手机发 5，车机自报 2）
//   3/4 摘要（手机发 12 位十六进制 + 结尾 NUL）/ deviceId 文本
//   5/6 加密开关（首字节 0 = 明文，非 0 = 加密；收到后本连接立即切换）
//   7/8 发送方的蓝牙地址文本   15 connectId（6 位十进制文本）
#pragma once

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include "common/bytes.h"
#include "nearby/tlv.h"

namespace hicar7::nearby {

struct ChannelManagement {
  static constexpr int OUTER_TYPE = 0;

  static constexpr int TAG_VERSION_REQUEST = 1;
  static constexpr int TAG_VERSION_RESPONSE = 2;
  static constexpr int TAG_SUMMARY_REQUEST = 3;
  static constexpr int TAG_SUMMARY_RESPONSE = 4;
  static constexpr int TAG_ENCRYPTION_REQUEST = 5;
  static constexpr int TAG_ENCRYPTION_RESPONSE = 6;
  static constexpr int TAG_BLUETOOTH_REQUEST = 7;
  static constexpr int TAG_BLUETOOTH_RESPONSE = 8;
  static constexpr int TAG_CONNECT_ID = 15;

  static constexpr int LOCAL_VERSION = 2;
  static constexpr int CONNECT_ID_MIN = 100000;
  static constexpr int CONNECT_ID_MAX = 999999;

  struct Version {
    bool request = false;
    std::int64_t version = 0;
  };
  struct Summary {
    bool request = false;
    Bytes raw;
    std::string text() const { return text_of(raw); }
  };
  struct Encryption {
    bool request = false;
    bool enabled = false;
  };
  struct BluetoothAddress {
    bool request = false;
    Bytes raw;
    std::string text() const { return text_of(raw); }
  };
  struct ConnectId {
    Bytes raw;
  };
  struct Unknown {
    Tlv tlv;
    explicit Unknown(Tlv t) : tlv(std::move(t)) {}
  };

  using Item = std::variant<Version, Summary, Encryption, BluetoothAddress, ConnectId, Unknown>;

  // 任何一条不合法都抛 MalformedMessage，此时整帧作废。
  static std::vector<Item> decode(const Bytes& payload);

  static Bytes connect_id_value(int connect_id);

  // 文本字段按 UTF-8 解，去掉结尾的 NUL。
  static std::string text_of(const Bytes& raw);
};

} // namespace hicar7::nearby
