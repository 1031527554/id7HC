// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/hisight/video/VideoDepacketizer.kt。
#include "hisight/video_depacketizer.h"

#include "common/error.h"

#include <algorithm>
#include <cstring>
#include <string>

namespace hicar7::hisight {
namespace {

constexpr int kPayloadType = 96;
constexpr int kLastSequence = 64999;
constexpr int kSequenceCount = kLastSequence + 1;
constexpr std::size_t kInitialBuffer = 256 * 1024;

int be16(const std::uint8_t* b, std::size_t at) {
  return (static_cast<int>(b[at]) << 8) | static_cast<int>(b[at + 1]);
}

std::uint32_t be32(const std::uint8_t* b, std::size_t at) {
  return (static_cast<std::uint32_t>(b[at]) << 24) | (static_cast<std::uint32_t>(b[at + 1]) << 16) |
         (static_cast<std::uint32_t>(b[at + 2]) << 8) | static_cast<std::uint32_t>(b[at + 3]);
}

} // namespace

VideoDepacketizer::VideoDepacketizer(const std::uint8_t* session_key, std::size_t key_size,
                                     AccessUnitSink sink)
    : cipher_(session_key, key_size), sink_(std::move(sink)), pes_(kInitialBuffer), es_(kInitialBuffer) {
  if (key_size != common::AesCtr::KEY_BYTES) {
    throw common::RangeError("会话密钥必须是 16 字节: " + std::to_string(key_size));
  }
}

void VideoDepacketizer::feed(const std::uint8_t* data, std::size_t size, std::size_t offset,
                             std::size_t length) {
  if (offset > size || length > size - offset) {
    throw common::RangeError("范围非法: offset=" + std::to_string(offset) +
                             " length=" + std::to_string(length) +
                             " size=" + std::to_string(size));
  }
  if (failed_) throw common::MalformedMessage("视频流已经失败，不能继续使用");
  bytes_received_ += static_cast<std::int64_t>(length);
  try {
    consume(data, offset, offset + length);
  } catch (...) {
    failed_ = true;
    throw;
  }
}

void VideoDepacketizer::finish() {
  if (failed_) throw common::MalformedMessage("视频流已经失败");
  if (state_ != kStateLength || head_fill_ != 0) {
    throw common::MalformedMessage("视频连接结束时仍有未收完的 RTP 包");
  }
  if (pes_length_ != 0) {
    throw common::MalformedMessage("视频连接结束时 PES 缺少结尾 marker");
  }
}

void VideoDepacketizer::consume(const std::uint8_t* data, std::size_t from, std::size_t to) {
  std::size_t pos = from;
  while (pos < to) {
    switch (state_) {
    case kStateLength: {
      pos = fill_head(data, pos, to, 4);
      if (head_fill_ == 4) {
        head_fill_ = 0;
        const std::uint32_t length = be32(head_, 0);
        if (length < 1 || length > static_cast<std::uint32_t>(MAX_PACKET)) {
          throw common::MalformedMessage("视频 RTP 包长 " + std::to_string(length) + " 不在 1..10MiB");
        }
        if (length < 12) throw common::MalformedMessage("视频 RTP 包不足 12 字节");
        packet_length_ = length;
        state_ = kStateFixedHeader;
      }
      break;
    }
    case kStateFixedHeader: {
      pos = fill_head(data, pos, to, 12);
      if (head_fill_ == 12) {
        head_fill_ = 0;
        parse_fixed_header();
      }
      break;
    }
    case kStateSkipCsrc:
    case kStateSkipExtension: {
      const std::size_t n = std::min(skip_remaining_, to - pos);
      pos += n;
      skip_remaining_ -= n;
      if (skip_remaining_ == 0) {
        if (state_ == kStateSkipCsrc && has_extension_) {
          state_ = kStateExtensionHeader;
        } else {
          begin_payload();
        }
      }
      break;
    }
    case kStateExtensionHeader: {
      pos = fill_head(data, pos, to, 4);
      if (head_fill_ == 4) {
        head_fill_ = 0;
        const int profile = be16(head_, 0);
        const int extension_length = be16(head_, 2);
        // 扩展长度的单位是字节，不乘 4；profile 只要求最低位为 1。
        if ((profile & 1) != 1) {
          throw common::MalformedMessage("视频 RTP 扩展 profile 最低位不是 1");
        }
        header_length_ += static_cast<std::size_t>(4 + extension_length);
        if (header_length_ >= packet_length_) {
          throw common::MalformedMessage("视频 RTP 扩展截断或缺少载荷");
        }
        skip_remaining_ = static_cast<std::size_t>(extension_length);
        if (skip_remaining_ > 0) {
          state_ = kStateSkipExtension;
        } else {
          begin_payload();
        }
      }
      break;
    }
    case kStatePayload: {
      const std::size_t n = std::min(payload_remaining_, to - pos);
      std::memcpy(pes_.data() + pes_length_, data + pos, n);
      pes_length_ += n;
      pos += n;
      payload_remaining_ -= n;
      if (payload_remaining_ == 0) {
        packets_received_++;
        state_ = kStateLength;
        if (resyncing_ && pes_packets_ == 0 && !looks_like_pes_start()) {
          // 断档后等下一帧的开头：这个包在一帧中间，丢掉（它带 marker 也不交）。
          discard(1);
          pes_length_ = 0;
        } else {
          resyncing_ = false;
          pes_packets_++;
          if (marker_) deliver();
        }
      }
      break;
    }
    }
  }
}

std::size_t VideoDepacketizer::fill_head(const std::uint8_t* data, std::size_t pos, std::size_t to,
                                        std::size_t size) {
  const std::size_t n = std::min(size - head_fill_, to - pos);
  std::memcpy(head_ + head_fill_, data + pos, n);
  head_fill_ += n;
  return pos + n;
}

void VideoDepacketizer::parse_fixed_header() {
  const int b0 = head_[0];
  const int b1 = head_[1];
  if ((b0 >> 6) != 2) throw common::MalformedMessage("视频 RTP 版本不是 2");
  if ((b0 & 0x20) != 0) throw common::MalformedMessage("视频 RTP 带 padding，未实现");
  if ((b1 & 0x7F) != kPayloadType) throw common::MalformedMessage("视频 RTP 载荷类型不是 96");
  has_extension_ = (b0 & 0x10) != 0;
  csrc_count_ = b0 & 0x0F;
  marker_ = (b1 & 0x80) != 0;
  sequence_ = be16(head_, 2);
  timestamp_ = be32(head_, 4);
  ssrc_ = be32(head_, 8);
  header_length_ = 12 + 4 * static_cast<std::size_t>(csrc_count_);
  if (header_length_ >= packet_length_) {
    throw common::MalformedMessage("视频 RTP 的 CSRC 截断或缺少载荷");
  }
  if (has_extension_ && header_length_ + 4 >= packet_length_) {
    throw common::MalformedMessage("视频 RTP 扩展头截断");
  }
  skip_remaining_ = 4 * static_cast<std::size_t>(csrc_count_);
  if (skip_remaining_ > 0) {
    state_ = kStateSkipCsrc;
  } else if (has_extension_) {
    state_ = kStateExtensionHeader;
  } else {
    begin_payload();
  }
}

void VideoDepacketizer::begin_payload() {
  const std::size_t payload_length = packet_length_ - header_length_;
  if (last_sequence_ >= 0) {
    const int expected = (last_sequence_ == kLastSequence) ? 0 : last_sequence_ + 1;
    if (sequence_ != expected) on_sequence_gap(expected);
  }
  if (stream_ssrc_ >= 0 && static_cast<std::int64_t>(ssrc_) != stream_ssrc_) {
    throw common::MalformedMessage("视频 RTP 的 SSRC 在连接中改变");
  }
  if (pes_length_ > 0 && static_cast<std::int64_t>(timestamp_) != pes_timestamp_) {
    throw common::MalformedMessage("同一 PES 内 RTP 时间戳改变");
  }
  if (static_cast<std::int64_t>(pes_length_) + static_cast<std::int64_t>(payload_length) > MAX_PES) {
    throw common::MalformedMessage("未完成的 PES 超过 10MiB");
  }
  if (pes_length_ == 0) {
    pes_first_sequence_ = sequence_;
    pes_timestamp_ = timestamp_;
  }
  last_sequence_ = sequence_;
  stream_ssrc_ = ssrc_;
  if (pes_.size() < pes_length_ + payload_length) {
    grow(pes_, pes_length_, pes_length_ + payload_length);
  }
  payload_remaining_ = payload_length;
  state_ = kStatePayload;
}

void VideoDepacketizer::on_sequence_gap(int expected) {
  sequence_gaps_++;
  // 不用 Math.floorMod：低版本安卓没有。
  int ahead = -1;
  if (sequence_ <= kLastSequence) {
    ahead = ((sequence_ - expected) % kSequenceCount + kSequenceCount) % kSequenceCount;
  }
  const std::int64_t lost =
      (ahead >= 1 && ahead < kSequenceCount / 2) ? static_cast<std::int64_t>(ahead) : 0;
  packets_lost_ += lost;
  if (gap_jumps_ == 0) {
    gap_expected_ = expected;
    gap_received_ = sequence_;
  }
  gap_jumps_++;
  gap_lost_ += lost;
  if (pes_packets_ > 0) discard(pes_packets_);
  pes_length_ = 0;
  pes_packets_ = 0;
  resyncing_ = true;
}

void VideoDepacketizer::discard(std::int64_t packets) {
  packets_discarded_ += packets;
  gap_discarded_ += packets;
}

bool VideoDepacketizer::looks_like_pes_start() const {
  return pes_length_ >= 14 && pes_[0] == 0 && pes_[1] == 0 && pes_[2] == 1 && pes_[6] == 0x84 &&
         (pes_[7] & 0x80) != 0;
}

void VideoDepacketizer::deliver() {
  const std::uint8_t* p = pes_.data();
  const std::size_t n = pes_length_;
  if (n < 14 || p[0] != 0 || p[1] != 0 || p[2] != 1) {
    throw common::MalformedMessage("视频 PES 头截断或起始码错误");
  }
  const int declared = be16(p, 4);
  if (declared != 0 && static_cast<std::size_t>(declared + 6) != n) {
    throw common::MalformedMessage("视频 PES 声明长度与实际不符");
  }
  const int flags = p[7];
  if (p[6] != 0x84 || (flags & 0x80) == 0) {
    throw common::MalformedMessage("视频 PES 标志不是 0x84 或缺少 PTS");
  }
  const std::int64_t pts = ((static_cast<std::int64_t>(p[9]) & 0x06) << 29) |
                           ((static_cast<std::int64_t>(p[10]) & 0xFF) << 22) |
                           ((static_cast<std::int64_t>(p[11]) & 0xFE) << 14) |
                           ((static_cast<std::int64_t>(p[12]) & 0xFF) << 7) |
                           ((static_cast<std::int64_t>(p[13]) & 0xFE) >> 1);
  const int header_data = p[8];
  std::size_t es_offset = 14;
  if ((flags & 1) != 0 && header_data > 0) {
    if (header_data == 1 || n <= 14 || p[14] != 0x8E) {
      throw common::MalformedMessage("视频 PES 扩展长度或 0x8e 标识错误");
    }
    es_offset = 15 + static_cast<std::size_t>(header_data);
  }
  if (es_offset + common::AesCtr::IV_BYTES >= n) {
    throw common::MalformedMessage("视频 PES 缺少完整 IV 或 ES 为空");
  }
  const std::size_t cipher_start = es_offset + common::AesCtr::IV_BYTES;
  const std::size_t es_length = n - cipher_start;
  if (es_.size() < es_length) grow(es_, 0, es_length);
  cipher_.transform(p, n, es_offset, p, n, cipher_start, es_length, es_.data(), es_.size(), 0);

  unit_.data = es_.data();
  unit_.offset = 0;
  unit_.length = es_length;
  unit_.rtp_timestamp = timestamp_;
  unit_.pts90k = pts;
  unit_.first_sequence = pes_first_sequence_;
  unit_.last_sequence = sequence_;
  if (gap_jumps_ == 0) {
    unit_.gap_before.reset();
  } else {
    auto gap = std::make_shared<VideoGap>();
    gap->expected_sequence = gap_expected_;
    gap->received_sequence = gap_received_;
    gap->jumps = gap_jumps_;
    gap->packets_lost = gap_lost_;
    gap->packets_discarded = gap_discarded_;
    unit_.gap_before = gap;
  }
  gap_jumps_ = 0;
  gap_lost_ = 0;
  gap_discarded_ = 0;
  pes_length_ = 0;
  pes_packets_ = 0;
  if (sink_) sink_(unit_);
  frames_delivered_++;
}

void VideoDepacketizer::grow(common::Bytes& buffer, std::size_t keep, std::size_t needed) {
  std::size_t cap = buffer.size();
  while (cap < needed) cap = std::min(cap * 2, static_cast<std::size_t>(MAX_PES));
  common::Bytes out(cap);
  if (keep > 0) std::memcpy(out.data(), buffer.data(), keep);
  buffer.swap(out);
}

} // namespace hicar7::hisight
