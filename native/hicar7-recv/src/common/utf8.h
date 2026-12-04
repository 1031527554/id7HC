// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/codec/Utf8.kt。
//
// 严格 UTF-8 解码：遇到非法字节序列（非最短编码、代理项码位、截断的多字节字符、
// 0xC0、0xC1、0xF5..0xFF 等）直接报错，不替换成 U+FFFD。
// 解析对端发来的文本时用它，免得把坏数据悄悄变成另一段文字。
#pragma once

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>

#include "common/bytes.h"

namespace hicar7::common {

// 对应 Kotlin 的 CharacterCodingException：不是合法 UTF-8。
// 调用方按自己的语境转成 MalformedMessage（要不要挂原异常由调用方决定）。
class Utf8Error : public std::runtime_error {
public:
  explicit Utf8Error(const std::string& what) : std::runtime_error(what) {}
};

struct Utf8 {
  // 解码 data[offset, offset+length)。范围越界抛 RangeError，非法 UTF-8 抛 Utf8Error。
  // 与 Java 的差异：Java 把四字节字符解成一对 UTF-16 代理项；C++ 的 std::string 就是 UTF-8 字节，
  // 因此这里的返回值与输入的前 4 字节完全相同。
  static std::string decode_strict(const std::uint8_t* data, std::size_t size, std::size_t offset,
                                   std::size_t length);
  static std::string decode_strict(const Bytes& data) {
    return decode_strict(data.data(), data.size(), 0, data.size());
  }

  // 编码为 UTF-8 字节（输入假定已是合法 UTF-8 文本）。
  static Bytes encode(const std::string& text) {
    return Bytes(text.begin(), text.end());
  }
};

} // namespace hicar7::common
