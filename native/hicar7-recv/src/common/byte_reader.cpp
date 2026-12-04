// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/ByteReader.kt。
#include "common/byte_reader.h"

#include "common/ea.h"
#include "common/error.h"

#include <string>

namespace hicar7::common {

void ByteReader::need(std::size_t count) const {
  if (count > remaining()) {
    throw MalformedMessage("数据不够: 需要 " + std::to_string(count) + " 字节，只剩 " +
                           std::to_string(remaining()) + " 字节（位置 " +
                           std::to_string(position_) + "）");
  }
}

std::uint8_t ByteReader::u8() {
  need(1);
  return data_[position_++];
}

std::uint16_t ByteReader::u16_be() {
  need(2);
  const std::uint16_t v = static_cast<std::uint16_t>(
      (static_cast<std::uint16_t>(data_[position_]) << 8) |
      static_cast<std::uint16_t>(data_[position_ + 1]));
  position_ += 2;
  return v;
}

std::uint16_t ByteReader::u16_le() {
  need(2);
  const std::uint16_t v = static_cast<std::uint16_t>(
      static_cast<std::uint16_t>(data_[position_]) |
      (static_cast<std::uint16_t>(data_[position_ + 1]) << 8));
  position_ += 2;
  return v;
}

std::uint32_t ByteReader::u32_be() {
  need(4);
  std::uint32_t v = 0;
  for (int i = 0; i < 4; ++i) {
    v = (v << 8) | static_cast<std::uint32_t>(data_[position_ + static_cast<std::size_t>(i)]);
  }
  position_ += 4;
  return v;
}

std::uint32_t ByteReader::u32_le() {
  need(4);
  std::uint32_t v = 0;
  for (int i = 3; i >= 0; --i) {
    v = (v << 8) | static_cast<std::uint32_t>(data_[position_ + static_cast<std::size_t>(i)]);
  }
  position_ += 4;
  return v;
}

std::int32_t ByteReader::ea() {
  const std::int64_t packed = Ea::decode(data_, size_, position_, limit_);
  if (packed == Ea::NEED_MORE) {
    throw MalformedMessage("EA 变长整数被截断（位置 " + std::to_string(limit_) + "）");
  }
  if (packed == Ea::UNTERMINATED) {
    throw MalformedMessage("EA 变长整数连续 " + std::to_string(Ea::MAX_BYTES) +
                           " 字节都没有终止位（位置 " +
                           std::to_string(position_ + static_cast<std::size_t>(Ea::MAX_BYTES)) + "）");
  }
  position_ += static_cast<std::size_t>(Ea::size_of(packed));
  return Ea::value_of(packed);
}

Bytes ByteReader::bytes(std::size_t count) {
  need(count);
  Bytes out(data_ + position_, data_ + position_ + count);
  position_ += count;
  return out;
}

void ByteReader::skip(std::size_t count) {
  need(count);
  position_ += count;
}

} // namespace hicar7::common
