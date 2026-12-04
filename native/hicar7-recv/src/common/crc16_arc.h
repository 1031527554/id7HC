// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/codec/Crc16Arc.kt。
//
// CRC-16/ARC：多项式 0x8005（反射形式 0xA001 逐位右移），初值 0，输入输出都反射，无最终异或。
// 公开校验值：ASCII "123456789" → 0xBB3D。无状态，线程安全。
#pragma once

#include <cstddef>
#include <cstdint>

namespace hicar7::common {

struct Crc16Arc {
  // 计算 data[offset, offset+length) 的 CRC。范围越界抛 RangeError。
  static std::uint16_t compute(const std::uint8_t* data, std::size_t size, std::size_t offset,
                               std::size_t length);
  static std::uint16_t compute(const std::uint8_t* data, std::size_t size) {
    return compute(data, size, 0, size);
  }
};

} // namespace hicar7::common
