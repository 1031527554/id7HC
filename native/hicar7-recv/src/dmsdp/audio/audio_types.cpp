// SPDX-License-Identifier: GPL-3.0-only
#include "dmsdp/audio/audio_types.h"

#include "common/bytes.h"

namespace hicar7::dmsdp::audio {
namespace {

constexpr std::int64_t BASE = 1000;
constexpr int MAX_BUS = 63;
constexpr std::int64_t KEY_MASK = (1LL << 12) - 1;  // 低 12 位
constexpr int USAGE_SHIFT = 16;
constexpr std::int64_t LOW_MASK = 0xFFFF;

std::string hex(const Bytes& bytes) { return common::to_hex(bytes); }

} // namespace

const char* to_string(AudioTransport transport) {
  switch (transport) {
  case AudioTransport::TCP: return "TCP";
  case AudioTransport::UDP: return "UDP";
  case AudioTransport::FILLP: return "FillP";
  }
  return "?";
}

const char* to_string(AudioCodec codec) { return codec == AudioCodec::PCM ? "PCM" : "AAC"; }

const char* to_string(PcmByteOrder order) {
  switch (order) {
  case PcmByteOrder::UNDECIDED: return "未判断";
  case PcmByteOrder::LITTLE: return "小端";
  case PcmByteOrder::BIG: return "大端";
  }
  return "?";
}

const char* to_string(AudioRoute route) {
  switch (route) {
  case AudioRoute::MEDIA: return "媒体";
  case AudioRoute::NAVIGATION: return "导航";
  case AudioRoute::VOICE: return "提示与语音";
  case AudioRoute::CALL: return "通话";
  case AudioRoute::RINGTONE: return "铃声";
  }
  return "?";
}

std::optional<AudioRoute> route_of_usage(int usage) {
  switch (usage) {
  case USAGE_MEDIA:
  case USAGE_GAME: return AudioRoute::MEDIA;
  case USAGE_NAVIGATION: return AudioRoute::NAVIGATION;
  case USAGE_CALL:
  case USAGE_CALL_SIGNALLING: return AudioRoute::CALL;
  case USAGE_RINGTONE: return AudioRoute::RINGTONE;
  case 4:
  case 5:
  case 7:
  case 8:
  case 9:
  case 10:
  case 11:
  case 13:
  case 16:
  case 17:
  case 18: return AudioRoute::VOICE;
  default: return std::nullopt;
  }
}

std::int64_t AudioBus::key_of(std::int64_t ssrc) { return ssrc & KEY_MASK; }

int AudioBus::of(std::int64_t ssrc) { return of_lane(key_of(ssrc)); }

int AudioBus::usage_of(std::int64_t ssrc) {
  return static_cast<int>((static_cast<std::uint64_t>(ssrc) >> USAGE_SHIFT) & LOW_MASK);
}

std::int64_t AudioBus::lane(std::int64_t ssrc, std::int64_t trailer_bus) {
  return trailer_bus < 0 ? key_of(ssrc) : (BASE + trailer_bus) & KEY_MASK;
}

int AudioBus::of_lane(std::int64_t lane) {
  return lane >= BASE && lane <= BASE + MAX_BUS ? static_cast<int>(lane - BASE) : UNKNOWN;
}

std::string AudioBus::label(int bus) {
  return bus == UNKNOWN ? "未知路号" : "第 " + std::to_string(bus) + " 路";
}

std::string AudioBus::lane_label(std::int64_t lane) {
  const int bus = of_lane(lane);
  return bus == UNKNOWN ? "源 " + std::to_string(lane) : "第 " + std::to_string(lane - BASE) + " 路";
}

std::string AudioStreamInfo::to_string() const {
  return "数据会话 " + data_session_id + "（" + std::to_string(sample_rate) + "Hz / " +
         std::to_string(channels) + " 声道 / " + std::to_string(bits_per_sample) + " 位，编码 " +
         audio::to_string(codec) + "，" + audio::to_string(transport) + "）";
}

Bytes AudioPacket::copy_payload() const {
  if (data == nullptr || length == 0) return Bytes();
  return Bytes(data + offset, data + offset + length);
}

std::string AudioPacket::to_string() const {
  return "AudioPacket(" + AudioBus::label(bus) + "，用途 " + std::to_string(usage) + "，" +
         audio::to_string(route) + "，序号 " + std::to_string(sequence) + "，PT " +
         std::to_string(payload_type) + "，" + std::to_string(length) + " 字节)";
}

std::string AudioFraming::to_string() const {
  const std::string layers = std::string(frame_encrypted ? "整帧 IV16+密文，解开是 RTP" : "帧内直接是 RTP") +
                             (payload_encrypted ? "，RTP 载荷又是 IV16+密文" : "，RTP 载荷不再加密");
  std::string leading;
  if (leading_frames > 0) leading = "，开头跳过 " + std::to_string(leading_frames) + " 帧非 RTP";
  std::string lengths;
  for (std::size_t i = 0; i < payload_lengths.size(); ++i) {
    if (i > 0) lengths += "/";
    lengths += std::to_string(payload_lengths[i]);
  }
  return "分帧=" + frame + "（" + layers + leading + "），载荷 " + audio::to_string(payload_codec) +
         "，PT=" + std::to_string(payload_type) + "，SSRC=" + std::to_string(ssrc) + "（" +
         AudioBus::label(AudioBus::of(ssrc)) + "），RTP 头 " + rtp_header + "，前几包载荷 " + lengths +
         " 字节，可播放=" + (playable ? "是" : "否（像噪声，静音）") + "，原始前 " +
         std::to_string(head.size()) + " 字节=" + hex(head) + "，载荷前 " +
         std::to_string(payload_head.size()) + " 字节=" + hex(payload_head);
}

} // namespace hicar7::dmsdp::audio
