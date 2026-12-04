// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/codec/Ea.kt。
#include "common/ea.h"

#include "common/error.h"

#include <string>

namespace hicar7::common {

int Ea::encoded_size(std::int32_t value) {
  if (value < 0 || value > MAX_VALUE) {
    throw RangeError("EA 取值越界: " + std::to_string(value));
  }
  int size = 1;
  std::uint32_t rest = static_cast<std::uint32_t>(value) >> 7;
  while (rest != 0) {
    ++size;
    rest >>= 7;
  }
  return size;
}

Bytes Ea::encode(std::int32_t value) {
  const int size = encoded_size(value);
  Bytes out(static_cast<std::size_t>(size));
  std::uint32_t rest = static_cast<std::uint32_t>(value);
  for (int i = 0; i < size; ++i) {
    const std::uint32_t group = rest & 0x7Fu;
    rest >>= 7;
    out[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(
        (i == size - 1) ? (group | 0x80u) : group);
  }
  return out;
}

std::int64_t Ea::decode(const std::uint8_t* data, std::size_t size, std::size_t offset,
                        std::size_t limit) {
  if (limit > size) {
    throw RangeError("范围非法: offset=" + std::to_string(offset) +
                     " limit=" + std::to_string(limit) + " size=" + std::to_string(size));
  }
  std::uint32_t value = 0;
  for (int i = 0; i < MAX_BYTES; ++i) {
    const std::size_t pos = offset + static_cast<std::size_t>(i);
    if (pos >= limit) return NEED_MORE;
    const std::uint32_t b = data[pos];
    value |= (b & 0x7Fu) << (7 * i);
    if ((b & 0x80u) != 0) {
      return (static_cast<std::int64_t>(value) << 8) | static_cast<std::int64_t>(i + 1);
    }
  }
  return UNTERMINATED;
}

} // namespace hicar7::common
