// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/hisight/control/ControlFraming.kt。
//
// 控制连接的分帧：`BE32 载荷长度 || 载荷`。长度只算载荷，取值 1..65000；
// 没有明密文标志字节，是否解密由会话按当时的协商状态逐帧决定。
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include "common/bytes.h"
#include "common/receive_buffer.h"

namespace hicar7::hisight {

class ControlFraming {
public:
  static constexpr int MAX_PAYLOAD = 65000;

  // 载荷必须是 1..65000 字节（否则抛 RangeError）。
  static common::Bytes encode(const common::Bytes& payload);
};

// 增量拆控制帧，处理 TCP 的半包和粘包。一次只交出一帧，调用方处理完（可能切换了加解密状态）
// 再取下一帧。长度头一凑齐就校验，非法立即报错，不等超长正文。
class ControlFrameDecoder {
public:
  // 缓冲里有未凑齐的字节（半个长度头或半个载荷）。
  bool has_partial() const { return buffer_.size() > 0; }

  void append(const std::uint8_t* data, std::size_t size, std::size_t offset, std::size_t length);
  void append(const common::Bytes& data) { append(data.data(), data.size(), 0, data.size()); }

  // 取下一帧载荷；不够一帧时返回 nullopt。长度非法抛 MalformedMessage。
  std::optional<common::Bytes> next();
  void clear() { buffer_.clear(); }
  std::size_t buffered() const { return buffer_.size(); }

private:
  common::ReceiveBuffer buffer_{4096};
};

} // namespace hicar7::hisight
