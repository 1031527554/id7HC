// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/hisight/video/VideoDepacketizer.kt。
//
// 视频连接的流式拆包：`BE32 RTP 包长 ‖ RTP 包`，RTP 载荷按 marker 拼成 PES，
// PES 头是明文，只有其后的 ES 是 `IV16 ‖ AES-CTR 密文`。
//
// 缓冲策略（与上游一致）：只把变长的 RTP 头（固定 12 字节、扩展头 4 字节）暂存在小数组里，
// CSRC 与扩展内容按计数跳过；载荷从调用方数组直接拷进可复用的 PES 缓冲（每字节只拷一次）；
// marker 到达后把 ES 解密到另一块可复用的输出缓冲，经 AccessUnit 交出。两块缓冲按需倍增、不缩小，上限 10MiB。
//
// 序号跳变（丢包、重复包、序号倒退）**不判失败**：手机拥塞时会整批丢帧，序号随之跳过。
// 跳变时丢掉拼了一半的帧，之后只从一帧（PES）的开头接上；接上后交出的第一帧带 gapBefore。
// 同一 PES 内时间戳变化、连接中 SSRC 变化、包头格式不对仍直接判失败，失败后不能继续使用。
// 序号在 64999 之后回到 0（不是 65535）。
#pragma once

#include <cstddef>
#include <cstdint>

#include "common/aes_ctr.h"
#include "common/bytes.h"
#include "hisight/access_unit.h"

namespace hicar7::hisight {

class VideoDepacketizer {
public:
  static constexpr std::int64_t MAX_PACKET = 10LL * 1024 * 1024;
  // 本机资源限制（不是协议字段）：未完成的 PES 最多 10MiB。
  static constexpr std::int64_t MAX_PES = MAX_PACKET;

  // sessionKey 必须是 16 字节（否则抛 RangeError）。
  VideoDepacketizer(const std::uint8_t* session_key, std::size_t key_size, AccessUnitSink sink);
  explicit VideoDepacketizer(const common::Bytes& session_key, AccessUnitSink sink)
      : VideoDepacketizer(session_key.data(), session_key.size(), std::move(sink)) {}

  // 喂入一段流。范围非法抛 RangeError；流已失败抛 MalformedMessage。
  void feed(const std::uint8_t* data, std::size_t size, std::size_t offset, std::size_t length);
  void feed(const common::Bytes& data) { feed(data.data(), data.size(), 0, data.size()); }

  // 连接关闭时调用：残留半个包或缺 marker 的 PES 都算失败。
  void finish();

  bool failed() const { return failed_; }
  std::int64_t frames_delivered() const { return frames_delivered_; }
  std::int64_t packets_received() const { return packets_received_; }
  std::int64_t bytes_received() const { return bytes_received_; }
  std::int64_t sequence_gaps() const { return sequence_gaps_; }
  std::int64_t packets_lost() const { return packets_lost_; }
  std::int64_t packets_discarded() const { return packets_discarded_; }

private:
  enum State {
    kStateLength = 0,
    kStateFixedHeader = 1,
    kStateSkipCsrc = 2,
    kStateExtensionHeader = 3,
    kStateSkipExtension = 4,
    kStatePayload = 5,
  };

  void consume(const std::uint8_t* data, std::size_t from, std::size_t to);
  std::size_t fill_head(const std::uint8_t* data, std::size_t pos, std::size_t to, std::size_t size);
  void parse_fixed_header();
  void begin_payload();
  void on_sequence_gap(int expected);
  void discard(std::int64_t packets);
  bool looks_like_pes_start() const;
  void deliver();
  static void grow(common::Bytes& buffer, std::size_t keep, std::size_t needed);

  common::AesCtr cipher_;
  AccessUnitSink sink_;
  AccessUnit unit_;

  int state_ = kStateLength;
  std::uint8_t head_[12]{};
  std::size_t head_fill_ = 0;
  std::size_t packet_length_ = 0;
  std::size_t header_length_ = 0;
  std::size_t skip_remaining_ = 0;
  std::size_t payload_remaining_ = 0;

  int csrc_count_ = 0;
  bool has_extension_ = false;
  bool marker_ = false;
  int sequence_ = 0;
  std::uint32_t timestamp_ = 0;
  std::uint32_t ssrc_ = 0;

  int last_sequence_ = -1;
  std::int64_t stream_ssrc_ = -1;
  std::int64_t pes_timestamp_ = 0;
  int pes_first_sequence_ = 0;
  int pes_packets_ = 0;  // 当前 PES 已收下的包数（断档时算进丢掉的包）

  bool resyncing_ = false;  // 断档后还没接上：下一帧开头之前的包都丢掉
  int gap_jumps_ = 0;
  int gap_expected_ = -1;
  int gap_received_ = -1;
  std::int64_t gap_lost_ = 0;
  std::int64_t gap_discarded_ = 0;

  common::Bytes pes_;
  std::size_t pes_length_ = 0;
  common::Bytes es_;

  bool failed_ = false;
  std::int64_t frames_delivered_ = 0;
  std::int64_t packets_received_ = 0;
  std::int64_t bytes_received_ = 0;
  std::int64_t sequence_gaps_ = 0;
  std::int64_t packets_lost_ = 0;
  std::int64_t packets_discarded_ = 0;
};

} // namespace hicar7::hisight
