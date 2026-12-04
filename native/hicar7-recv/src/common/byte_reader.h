// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/ByteReader.kt。
//
// 按顺序从字节缓冲区读字段，带越界检查。越界抛 MalformedMessage（对端数据不合法），
// 构造参数非法抛 RangeError（调用方用法错误）。多字节整数分大端（_be）和小端（_le）。
//
// 与上游的差异：Kotlin 的 bytes(count)/skip(count) 会先 require(count >= 0)；
// C++ 用无符号长度，负值在编译期就不成立，因此只有越界一种失败。
//
// 生命周期（移植期最容易踩的坑）：ByteReader **不持有**缓冲区。调用方必须保证 data_
// 在 reader 的整个生存期内有效。上游 Kotlin 由 GC 保证这一点，C++ 不会：
// 传 `ByteReader(from_hex("aa"), 1)` 这类临时对象会在语句结束时悬空。需要所有权时，
// 先把字节放进具名 Bytes 变量（或后续提供持有型 reader）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "common/bytes.h"
#include "common/error.h"

namespace hicar7::common {

class ByteReader {
public:
  ByteReader(const std::uint8_t* data, std::size_t size, std::size_t offset = 0)
      : ByteReader(data, size, offset, size) {}

  ByteReader(const std::uint8_t* data, std::size_t size, std::size_t offset, std::size_t limit)
      : data_(data), size_(size), position_(offset), limit_(limit) {
    if (offset > limit || limit > size) {
      throw RangeError("范围非法: offset=" + std::to_string(offset) +
                       " limit=" + std::to_string(limit) + " size=" + std::to_string(size));
    }
  }

  explicit ByteReader(const Bytes& data, std::size_t offset = 0)
      : ByteReader(data.data(), data.size(), offset) {}

  // **禁止绑定临时缓冲**：ByteReader 不持有缓冲区，传 `from_hex(...)`/`to_bytes()` 这类临时对象
  // 会立刻悬垂。这个删除重载把"悬垂临时对象"从运行期偶发怪问题变成编译错误
  // （本项目已经踩过三次：main.cpp 的 EA 往返、nearby 的 `ByteReader r(from_hex("7f83"))`、
  // 以及按值返回的 optional 被解引用）。
  ByteReader(Bytes&& data, std::size_t offset = 0) = delete;

  std::size_t position() const { return position_; }
  std::size_t remaining() const { return limit_ - position_; }

  std::uint8_t u8();
  std::uint16_t u16_be();
  std::uint16_t u16_le();
  std::uint32_t u32_be();
  std::uint32_t u32_le();

  // 读一个 EA 变长整数，接受非最短形式。截断或连续 4 字节没有终止位抛 MalformedMessage，
  // 且读位置不变（与上游一致）。
  std::int32_t ea();

  Bytes bytes(std::size_t count);
  void skip(std::size_t count);

  // 读完剩下的全部字节。
  Bytes rest() { return bytes(remaining()); }

private:
  void need(std::size_t count) const;

  const std::uint8_t* data_;
  std::size_t size_;
  std::size_t position_;
  std::size_t limit_;
};

} // namespace hicar7::common
