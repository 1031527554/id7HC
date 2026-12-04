// SPDX-License-Identifier: GPL-3.0-only
#include "hisight/control_framing.h"

#include "common/error.h"

namespace hicar7::hisight {

common::Bytes ControlFraming::encode(const common::Bytes& payload) {
  if (payload.empty() || static_cast<int>(payload.size()) > MAX_PAYLOAD) {
    throw common::RangeError("控制帧载荷必须是 1..65000 字节");
  }
  const std::uint32_t n = static_cast<std::uint32_t>(payload.size());
  common::Bytes out;
  out.reserve(4 + payload.size());
  out.push_back(static_cast<std::uint8_t>((n >> 24) & 0xFF));
  out.push_back(static_cast<std::uint8_t>((n >> 16) & 0xFF));
  out.push_back(static_cast<std::uint8_t>((n >> 8) & 0xFF));
  out.push_back(static_cast<std::uint8_t>(n & 0xFF));
  out.insert(out.end(), payload.begin(), payload.end());
  return out;
}

void ControlFrameDecoder::append(const std::uint8_t* data, std::size_t size, std::size_t offset,
                                 std::size_t length) {
  if (offset > size || length > size - offset) throw common::RangeError("范围非法");
  buffer_.append(data, size, offset, length);
}

std::optional<common::Bytes> ControlFrameDecoder::next() {
  if (buffer_.size() < 4) return std::nullopt;
  const std::uint32_t length = buffer_.u32_be(0);
  if (length < 1 || length > static_cast<std::uint32_t>(ControlFraming::MAX_PAYLOAD)) {
    throw common::MalformedMessage("控制帧长度 " + std::to_string(length) + " 不在 1..65000");
  }
  const std::size_t n = length;
  if (buffer_.size() < 4 + n) return std::nullopt;
  common::Bytes payload = buffer_.copy(4, n);
  buffer_.consume(4 + n);
  return payload;
}

} // namespace hicar7::hisight
