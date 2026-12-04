// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/codec/Ea.kt。
//
// EA 变长整数：每字节低 7 位承载数值、低位组在前，**最高位为 1 的字节是最后一个字节**。
// 与 protobuf varint 的终止位语义正好相反。最多 4 字节，取值 0..0x0FFFFFFF。
// 编码总是最短形式；解码接受非最短形式（例如 00 80 表示 0）。
#pragma once

#include <cstdint>

#include "common/bytes.h"

namespace hicar7::common {

struct Ea {
  static constexpr int MAX_BYTES = 4;
  static constexpr std::int32_t MAX_VALUE = 0x0FFFFFFF;

  // decode() 的哨兵值：终止字节之前数据就到头（要等更多数据）／连续 4 字节都没有终止位。
  static constexpr std::int64_t NEED_MORE = -1;
  static constexpr std::int64_t UNTERMINATED = -2;

  // 编码后占的字节数（1..4）。超出 0..MAX_VALUE 抛 RangeError。
  static int encoded_size(std::int32_t value);

  // 编码成最短形式。超出 0..MAX_VALUE 抛 RangeError。
  static Bytes encode(std::int32_t value);

  // 从 data[offset, limit) 开头解一个 EA。不因数据格式抛异常，方便流式拆帧的调用方自己决定怎么报错：
  //   成功：返回 (值 << 8) | 占用字节数，用 value_of / size_of 拆开；
  //   数据不够：返回 NEED_MORE；连续 MAX_BYTES 字节没有终止位：返回 UNTERMINATED。
  // offset 为负或 limit 超出 size 抛 RangeError。
  static std::int64_t decode(const std::uint8_t* data, std::size_t size, std::size_t offset,
                            std::size_t limit);

  static std::int32_t value_of(std::int64_t packed) {
    return static_cast<std::int32_t>(static_cast<std::uint64_t>(packed) >> 8);
  }

  static int size_of(std::int64_t packed) {
    return static_cast<int>(static_cast<std::uint64_t>(packed) & 0xFFu);
  }
};

} // namespace hicar7::common
