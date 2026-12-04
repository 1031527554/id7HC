// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/NearbyFrame.kt。
//
// 控制通道上的一帧（有线时是第一条 TCP，蓝牙时是 RFCOMM，两者格式相同）：
//   7F | EA(外层类型) | 标志段 | EA(载荷长度) | 载荷 | CRC16 低字节 | CRC16 高字节
//   标志段 = EA(标志) EA(值长度) 值
//     明文：标志 0、没有值              → 80 80
//     加密：标志为奇数（发送时用 1），值 = TLV(1, 8 字节种子) → 81 8A 81 88 <种子>
// 加密只作用于载荷；CRC-16/ARC 覆盖从 7F 到载荷末尾（加密帧算在密文上）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "common/bytes.h"

namespace hicar7::nearby {

class NearbyFrame {
public:
  static constexpr std::uint8_t HEAD = 0x7F;
  static constexpr int SEED_TAG = 1;
  static constexpr std::size_t SEED_LENGTH = 8;
  static constexpr int FLAG_ENCRYPTED = 1;

  NearbyFrame(int outer_type, int flag, hicar7::common::Bytes flag_value,
              hicar7::common::Bytes payload);

  int outer_type() const { return outer_type_; }
  int flag() const { return flag_; }
  bool is_encrypted() const { return (flag_ & 1) == 1; }
  const hicar7::common::Bytes& flag_value() const { return flag_bytes_; }
  const hicar7::common::Bytes& payload() const { return payload_; }

  // 加密帧的 8 字节种子（明文放在标志段的 TLV 1 里）；明文帧返回空。
  // 加密帧的标志段里没有合格的种子时抛 MalformedMessage。
  hicar7::common::Bytes seed() const;

  hicar7::common::Bytes encode() const;

  static NearbyFrame plain(int outer_type, hicar7::common::Bytes payload);
  // ciphertext 必须是已经用 seed 加密过的载荷。
  static NearbyFrame encrypted(int outer_type, hicar7::common::Bytes ciphertext,
                               const hicar7::common::Bytes& seed);

  std::string describe() const {
    return "NearbyFrame(外层类型=" + std::to_string(outer_type_) + ", 标志=" +
           std::to_string(flag_) + ", 载荷 " + std::to_string(payload_.size()) + " 字节)";
  }

private:
  int outer_type_;
  int flag_;
  hicar7::common::Bytes flag_bytes_;
  hicar7::common::Bytes payload_;
};

} // namespace hicar7::nearby
