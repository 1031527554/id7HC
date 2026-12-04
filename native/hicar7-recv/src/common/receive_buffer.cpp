// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/codec/ReceiveBuffer.kt。
#include "common/receive_buffer.h"

#include "common/error.h"

#include <cstring>
#include <string>

namespace hicar7::common {

ReceiveBuffer::ReceiveBuffer(std::size_t initial_capacity) : buf_(initial_capacity) {
  if (initial_capacity == 0) {
    throw RangeError("初始容量必须为正: 0");
  }
}

void ReceiveBuffer::append(const std::uint8_t* data, std::size_t data_size, std::size_t offset,
                           std::size_t length) {
  if (length == REST) {
    if (offset > data_size) {
      throw RangeError("范围非法: offset=" + std::to_string(offset) +
                       " length=rest size=" + std::to_string(data_size));
    }
    length = data_size - offset;
  } else if (offset > data_size || length > data_size - offset) {
    throw RangeError("范围非法: offset=" + std::to_string(offset) +
                     " length=" + std::to_string(length) + " size=" + std::to_string(data_size));
  }
  if (length == 0) return;

  if (length > buf_.size() - end_) make_room(length);
  std::memcpy(buf_.data() + end_, data + offset, length);
  end_ += length;
}

std::uint8_t ReceiveBuffer::byte_at(std::size_t index) const {
  check_index(index, 1);
  return buf_[start_ + index];
}

std::uint32_t ReceiveBuffer::u32_le(std::size_t index) const {
  check_index(index, 4);
  std::uint32_t v = 0;
  for (int i = 3; i >= 0; --i) {
    v = (v << 8) | static_cast<std::uint32_t>(buf_[start_ + index + static_cast<std::size_t>(i)]);
  }
  return v;
}

std::uint32_t ReceiveBuffer::u32_be(std::size_t index) const {
  check_index(index, 4);
  std::uint32_t v = 0;
  for (int i = 0; i < 4; ++i) {
    v = (v << 8) | static_cast<std::uint32_t>(buf_[start_ + index + static_cast<std::size_t>(i)]);
  }
  return v;
}

Bytes ReceiveBuffer::copy(std::size_t index, std::size_t length) const {
  check_index(index, length);
  return Bytes(buf_.begin() + static_cast<std::ptrdiff_t>(start_ + index),
               buf_.begin() + static_cast<std::ptrdiff_t>(start_ + index + length));
}

void ReceiveBuffer::consume(std::size_t count) {
  if (count > size()) {
    throw RangeError("取走的字节数非法: " + std::to_string(count) +
                     "（缓冲里有 " + std::to_string(size()) + " 字节）");
  }
  start_ += count;
  if (start_ == end_) clear();
}

void ReceiveBuffer::clear() {
  start_ = 0;
  end_ = 0;
}

void ReceiveBuffer::make_room(std::size_t length) {
  const std::size_t live = size();
  if (live > static_cast<std::size_t>(-1) - length) {
    throw RangeError("接收缓冲超过上限");
  }
  const std::size_t needed = live + length;
  if (needed <= buf_.size()) {
    if (live > 0 && start_ != 0) {
      std::memmove(buf_.data(), buf_.data() + start_, live);
    }
  } else {
    std::size_t cap = buf_.size();
    while (cap < needed) {
      if (cap > static_cast<std::size_t>(-1) / 2) {
        cap = needed;
        break;
      }
      cap *= 2;
    }
    Bytes grown(cap);
    if (live > 0) std::memcpy(grown.data(), buf_.data() + start_, live);
    buf_.swap(grown);
  }
  start_ = 0;
  end_ = live;
}

void ReceiveBuffer::check_index(std::size_t index, std::size_t length) const {
  if (length > size() || index > size() - length) {
    throw IndexError("下标越界: index=" + std::to_string(index) +
                     " length=" + std::to_string(length) +
                     "（缓冲里有 " + std::to_string(size()) + " 字节）");
  }
}

} // namespace hicar7::common
