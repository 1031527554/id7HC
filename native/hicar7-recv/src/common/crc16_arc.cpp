// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/codec/Crc16Arc.kt。
#include "common/crc16_arc.h"

#include "common/error.h"

#include <array>
#include <string>

namespace hicar7::common {
namespace {

const std::array<std::uint16_t, 256>& table() {
  static const std::array<std::uint16_t, 256> t = [] {
    std::array<std::uint16_t, 256> out{};
    for (int n = 0; n < 256; ++n) {
      std::uint16_t crc = static_cast<std::uint16_t>(n);
      for (int i = 0; i < 8; ++i) {
        crc = (crc & 1u) ? static_cast<std::uint16_t>((crc >> 1) ^ 0xA001u)
                         : static_cast<std::uint16_t>(crc >> 1);
      }
      out[static_cast<std::size_t>(n)] = crc;
    }
    return out;
  }();
  return t;
}

} // namespace

std::uint16_t Crc16Arc::compute(const std::uint8_t* data, std::size_t size, std::size_t offset,
                                std::size_t length) {
  if (offset > size || length > size - offset) {
    throw RangeError("范围非法: offset=" + std::to_string(offset) +
                     " length=" + std::to_string(length) + " size=" + std::to_string(size));
  }
  const auto& t = table();
  std::uint16_t crc = 0;
  for (std::size_t i = offset; i < offset + length; ++i) {
    crc = static_cast<std::uint16_t>(
        (crc >> 8) ^ t[static_cast<std::uint8_t>((crc ^ data[i]) & 0xFFu)]);
  }
  return crc;
}

} // namespace hicar7::common
