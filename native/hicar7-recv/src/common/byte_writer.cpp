// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/ByteWriter.kt。
#include "common/byte_writer.h"

#include "common/ea.h"
#include "common/error.h"

#include <string>

namespace hicar7::common {
namespace {
void check_range(std::uint32_t value, std::uint32_t max, const char* what) {
  if (value > max) {
    throw RangeError(std::string(what) + " 越界: " + std::to_string(value));
  }
}
} // namespace

ByteWriter& ByteWriter::u8(std::uint32_t value) {
  check_range(value, 0xFFu, "u8");
  buf_.push_back(static_cast<std::uint8_t>(value));
  return *this;
}

ByteWriter& ByteWriter::u16_be(std::uint32_t value) {
  check_range(value, 0xFFFFu, "u16");
  buf_.push_back(static_cast<std::uint8_t>(value >> 8));
  buf_.push_back(static_cast<std::uint8_t>(value));
  return *this;
}

ByteWriter& ByteWriter::u16_le(std::uint32_t value) {
  check_range(value, 0xFFFFu, "u16");
  buf_.push_back(static_cast<std::uint8_t>(value));
  buf_.push_back(static_cast<std::uint8_t>(value >> 8));
  return *this;
}

ByteWriter& ByteWriter::u32_be(std::uint32_t value) {
  buf_.push_back(static_cast<std::uint8_t>(value >> 24));
  buf_.push_back(static_cast<std::uint8_t>(value >> 16));
  buf_.push_back(static_cast<std::uint8_t>(value >> 8));
  buf_.push_back(static_cast<std::uint8_t>(value));
  return *this;
}

ByteWriter& ByteWriter::u32_le(std::uint32_t value) {
  buf_.push_back(static_cast<std::uint8_t>(value));
  buf_.push_back(static_cast<std::uint8_t>(value >> 8));
  buf_.push_back(static_cast<std::uint8_t>(value >> 16));
  buf_.push_back(static_cast<std::uint8_t>(value >> 24));
  return *this;
}

ByteWriter& ByteWriter::ea(std::int32_t value) {
  const Bytes encoded = Ea::encode(value);
  buf_.insert(buf_.end(), encoded.begin(), encoded.end());
  return *this;
}

ByteWriter& ByteWriter::bytes(const std::uint8_t* data, std::size_t size) {
  buf_.insert(buf_.end(), data, data + size);
  return *this;
}

} // namespace hicar7::common
