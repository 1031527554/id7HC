// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/Tlv.kt。
#include "nearby/tlv.h"

#include "common/byte_reader.h"
#include "common/ea.h"
#include "common/error.h"

#include <string>

namespace hicar7::nearby {

using hicar7::common::ByteReader;
using hicar7::common::ByteWriter;
using hicar7::common::Bytes;
using hicar7::common::MalformedMessage;

std::vector<Tlv> Tlv::parse_all(const std::uint8_t* data, std::size_t size, std::size_t offset,
                                std::size_t length) {
  if (offset > size || length > size - offset) {
    throw MalformedMessage("TLV 范围越界: offset=" + std::to_string(offset) +
                           " length=" + std::to_string(length) + " size=" + std::to_string(size));
  }
  ByteReader reader(data, size, offset, offset + length);
  std::vector<Tlv> out;
  while (reader.remaining() > 0) {
    const int tag = reader.ea();
    const int len = reader.ea();
    if (static_cast<std::size_t>(len) > reader.remaining()) {
      throw MalformedMessage("TLV " + std::to_string(tag) + " 声明长度 " + std::to_string(len) +
                             "，只剩 " + std::to_string(reader.remaining()) + " 字节");
    }
    out.emplace_back(tag, reader.bytes(static_cast<std::size_t>(len)));
  }
  return out;
}

ByteWriter& write_tlv(ByteWriter& w, int tag, const Bytes& value) {
  w.ea(tag);
  w.ea(static_cast<std::int32_t>(value.size()));
  w.bytes(value);
  return w;
}

Bytes encode_tlv(int tag, const Bytes& value) {
  ByteWriter w(value.size() + 2 * static_cast<std::size_t>(hicar7::common::Ea::MAX_BYTES));
  write_tlv(w, tag, value);
  return w.to_bytes();
}

} // namespace hicar7::nearby
