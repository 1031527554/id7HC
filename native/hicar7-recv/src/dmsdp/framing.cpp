// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/dmsdp/Framing.kt、Codecs.kt。
#include "dmsdp/framing.h"

#include "common/crc16_arc.h"
#include "common/ea.h"
#include "common/error.h"
#include "common/utf8.h"

#include <algorithm>
#include <cstdio>
#include <string>

namespace hicar7::dmsdp {
namespace {

using common::Crc16Arc;
using common::Ea;
using common::MalformedMessage;
using common::RangeError;

// 需要更多字节（流式）：返回 nullopt 由调用方决定。
constexpr std::int64_t kNeedMore = Ea::NEED_MORE;

void check_range(std::size_t offset, std::size_t length, std::size_t size) {
  if (offset > size || length > size - offset) {
    throw RangeError("范围非法: offset=" + std::to_string(offset) +
                     " length=" + std::to_string(length) + " size=" + std::to_string(size));
  }
}

} // namespace

// ── 会话帧

Bytes SessionFrames::encode(int module, const Bytes& payload) {
  const Bytes module_ea = Ea::encode(module);
  const Bytes length_ea = Ea::encode(static_cast<std::int32_t>(payload.size()));
  Bytes body(1 + module_ea.size() + length_ea.size() + payload.size() + 2, 0);
  body[0] = HEAD;
  std::size_t pos = 1;
  std::copy(module_ea.begin(), module_ea.end(), body.begin() + static_cast<std::ptrdiff_t>(pos));
  pos += module_ea.size();
  std::copy(length_ea.begin(), length_ea.end(), body.begin() + static_cast<std::ptrdiff_t>(pos));
  pos += length_ea.size();
  std::copy(payload.begin(), payload.end(), body.begin() + static_cast<std::ptrdiff_t>(pos));
  pos += payload.size();
  const std::uint16_t crc = Crc16Arc::compute(body.data(), body.size(), 0, pos);
  body[pos] = static_cast<std::uint8_t>(crc & 0xFF);
  body[pos + 1] = static_cast<std::uint8_t>((crc >> 8) & 0xFF);
  return body;
}

Bytes SessionFrames::negotiation_reply(int control_port) {
  if (control_port < 1 || control_port > 0xFFFF) {
    throw RangeError("端口超出范围: " + std::to_string(control_port));
  }
  Bytes payload(NEGOTIATION_BYTES, 0);
  payload[1] = static_cast<std::uint8_t>((control_port >> 8) & 0xFF);
  payload[2] = static_cast<std::uint8_t>(control_port & 0xFF);
  return encode(MODULE_SESSION, payload);
}

void SessionFrameDecoder::append(const std::uint8_t* data, std::size_t size, std::size_t offset,
                                 std::size_t length) {
  buffer_.append(data, size, offset, length);
}

std::optional<SessionFrame> SessionFrameDecoder::next() {
  if (buffer_.size() == 0) return std::nullopt;
  if (buffer_.byte_at(0) != SessionFrames::HEAD) {
    throw MalformedMessage("会话帧首字节不是 0x7F");
  }
  const Bytes& arr = buffer_.array();
  const std::size_t start = buffer_.start();
  const std::size_t end = buffer_.end();

  const std::int64_t packed_module = Ea::decode(arr.data(), arr.size(), start + 1, end);
  if (packed_module == kNeedMore) return std::nullopt;
  if (packed_module == Ea::UNTERMINATED) throw MalformedMessage("EA 连续 4 字节都没有结束位");
  const int module = Ea::value_of(packed_module);
  const std::size_t after_module = start + 1 + static_cast<std::size_t>(Ea::size_of(packed_module));

  const std::int64_t packed_length = Ea::decode(arr.data(), arr.size(), after_module, end);
  if (packed_length == kNeedMore) return std::nullopt;
  if (packed_length == Ea::UNTERMINATED) throw MalformedMessage("EA 连续 4 字节都没有结束位");
  const std::int32_t length = Ea::value_of(packed_length);
  if (length > SessionFrames::MAX_PAYLOAD) {
    throw MalformedMessage("会话帧载荷 " + std::to_string(length) + " 字节，超过上限 " +
                           std::to_string(SessionFrames::MAX_PAYLOAD));
  }
  const std::size_t payload_start = after_module + static_cast<std::size_t>(Ea::size_of(packed_length));
  const std::size_t payload_end = payload_start + static_cast<std::size_t>(length);
  if (end < payload_end + 2) return std::nullopt;

  const std::uint16_t expected = static_cast<std::uint16_t>(
      static_cast<std::uint16_t>(arr[payload_end]) |
      (static_cast<std::uint16_t>(arr[payload_end + 1]) << 8));
  if (Crc16Arc::compute(arr.data(), arr.size(), start, payload_end - start) != expected) {
    throw MalformedMessage("会话帧 CRC16 校验失败");
  }
  SessionFrame frame;
  frame.module = module;
  frame.payload.assign(arr.begin() + static_cast<std::ptrdiff_t>(payload_start),
                       arr.begin() + static_cast<std::ptrdiff_t>(payload_end));
  buffer_.consume(payload_end + 2 - start);
  return frame;
}

// ── 控制帧

Bytes ControlFrames::encode(std::uint8_t flag, const Bytes& payload) {
  if (payload.empty() || payload.size() > static_cast<std::size_t>(MAX_PAYLOAD)) {
    throw RangeError("控制帧载荷长度非法: " + std::to_string(payload.size()));
  }
  Bytes out(3 + payload.size());
  out[0] = flag;
  out[1] = static_cast<std::uint8_t>((payload.size() >> 8) & 0xFF);
  out[2] = static_cast<std::uint8_t>(payload.size() & 0xFF);
  std::copy(payload.begin(), payload.end(), out.begin() + 3);
  return out;
}

void ControlFrameDecoder::append(const std::uint8_t* data, std::size_t size, std::size_t offset,
                                 std::size_t length) {
  buffer_.append(data, size, offset, length);
}

std::optional<ControlFrame> ControlFrameDecoder::next() {
  if (buffer_.size() < 3) return std::nullopt;
  const std::uint8_t flag = buffer_.byte_at(0);
  const int length = (buffer_.byte_at(1) << 8) | buffer_.byte_at(2);
  if (flag != ControlFrames::FLAG_PLAIN && flag != ControlFrames::FLAG_ENCRYPTED) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "控制帧标志 0x%x 不认识", flag);
    throw MalformedMessage(buf);
  }
  if (length == 0) throw MalformedMessage("控制帧长度为 0");
  if (buffer_.size() < 3 + static_cast<std::size_t>(length)) return std::nullopt;
  ControlFrame frame;
  frame.encrypted = (flag == ControlFrames::FLAG_ENCRYPTED);
  frame.payload = buffer_.copy(3, static_cast<std::size_t>(length));
  buffer_.consume(3 + static_cast<std::size_t>(length));
  return frame;
}

// ── 设备记录

std::vector<DeviceRecord> DeviceRecords::parse_all(const Bytes& payload) {
  std::vector<DeviceRecord> records;
  std::size_t pos = 0;
  while (pos < payload.size()) {
    if (payload.size() - pos < static_cast<std::size_t>(HEADER_BYTES) || payload[pos] != MARKER) {
      throw MalformedMessage("设备记录头不完整或标记不是 '$'");
    }
    DeviceRecord record;
    record.module = static_cast<std::uint32_t>(read_s32_be(payload.data(), pos + 1));
    record.type = read_s32_be(payload.data(), pos + 5);
    const int length = (static_cast<int>(payload[pos + 9]) << 8) | static_cast<int>(payload[pos + 10]);
    const std::size_t data_start = pos + HEADER_BYTES;
    if (data_start + static_cast<std::size_t>(length) > payload.size()) {
      throw MalformedMessage("设备记录数据被截断");
    }
    record.data.assign(payload.begin() + static_cast<std::ptrdiff_t>(data_start),
                       payload.begin() + static_cast<std::ptrdiff_t>(data_start) +
                           static_cast<std::ptrdiff_t>(length));
    records.push_back(std::move(record));
    pos = data_start + static_cast<std::size_t>(length);
  }
  return records;
}

Bytes DeviceRecords::encode(std::uint32_t module, std::int32_t type, const Bytes& data) {
  if (data.empty() || data.size() > static_cast<std::size_t>(MAX_SEND_DATA)) {
    throw RangeError("设备记录数据长度非法: " + std::to_string(data.size()));
  }
  Bytes out(static_cast<std::size_t>(HEADER_BYTES) + data.size(), 0);
  out[0] = MARKER;
  put_s32_be(out.data(), 1, static_cast<std::int32_t>(module));
  put_s32_be(out.data(), 5, type);
  out[9] = static_cast<std::uint8_t>((data.size() >> 8) & 0xFF);
  out[10] = static_cast<std::uint8_t>(data.size() & 0xFF);
  std::copy(data.begin(), data.end(), out.begin() + HEADER_BYTES);
  return out;
}

// ── Codecs.kt 的小工具

void put_s32_be(std::uint8_t* out, std::size_t offset, std::int32_t value) {
  const std::uint32_t v = static_cast<std::uint32_t>(value);
  out[offset] = static_cast<std::uint8_t>((v >> 24) & 0xFF);
  out[offset + 1] = static_cast<std::uint8_t>((v >> 16) & 0xFF);
  out[offset + 2] = static_cast<std::uint8_t>((v >> 8) & 0xFF);
  out[offset + 3] = static_cast<std::uint8_t>(v & 0xFF);
}

std::int32_t read_s32_be(const std::uint8_t* data, std::size_t offset) {
  const std::uint32_t v = (static_cast<std::uint32_t>(data[offset]) << 24) |
                          (static_cast<std::uint32_t>(data[offset + 1]) << 16) |
                          (static_cast<std::uint32_t>(data[offset + 2]) << 8) |
                          static_cast<std::uint32_t>(data[offset + 3]);
  return static_cast<std::int32_t>(v);
}

bool is_ascii_decimal(const std::string& text) {
  if (text.empty()) return false;
  for (char c : text) {
    if (c < '0' || c > '9') return false;
  }
  return true;
}

std::string strict_utf8(const std::uint8_t* data, std::size_t size, std::size_t offset,
                        std::size_t length, const std::string& what) {
  check_range(offset, length, size);
  try {
    return common::Utf8::decode_strict(data, size, offset, length);
  } catch (const common::Utf8Error&) {
    throw MalformedMessage(what + " 不是合法的 UTF-8");
  }
}

} // namespace hicar7::dmsdp
