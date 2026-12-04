// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/NearbyFrameDecoder.kt。
//
// 控制帧的流式拆帧器：TCP 一次读到的数据可能是半帧，也可能粘着好几帧。
// 用法：每读到一段数据就 feed，然后反复调 next 直到它返回"没有"。
// 出错时与车机端一致：首字节不是 0x7F、CRC 不符、结构非法时**清空整个缓冲**再抛
// MalformedMessage，连接不断，后面的新数据重新开始拆。
//
// 两条 OpenHC 自定的防护：载荷长度超过 max_payload、标志段的值超过 MAX_FLAG_VALUE 字节时
// 当作非法，防止对端用一个巨大的长度让我们无限攒缓冲。
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include "common/bytes.h"
#include "common/receive_buffer.h"
#include "nearby/frame.h"

namespace hicar7::nearby {

class NearbyFrameDecoder {
public:
  // 控制通道上的消息都很小（手机首包 163 字节），64 KiB 足够宽裕。
  static constexpr int DEFAULT_MAX_PAYLOAD = 64 * 1024;
  // 标志段的值目前只有 10 字节（种子 TLV）。
  static constexpr std::size_t MAX_FLAG_VALUE = 256;

  explicit NearbyFrameDecoder(int max_payload = DEFAULT_MAX_PAYLOAD);

  // 缓冲里还没拆成帧的字节数。
  std::size_t buffered() const { return buffer_.size(); }

  void feed(const std::uint8_t* data, std::size_t size, std::size_t offset, std::size_t length);
  void feed(const hicar7::common::Bytes& data) { feed(data.data(), data.size(), 0, data.size()); }

  // 取下一帧；数据还不够一帧时返回 nullopt。数据非法时清空缓冲并抛 MalformedMessage。
  std::optional<NearbyFrame> next();

  void clear() { buffer_.clear(); }

private:
  std::optional<NearbyFrame> parse();
  std::optional<std::pair<int, int>> decode_ea(const hicar7::common::Bytes& buf, std::size_t offset,
                                               std::size_t end, const char* field,
                                               std::size_t frame_start);

  hicar7::common::ReceiveBuffer buffer_;
  int max_payload_;
};

} // namespace hicar7::nearby
