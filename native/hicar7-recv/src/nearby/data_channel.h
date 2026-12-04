// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/DataChannel.kt（WifiCapability、DataChannelRefusal、
// DataChannelMessages）。
//
// 数据通道协商只在**蓝牙控制通道**上出现，车机是应答方：
//   命令 1 请求（手机 → 车机）：EA(数据通道) TLV(3, 能力串)
//   命令 2 应答（车机 → 手机）：接受 EA(数据通道) EA(1) TLV(3, 角色 1 字节 ‖ EA(频率 MHz))
//                              拒绝 EA(数据通道) EA(2 忙 / 255 没有可用数据通道)
//   命令 7 结果（手机 → 车机）：EA(数据通道) EA(结果) [TLV(3, 角色 1 字节 ‖ EA(频率 MHz))]
// 能力串是一串 `EA(tag) EA(值)`，没有长度字段；值按 7 位一组、末字节最高位置 1 的写法读（最多 9 字节）。
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "common/byte_reader.h"
#include "common/byte_writer.h"
#include "common/bytes.h"

namespace hicar7::nearby {

using Bytes = hicar7::common::Bytes;

// 手机在协商请求里报的 WiFi 能力。没出现的 tag 对应字段为空；同一个 tag 多次出现以最后一次为准。
class WifiCapability {
public:
  std::optional<bool> can_be_group_owner;
  std::optional<bool> can_be_group_client;
  std::optional<bool> supports_2g;
  std::optional<bool> supports_5g;
  std::optional<std::uint64_t> channel_bitmap; // tag 5 原值
  std::optional<bool> dual_band;
  std::optional<int> connected_frequency_mhz; // tag 7；0 表示没连
  // 不认识的 tag 与值，保持出现顺序。
  std::vector<std::pair<int, std::int64_t>> other_fields;
  // 能力串从第几个字节起解不了；整串都解开了为空。
  std::optional<int> unparsed_from;
  std::optional<Bytes> incomplete_raw;

  // 位图里已知含义的 5 GHz 信道；没有 tag 5 时返回 nullopt。
  std::optional<std::vector<int>> channels_5g() const;

  // 2.4 GHz 只要手机没明说不支持；5 GHz 要手机报了支持，且报了位图时该信道在位图里。
  bool can_use(int frequency_mhz) const;

  std::string describe() const;
};

// 拒绝数据通道协商时回给手机的结果值。
enum class DataChannelRefusal {
  BUSY = 2,       // 正忙
  NO_CHANNEL = 255, // 没有可用的数据通道
};

struct DataChannelMessages {
  static constexpr int CMD_REQUEST = 1;
  static constexpr int CMD_RESPONSE = 2;
  static constexpr int CMD_RESULT = 7;
  static constexpr int TAG_DETAIL = 3;
  static constexpr int RESULT_OK = 1;

  static constexpr int TAG_GROUP_OWNER = 1;
  static constexpr int TAG_GROUP_CLIENT = 2;
  static constexpr int TAG_2G = 3;
  static constexpr int TAG_5G = 4;
  static constexpr int TAG_CHANNEL_BITMAP = 5;
  static constexpr int TAG_DUAL_BAND = 6;
  static constexpr int TAG_CONNECTED_FREQUENCY = 7;

  static constexpr int MAX_BITMAP_BYTES = 9;

  struct Request {
    int data_channel = 0;
    WifiCapability capability;
  };

  struct Result {
    int data_channel = 0;
    int result = 0;
    std::optional<int> role;
    std::optional<int> frequency_mhz;
  };

  // 必须带 TLV 3（能力串）；其他 TLV 忽略。能力串解不完整不算错。
  static Request parse_request(const Bytes& value);

  // 不因格式抛异常：从解不了的字节起忽略，只用前面解出来的字段。
  static WifiCapability parse_capability(const Bytes& bytes);

  static Bytes accept_payload(int data_channel, int role, int frequency_mhz);
  static Bytes refuse_payload(int data_channel, DataChannelRefusal refusal);
  static Result parse_result(const Bytes& value);
  static Bytes request_value(int data_channel, const Bytes& capability);

  // 7 位一组、低位组在前，最高位为 1 的字节是最后一个。
  static std::uint64_t read_bitmap(hicar7::common::ByteReader& r);
  static hicar7::common::ByteWriter& write_bitmap(hicar7::common::ByteWriter& w,
                                                  std::uint64_t bitmap);
};

} // namespace hicar7::nearby
