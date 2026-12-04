// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/codec/Utf8.kt。
#include "common/utf8.h"

#include "common/error.h"

#include <string>

namespace hicar7::common {
namespace {

// 严格 UTF-8：拒绝过长编码、代理项、> U+10FFFF、孤立后续字节与截断序列。
bool decode_one(const std::uint8_t* p, std::size_t avail, std::size_t& used, std::uint32_t& cp) {
  const std::uint8_t b0 = p[0];
  if (b0 < 0x80) {
    used = 1;
    cp = b0;
    return true;
  }
  if (b0 < 0xC2) return false; // 0x80..0xC1：孤立后续字节 / 过长编码的首字节
  if (b0 <= 0xDF) {
    if (avail < 2) return false;
    const std::uint8_t b1 = p[1];
    if ((b1 & 0xC0) != 0x80) return false;
    used = 2;
    cp = (static_cast<std::uint32_t>(b0 & 0x1F) << 6) | (b1 & 0x3F);
    return true;
  }
  if (b0 <= 0xEF) {
    if (avail < 3) return false;
    const std::uint8_t b1 = p[1];
    const std::uint8_t b2 = p[2];
    if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80) return false;
    if (b0 == 0xE0 && b1 < 0xA0) return false;            // 过长编码
    if (b0 == 0xED && b1 >= 0xA0) return false;           // 代理项 U+D800..U+DFFF
    used = 3;
    cp = (static_cast<std::uint32_t>(b0 & 0x0F) << 12) |
         (static_cast<std::uint32_t>(b1 & 0x3F) << 6) | (b2 & 0x3F);
    return true;
  }
  if (b0 <= 0xF4) {
    if (avail < 4) return false;
    const std::uint8_t b1 = p[1];
    const std::uint8_t b2 = p[2];
    const std::uint8_t b3 = p[3];
    if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80 || (b3 & 0xC0) != 0x80) return false;
    if (b0 == 0xF0 && b1 < 0x90) return false;            // 过长编码
    if (b0 == 0xF4 && b1 >= 0x90) return false;           // 超过 U+10FFFF
    used = 4;
    cp = (static_cast<std::uint32_t>(b0 & 0x07) << 18) |
         (static_cast<std::uint32_t>(b1 & 0x3F) << 12) |
         (static_cast<std::uint32_t>(b2 & 0x3F) << 6) | (b3 & 0x3F);
    return true;
  }
  return false; // 0xF5..0xFF
}

} // namespace

std::string Utf8::decode_strict(const std::uint8_t* data, std::size_t size, std::size_t offset,
                                std::size_t length) {
  if (offset > size || length > size - offset) {
    throw RangeError("范围非法: offset=" + std::to_string(offset) +
                     " length=" + std::to_string(length) + " size=" + std::to_string(size));
  }
  const std::uint8_t* p = data + offset;
  std::size_t remaining = length;
  std::size_t at = 0;
  while (remaining > 0) {
    std::size_t used = 0;
    std::uint32_t cp = 0;
    if (!decode_one(p + at, remaining, used, cp)) {
      throw Utf8Error("不是合法的 UTF-8（位置 " + std::to_string(at) + "）");
    }
    at += used;
    remaining -= used;
  }
  return std::string(reinterpret_cast<const char*>(p), length);
}

} // namespace hicar7::common
