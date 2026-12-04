// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/Tlv.kt。
//
// 控制帧里的 TLV：`EA(tag) EA(长度) 值`，长度为 0 时没有值（例如 `80 80`）。
// 通道管理、资源层、消息层的载荷，以及帧的标志段，都用这一种 TLV。
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "common/byte_writer.h"
#include "common/bytes.h"

namespace hicar7::nearby {

using Bytes = hicar7::common::Bytes;

class Tlv {
public:
  Tlv(int tag, Bytes value) : tag_(tag), value_(std::move(value)) {}

  int tag() const { return tag_; }
  std::size_t length() const { return value_.size(); }
  const Bytes& value() const { return value_; }
  Bytes value_copy() const { return value_; }

  // 拆成 TLV 列表，保持原顺序、允许重复 tag。结构不完整抛 MalformedMessage。
  static std::vector<Tlv> parse_all(const std::uint8_t* data, std::size_t size, std::size_t offset,
                                    std::size_t length);
  static std::vector<Tlv> parse_all(const Bytes& data) {
    return parse_all(data.data(), data.size(), 0, data.size());
  }

private:
  int tag_;
  Bytes value_;
};

// 往 writer 里写一个 TLV；返回同一个 writer 便于串联（对应上游 ByteWriter.tlv 扩展）。
hicar7::common::ByteWriter& write_tlv(hicar7::common::ByteWriter& w, int tag,
                                      const Bytes& value = {});

// 独立编码成一个 TLV。
Bytes encode_tlv(int tag, const Bytes& value = {});

} // namespace hicar7::nearby
