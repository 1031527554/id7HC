// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/dmsdp/KeepAlive.kt。
#include "dmsdp/keep_alive.h"

#include "common/error.h"
#include "dmsdp/framing.h"

#include <string>

namespace hicar7::dmsdp {

using common::MalformedMessage;

KeepAliveTick TcpKeepAlive::tick(std::int64_t now_millis) {
  if (!next_at_) return KeepAliveTick::NONE;
  if (now_millis < *next_at_) return KeepAliveTick::NONE;
  if (alive_) {
    misses_ = 0;
    alive_ = false;
  } else {
    ++misses_;
    if (misses_ >= MAX_MISSES) {
      next_at_.reset();
      return KeepAliveTick::TIMEOUT;
    }
  }
  next_at_ = now_millis + INTERVAL_MILLIS;
  return started_ ? KeepAliveTick::SEND : KeepAliveTick::NONE;
}

KeepAliveTick UdpKeepAlive::tick(std::int64_t now_millis) {
  if (!next_at_) return KeepAliveTick::NONE;
  if (now_millis < *next_at_) return KeepAliveTick::NONE;
  if (round_ > period_ * retry_ / 2) {
    if (received_in_window_ == 0) {
      next_at_.reset();
      return KeepAliveTick::TIMEOUT;
    }
    round_ = 0;
    received_in_window_ = 0;
  }
  ++round_;
  next_at_ = now_millis + period_ * HALF_SECOND_MILLIS;
  return (round_ % 2 == 0) ? KeepAliveTick::SEND : KeepAliveTick::NONE;
}

bool UdpKeepAlive::on_peer_keep_alive(const common::Bytes& plain) {
  const bool is_extended = plain.size() >= 16 && plain[6] == 0x0A && plain[7] == 0xDE &&
                           read_s32_be(plain.data(), 8) == EXTENDED_PERIOD;
  const bool changed = is_extended != extended_;
  extended_ = is_extended;
  period_ = is_extended ? EXTENDED_PERIOD : LEGACY_PERIOD;
  ++received_in_window_;
  return changed;
}

common::Bytes UdpKeepAlive::payload() const {
  common::Bytes plain(PLAIN_BYTES, 0);
  plain[5] = 0x0A;
  if (extended_) {
    plain[6] = 0x0A;
    plain[7] = 0xDE;
    put_s32_be(plain.data(), 8, EXTENDED_PERIOD);
  }
  return plain;
}

common::Bytes UdpKeepAlive::seal(const common::AesCtr& cipher, common::RandomSource& random,
                                 const common::Bytes& plain) {
  return ControlFrames::encode(ControlFrames::FLAG_ENCRYPTED, cipher.seal(random, plain));
}

common::Bytes UdpKeepAlive::open(const common::AesCtr& cipher, const std::uint8_t* datagram,
                                 std::size_t size, std::size_t offset, std::size_t length) {
  if (length < 3 || offset + length > size) {
    throw MalformedMessage("UDP 保活不是加密帧");
  }
  if (datagram[offset] != ControlFrames::FLAG_ENCRYPTED) {
    throw MalformedMessage("UDP 保活不是加密帧");
  }
  const int declared = (static_cast<int>(datagram[offset + 1]) << 8) |
                       static_cast<int>(datagram[offset + 2]);
  if (static_cast<std::size_t>(declared) != length - 3) {
    throw MalformedMessage("UDP 保活长度字段与数据报不符");
  }
  const common::Bytes plain = cipher.open(datagram, size, offset + 3, length - 3);
  if (plain.size() != static_cast<std::size_t>(PLAIN_BYTES)) {
    throw MalformedMessage("UDP 保活明文不是 16 字节");
  }
  static const std::uint8_t kPrefix[6] = {0, 0, 0, 0, 0, 0x0A};
  for (std::size_t i = 0; i < sizeof(kPrefix); ++i) {
    if (plain[i] != kPrefix[i]) throw MalformedMessage("UDP 保活明文前缀不对");
  }
  return plain;
}

} // namespace hicar7::dmsdp
