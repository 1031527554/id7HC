// SPDX-License-Identifier: GPL-3.0-only
#include "dmsdp/audio/mic_packetizer.h"

#include "common/error.h"   // 单数：RangeError 在这里（我第一版写成 errors.h ✗）

namespace hicar7::dmsdp::audio {
namespace {

void put_u16(std::uint8_t* out, std::size_t at, std::uint16_t value) {
  out[at] = static_cast<std::uint8_t>(value >> 8);
  out[at + 1] = static_cast<std::uint8_t>(value & 0xFF);
}

void put_u32(std::uint8_t* out, std::size_t at, std::uint32_t value) {
  out[at] = static_cast<std::uint8_t>(value >> 24);
  out[at + 1] = static_cast<std::uint8_t>((value >> 16) & 0xFF);
  out[at + 2] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
  out[at + 3] = static_cast<std::uint8_t>(value & 0xFF);
}

constexpr std::uint8_t kRtpVersionByte = 0x80;
constexpr std::uint8_t kMarker = 0x80;

void require_range(std::size_t offset, std::size_t length, std::size_t size) {
  if (offset > size || length > size - offset) {
    throw common::RangeError("MicPacketizer：范围非法（offset=" + std::to_string(offset) +
                             " length=" + std::to_string(length) + " size=" +
                             std::to_string(size) + "）");
  }
}

} // namespace

void MicPacketizer::write_rtp_header(std::uint8_t* target, int payload_type, bool marker,
                                     std::uint32_t timestamp) {
  target[0] = kRtpVersionByte;
  target[1] = static_cast<std::uint8_t>(payload_type | (marker ? kMarker : 0));
  put_u16(target, 2, sequence_);
  put_u32(target, 4, timestamp);
  put_u32(target, 8, SSRC);
  sequence_ = static_cast<std::uint16_t>((sequence_ + 1u) & 0xFFFFu);
}

common::Bytes MicPacketizer::seal(const std::uint8_t* source, std::size_t length) {
  common::Bytes iv(common::AesCtr::IV_BYTES);
  random_->next_bytes(iv.data(), iv.size());
  const std::size_t sealed_length = common::AesCtr::IV_BYTES + length;
  common::Bytes frame(FRAME_HEADER + sealed_length);
  frame[0] = FRAME_ENCRYPTED;
  put_u16(frame.data(), 1, static_cast<std::uint16_t>(sealed_length));
  for (std::size_t i = 0; i < iv.size(); ++i) frame[FRAME_HEADER + i] = iv[i];
  cipher_->transform(iv.data(), iv.size(), 0, source, length, 0, length, frame.data(),
                     frame.size(), FRAME_HEADER + common::AesCtr::IV_BYTES);
  packets_ += 1;
  bytes_ += frame.size();
  return frame;
}

std::vector<common::Bytes> MicPacketizer::pcm(const std::uint8_t* data, std::size_t size,
                                              std::size_t offset, std::size_t length,
                                              std::uint32_t timestamp) {
  require_range(offset, length, size);
  if (length == 0 || length > MAX_PCM_BUFFER) {
    throw common::RangeError("MicPacketizer：一块 PCM 应为 1.." + std::to_string(MAX_PCM_BUFFER) +
                             " 字节，实际 " + std::to_string(length));
  }
  const std::size_t count = (length + PCM_FRAGMENT - 1) / PCM_FRAGMENT;
  std::vector<common::Bytes> frames;
  frames.reserve(count);
  common::Bytes plain(RTP_HEADER + PCM_HEADER + PCM_FRAGMENT);
  for (std::size_t index = 0; index < count; ++index) {
    const std::size_t start = index * PCM_FRAGMENT;
    const std::size_t n = (PCM_FRAGMENT < length - start) ? PCM_FRAGMENT : (length - start);
    const bool last = (index + 1 == count);
    std::uint8_t position = POSITION_MIDDLE;
    if (index == 0) {
      position = POSITION_FIRST;          // 唯一一片也算"第一片"（与上游一致 ✓）
    } else if (last) {
      position = POSITION_LAST;
    }
    /* 12 字节分片头：其余字节为 0（扩展标志/长度都是 0）✓ */
    for (std::size_t i = RTP_HEADER; i < RTP_HEADER + PCM_HEADER; ++i) plain[i] = 0;
    plain[RTP_HEADER + 1] = position;
    put_u16(plain.data(), RTP_HEADER + 4, static_cast<std::uint16_t>(index));
    put_u16(plain.data(), RTP_HEADER + 10, static_cast<std::uint16_t>(n));
    for (std::size_t i = 0; i < n; ++i) {
      plain[RTP_HEADER + PCM_HEADER + i] = data[offset + start + i];
    }
    write_rtp_header(plain.data(), PT_PCM, /*marker=*/last, timestamp);
    frames.push_back(seal(plain.data(), RTP_HEADER + PCM_HEADER + n));
  }
  return frames;
}

common::Bytes MicPacketizer::aac(const std::uint8_t* data, std::size_t size, std::size_t offset,
                                 std::size_t length, std::uint32_t timestamp) {
  require_range(offset, length, size);
  if (length == 0 || length > MAX_AAC_FRAME) {
    throw common::RangeError("MicPacketizer：一个 AAC 帧应为 1.." + std::to_string(MAX_AAC_FRAME) +
                             " 字节，实际 " + std::to_string(length));
  }
  common::Bytes buffer(RTP_HEADER + length);
  write_rtp_header(buffer.data(), PT_AAC, /*marker=*/true, timestamp);
  for (std::size_t i = 0; i < length; ++i) buffer[RTP_HEADER + i] = data[offset + i];
  return seal(buffer.data(), buffer.size());
}

} // namespace hicar7::dmsdp::audio
