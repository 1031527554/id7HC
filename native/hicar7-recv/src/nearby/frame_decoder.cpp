// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/NearbyFrameDecoder.kt。
#include "nearby/frame_decoder.h"

#include "common/crc16_arc.h"
#include "common/ea.h"
#include "common/error.h"

#include <cstdio>
#include <string>
#include <utility>

namespace hicar7::nearby {

using hicar7::common::Bytes;
using hicar7::common::Crc16Arc;
using hicar7::common::Ea;
using hicar7::common::MalformedMessage;
using hicar7::common::RangeError;
using hicar7::common::ReceiveBuffer;

namespace {
constexpr std::size_t kCrcSize = 2;
}

NearbyFrameDecoder::NearbyFrameDecoder(int max_payload) : buffer_(1024), max_payload_(max_payload) {
  if (max_payload_ < 0 || max_payload_ > Ea::MAX_VALUE) {
    throw RangeError("maxPayload 越界: " + std::to_string(max_payload_));
  }
}

void NearbyFrameDecoder::feed(const std::uint8_t* data, std::size_t size, std::size_t offset,
                              std::size_t length) {
  if (offset > size || length > size - offset) {
    throw RangeError("范围非法");
  }
  if (length == 0) return;
  buffer_.append(data, size, offset, length);
}

std::optional<NearbyFrame> NearbyFrameDecoder::next() {
  if (buffer_.size() == 0) return std::nullopt;
  try {
    return parse();
  } catch (const MalformedMessage&) {
    clear();
    throw;
  }
}

std::optional<std::pair<int, int>> NearbyFrameDecoder::decode_ea(const Bytes& buf, std::size_t offset,
                                                                std::size_t end, const char* field,
                                                                std::size_t frame_start) {
  const std::int64_t packed = Ea::decode(buf.data(), buf.size(), offset, end);
  if (packed == Ea::UNTERMINATED) {
    throw MalformedMessage("拆帧：" + std::string(field) + " 从帧内第 " +
                           std::to_string(offset - frame_start) + " 字节起连续 " +
                           std::to_string(Ea::MAX_BYTES) + " 字节都没有终止位");
  }
  if (packed < 0) return std::nullopt; // NEED_MORE：还要等数据
  return std::make_pair(Ea::value_of(packed), Ea::size_of(packed));
}

std::optional<NearbyFrame> NearbyFrameDecoder::parse() {
  const Bytes& buf = buffer_.array();
  const std::size_t p = buffer_.start();
  const std::size_t end = buffer_.end();

  if ((buf[p] & 0xFF) != NearbyFrame::HEAD) {
    throw MalformedMessage("首字节不是 0x7F");
  }
  std::size_t off = p + 1;

  const auto outer_type = decode_ea(buf, off, end, "外层类型", p);
  if (!outer_type) return std::nullopt;
  off += static_cast<std::size_t>(outer_type->second);

  const auto flag = decode_ea(buf, off, end, "标志", p);
  if (!flag) return std::nullopt;
  off += static_cast<std::size_t>(flag->second);

  const auto flag_length = decode_ea(buf, off, end, "标志段长度", p);
  if (!flag_length) return std::nullopt;
  off += static_cast<std::size_t>(flag_length->second);

  if (static_cast<std::size_t>(flag_length->first) > MAX_FLAG_VALUE) {
    throw MalformedMessage("标志段的值 " + std::to_string(flag_length->first) + " 字节，超过上限 " +
                           std::to_string(MAX_FLAG_VALUE));
  }
  if (end - off < static_cast<std::size_t>(flag_length->first)) return std::nullopt;
  Bytes flag_value(buf.begin() + static_cast<std::ptrdiff_t>(off),
                   buf.begin() + static_cast<std::ptrdiff_t>(off + static_cast<std::size_t>(flag_length->first)));
  off += static_cast<std::size_t>(flag_length->first);

  const auto payload_length = decode_ea(buf, off, end, "载荷长度", p);
  if (!payload_length) return std::nullopt;
  off += static_cast<std::size_t>(payload_length->second);
  if (payload_length->first > max_payload_) {
    throw MalformedMessage("载荷 " + std::to_string(payload_length->first) + " 字节，超过上限 " +
                           std::to_string(max_payload_));
  }
  if (end - off < static_cast<std::size_t>(payload_length->first) + kCrcSize) return std::nullopt;

  const std::size_t payload_end = off + static_cast<std::size_t>(payload_length->first);
  const std::uint16_t got = static_cast<std::uint16_t>(
      (buf[payload_end] & 0xFF) | ((buf[payload_end + 1] & 0xFF) << 8));
  const std::uint16_t want = Crc16Arc::compute(buf.data(), buf.size(), p, payload_end - p);
  if (got != want) {
    char text[64];
    std::snprintf(text, sizeof(text), "CRC 不符：帧内 %04x，算得 %04x", got, want);
    throw MalformedMessage(text);
  }

  Bytes payload(buf.begin() + static_cast<std::ptrdiff_t>(off),
                buf.begin() + static_cast<std::ptrdiff_t>(payload_end));
  NearbyFrame frame(outer_type->first, flag->first, std::move(flag_value), std::move(payload));
  // 加密帧拿不到合格的种子就没法解密，同样按拆帧失败处理。
  (void)frame.seed();
  buffer_.consume(payload_end + kCrcSize - p);
  return frame;
}

} // namespace hicar7::nearby
