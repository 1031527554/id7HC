// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/ByteWriter.kt。
#pragma once

#include <cstddef>
#include <cstdint>

#include "common/bytes.h"

namespace hicar7::common {

class ByteWriter {
public:
  explicit ByteWriter(std::size_t initial_capacity = 64) { buf_.reserve(initial_capacity > 16 ? initial_capacity : 16); }

  std::size_t size() const { return buf_.size(); }

  ByteWriter& u8(std::uint32_t value);
  ByteWriter& u16_be(std::uint32_t value);
  ByteWriter& u16_le(std::uint32_t value);
  ByteWriter& u32_be(std::uint32_t value);
  ByteWriter& u32_le(std::uint32_t value);

  // 写一个 EA 变长整数（最短形式）。超出 0..Ea::MAX_VALUE 抛 RangeError。
  ByteWriter& ea(std::int32_t value);

  ByteWriter& bytes(const std::uint8_t* data, std::size_t size);
  ByteWriter& bytes(const Bytes& data) { return bytes(data.data(), data.size()); }

  const Bytes& buffer() const { return buf_; }
  Bytes to_bytes() const { return buf_; }

private:
  Bytes buf_;
};

} // namespace hicar7::common
