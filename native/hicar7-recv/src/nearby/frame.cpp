// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/NearbyFrame.kt。
#include "nearby/frame.h"

#include "common/byte_writer.h"
#include "common/crc16_arc.h"
#include "common/ea.h"
#include "common/error.h"
#include "nearby/tlv.h"

#include <string>

namespace hicar7::nearby {

using hicar7::common::ByteWriter;
using hicar7::common::Bytes;
using hicar7::common::Crc16Arc;
using hicar7::common::Ea;
using hicar7::common::MalformedMessage;
using hicar7::common::RangeError;

NearbyFrame::NearbyFrame(int outer_type, int flag, Bytes flag_value, Bytes payload)
    : outer_type_(outer_type),
      flag_(flag),
      flag_bytes_(std::move(flag_value)),
      payload_(std::move(payload)) {
  if (outer_type_ < 0 || outer_type_ > Ea::MAX_VALUE) {
    throw RangeError("外层类型越界: " + std::to_string(outer_type_));
  }
  if (flag_ < 0 || flag_ > Ea::MAX_VALUE) {
    throw RangeError("标志越界: " + std::to_string(flag_));
  }
  if (payload_.size() > static_cast<std::size_t>(Ea::MAX_VALUE)) {
    throw RangeError("载荷过长: " + std::to_string(payload_.size()));
  }
}

Bytes NearbyFrame::seed() const {
  if (!is_encrypted()) return Bytes();
  for (const Tlv& item : Tlv::parse_all(flag_bytes_)) {
    if (item.tag() == SEED_TAG) {
      if (item.length() != SEED_LENGTH) {
        throw MalformedMessage("种子应为 " + std::to_string(SEED_LENGTH) + " 字节，实际 " +
                               std::to_string(item.length()) + " 字节");
      }
      return item.value();
    }
  }
  throw MalformedMessage("加密帧的标志段里没有种子");
}

Bytes NearbyFrame::encode() const {
  ByteWriter w(payload_.size() + flag_bytes_.size() + 16);
  w.u8(HEAD);
  w.ea(outer_type_);
  write_tlv(w, flag_, flag_bytes_);
  w.ea(static_cast<std::int32_t>(payload_.size()));
  w.bytes(payload_);
  const Bytes body = w.to_bytes();
  const std::uint16_t crc = Crc16Arc::compute(body.data(), body.size());
  w.u16_le(crc);
  return w.to_bytes();
}

NearbyFrame NearbyFrame::plain(int outer_type, Bytes payload) {
  return NearbyFrame(outer_type, 0, Bytes{}, std::move(payload));
}

NearbyFrame NearbyFrame::encrypted(int outer_type, Bytes ciphertext, const Bytes& seed) {
  if (seed.size() != SEED_LENGTH) {
    throw RangeError("种子应为 " + std::to_string(SEED_LENGTH) + " 字节");
  }
  return NearbyFrame(outer_type, FLAG_ENCRYPTED, encode_tlv(SEED_TAG, seed), std::move(ciphertext));
}

} // namespace hicar7::nearby
