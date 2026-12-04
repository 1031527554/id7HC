// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/Hex.kt、Base64.kt。
#include "common/bytes.h"

#include "common/error.h"

#include <array>

namespace hicar7::common {
namespace {

constexpr char kLower[] = "0123456789abcdef";
constexpr char kUpper[] = "0123456789ABCDEF";
constexpr char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int hex_digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool is_ascii_space(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r';
}

} // namespace

std::string to_hex(const std::uint8_t* data, std::size_t size, bool upper_case) {
  const char* digits = upper_case ? kUpper : kLower;
  std::string out(size * 2, '\0');
  for (std::size_t i = 0; i < size; ++i) {
    const unsigned v = data[i];
    out[i * 2] = digits[v >> 4];
    out[i * 2 + 1] = digits[v & 0x0F];
  }
  return out;
}

Bytes from_hex(const std::string& text) {
  if (text.size() % 2 != 0) {
    throw RangeError("十六进制长度必须是偶数: " + std::to_string(text.size()));
  }
  Bytes out(text.size() / 2);
  for (std::size_t i = 0; i < out.size(); ++i) {
    const int hi = hex_digit(text[i * 2]);
    const int lo = hex_digit(text[i * 2 + 1]);
    if (hi < 0 || lo < 0) {
      throw RangeError("不是十六进制字符: 位置 " + std::to_string(i * 2));
    }
    out[i] = static_cast<std::uint8_t>((hi << 4) | lo);
  }
  return out;
}

std::string base64_encode(const std::uint8_t* data, std::size_t size) {
  std::string out;
  out.reserve(((size + 2) / 3) * 4);
  std::size_t i = 0;
  while (i + 3 <= size) {
    const unsigned n = (static_cast<unsigned>(data[i]) << 16) |
                       (static_cast<unsigned>(data[i + 1]) << 8) |
                       static_cast<unsigned>(data[i + 2]);
    out.push_back(kB64[n >> 18]);
    out.push_back(kB64[(n >> 12) & 63]);
    out.push_back(kB64[(n >> 6) & 63]);
    out.push_back(kB64[n & 63]);
    i += 3;
  }
  switch (size - i) {
  case 1: {
    const unsigned n = static_cast<unsigned>(data[i]) << 16;
    out.push_back(kB64[n >> 18]);
    out.push_back(kB64[(n >> 12) & 63]);
    out.append("==");
    break;
  }
  case 2: {
    const unsigned n = (static_cast<unsigned>(data[i]) << 16) |
                       (static_cast<unsigned>(data[i + 1]) << 8);
    out.push_back(kB64[n >> 18]);
    out.push_back(kB64[(n >> 12) & 63]);
    out.push_back(kB64[(n >> 6) & 63]);
    out.push_back('=');
    break;
  }
  default:
    break;
  }
  return out;
}

Bytes base64_decode(const std::string& text) {
  std::string s;
  s.reserve(text.size());
  for (char c : text) {
    if (!is_ascii_space(c)) s.push_back(c);
  }
  if (s.size() % 4 != 0) {
    throw RangeError("Base64 长度必须是 4 的倍数: " + std::to_string(s.size()));
  }
  if (s.empty()) return Bytes();

  std::array<int, 128> decode{};
  decode.fill(-1);
  for (int i = 0; i < 64; ++i) decode[static_cast<unsigned char>(kB64[i])] = i;

  int pad = 0;
  if (s.size() >= 2 && s.compare(s.size() - 2, 2, "==") == 0) {
    pad = 2;
  } else if (!s.empty() && s.back() == '=') {
    pad = 1;
  }

  const std::size_t quanta = s.size() / 4;
  Bytes out(s.size() / 4 * 3 - static_cast<std::size_t>(pad));
  std::size_t o = 0;
  for (std::size_t q = 0; q < quanta; ++q) {
    unsigned n = 0;
    for (std::size_t k = 0; k < 4; ++k) {
      const char c = s[q * 4 + k];
      const bool is_pad = (c == '=') && (q == quanta - 1) &&
                          (k + static_cast<std::size_t>(pad) >= 4);
      int v = 0;
      if (is_pad) {
        v = 0;
      } else {
        const unsigned char uc = static_cast<unsigned char>(c);
        v = (uc < 128) ? decode[uc] : -1;
      }
      if (v < 0) {
        throw RangeError("不是 Base64 字符: 位置 " + std::to_string(q * 4 + k));
      }
      n = (n << 6) | static_cast<unsigned>(v);
    }
    if (o < out.size()) out[o++] = static_cast<std::uint8_t>(n >> 16);
    if (o < out.size()) out[o++] = static_cast<std::uint8_t>(n >> 8);
    if (o < out.size()) out[o++] = static_cast<std::uint8_t>(n);
  }
  return out;
}

} // namespace hicar7::common
