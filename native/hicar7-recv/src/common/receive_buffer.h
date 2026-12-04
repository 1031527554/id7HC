// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/codec/ReceiveBuffer.kt。
//
// TCP 收包缓冲：一次读到的字节可能是半帧，也可能粘着好几帧。先 append 攒起来，
// 拆帧器按自己的格式判断够不够一帧，够了就 copy 出来再 consume 掉，不够就等下一次 append。
//
// · 有效数据在 array() 的 [start(), end())。
// · 下标参数（byte_at、copy 等）都相对 start()，即第 0 个是最早收到、还没取走的字节。
// · 空间不够时先把剩余数据搬到开头，还不够就按两倍扩容；不会自动缩小。取空时读写位置回到开头。
// · 不是线程安全的：同一实例只能在一个线程里用。
#pragma once

#include <cstddef>
#include <cstdint>

#include "common/bytes.h"

namespace hicar7::common {

class ReceiveBuffer {
public:
  // 默认初始容量（字节）。
  static constexpr std::size_t DEFAULT_CAPACITY = 256;
  static constexpr std::size_t REST = static_cast<std::size_t>(-1);

  explicit ReceiveBuffer(std::size_t initial_capacity = DEFAULT_CAPACITY);

  // 底层数组，有效数据在 [start(), end())。只读；下一次 append 之后可能换成别的数组。
  const Bytes& array() const { return buf_; }

  std::size_t start() const { return start_; }
  std::size_t end() const { return end_; }
  std::size_t size() const { return end_ - start_; }

  // 追加 data[offset, offset+length)。length 为 REST 时追加到末尾。范围越界抛 RangeError。
  void append(const std::uint8_t* data, std::size_t data_size, std::size_t offset = 0,
              std::size_t length = REST);
  void append(const Bytes& data) { append(data.data(), data.size()); }

  // 第 index 个未取走的字节（0..255）。下标越界抛 IndexError。
  std::uint8_t byte_at(std::size_t index) const;

  // 从第 index 个字节起的小端 / 大端 32 位无符号整数。不足 4 字节抛 IndexError。
  std::uint32_t u32_le(std::size_t index) const;
  std::uint32_t u32_be(std::size_t index) const;

  // 复制出从第 index 个字节起的 length 个字节，不取走。超出已有数据抛 IndexError。
  Bytes copy(std::size_t index, std::size_t length) const;

  // 取走最前面的 count 个字节。超过 size() 抛 RangeError。
  void consume(std::size_t count);

  // 丢掉全部未取走的字节。
  void clear();

private:
  void make_room(std::size_t length);
  void check_index(std::size_t index, std::size_t length) const;

  Bytes buf_;
  std::size_t start_ = 0;
  std::size_t end_ = 0;
};

} // namespace hicar7::common
