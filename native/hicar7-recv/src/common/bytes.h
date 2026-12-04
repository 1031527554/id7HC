// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common：Hex.kt、Base64.kt。
// 语义与上游一致：hex 不接受分隔符与奇数长度；Base64 为标准 RFC 4648（带 '=' 补齐），
// 解码忽略空白、长度非 4 的倍数或字符非法即报错。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace hicar7::common {

using Bytes = std::vector<std::uint8_t>;

// 非拥有视图（回调期有效的缓冲区用这个，避免拷贝）
struct ByteView {
  const std::uint8_t* data = nullptr;
  std::size_t size = 0;
  const std::uint8_t* begin() const { return data; }
  const std::uint8_t* end() const { return data + size; }
};

// ByteArray.toHex(upperCase = false)
std::string to_hex(const std::uint8_t* data, std::size_t size, bool upper_case = false);
inline std::string to_hex(const Bytes& data, bool upper_case = false) {
  return to_hex(data.data(), data.size(), upper_case);
}
inline std::string to_hex(ByteView v, bool upper_case = false) {
  return to_hex(v.data, v.size, upper_case);
}

// String.hexToBytes()：大小写均可，不允许分隔符和奇数长度。
// 与上游的差异：上游用 Character.digit(c,16)，会接受非 ASCII 的数字字符；这里只接受 0-9a-fA-F。
Bytes from_hex(const std::string& text);

// Base64.encode / Base64.decode
std::string base64_encode(const std::uint8_t* data, std::size_t size);
inline std::string base64_encode(const Bytes& data) { return base64_encode(data.data(), data.size()); }

// 解码；忽略空白，长度或字符非法时抛 RangeError。
Bytes base64_decode(const std::string& text);

} // namespace hicar7::common
