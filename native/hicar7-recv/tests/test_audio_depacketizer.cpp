// SPDX-License-Identifier: GPL-3.0-only
// dmsdp 音频：拆包与焦点消息的测试。
//
// 镜像 OpenHC (GPL-3.0-only) core/dmsdp/audio/{AudioDepacketizerTest.kt(643), AudioFocusMessagesTest.kt(147)}
// 与 AudioTestSupport.kt(153) 的期望值。数据全部现场合成（密钥 00..0f、SSRC 0x11223344 之类一眼假值）。
//
// 与上游的差异（见 docs/audio.md）：
//   · 加密用**独立的 CTR 实现**（Aes128 分组 + 大端计数器），不经被测的 AesCtr —— 与上游"用 JCE 另实现一遍"同理。
//   · 随机数据用例用自己的确定性 PRNG（mt19937）；它验证的是**性质**（噪声不像声音、随机数据认不出分帧），
//     不与 Java Random 逐字节对齐。
#include "dmsdp/audio/audio_depacketizer.h"

#include "check.h"
#include "common/aes.h"
#include "common/aes_ctr.h"
#include "common/bytes.h"
#include "common/error.h"
#include "dmsdp/audio/audio_focus.h"

#include <cmath>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

using hicar7::common::Aes128;
using hicar7::common::AesCtr;
using hicar7::common::Bytes;
using hicar7::dmsdp::audio::Adts;
using hicar7::dmsdp::audio::AudioBus;
using hicar7::dmsdp::audio::AudioCodec;
using hicar7::dmsdp::audio::AudioDepacketizer;
using hicar7::dmsdp::audio::AudioFraming;
using hicar7::dmsdp::audio::AudioPacket;
using hicar7::dmsdp::audio::AudioRoute;
using hicar7::dmsdp::audio::AudioRouter;
using hicar7::dmsdp::audio::AudioStreamInfo;
using hicar7::dmsdp::audio::AudioTransport;
using hicar7::dmsdp::audio::CarAudioFocus;
using hicar7::dmsdp::audio::FrameKind;
using hicar7::dmsdp::audio::PayloadHeader;
using hicar7::dmsdp::audio::PcmByteOrder;
using hicar7::dmsdp::audio::PcmProbe;
using hicar7::dmsdp::audio::PhoneAudioFocus;
using hicar7::dmsdp::audio::PhoneCallPhase;
using hicar7::dmsdp::audio::PhoneStateMessages;
using hicar7::dmsdp::audio::phone_call_phase_of;
using hicar7::dmsdp::audio::RtpView;

namespace {

constexpr std::int64_t SSRC = 0x11223344;
constexpr int PT = 96;

Bytes key() {
  Bytes out(16);
  for (int i = 0; i < 16; ++i) out[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i);
  return out;
}

AudioStreamInfo stream_of(AudioCodec codec = AudioCodec::PCM, int channels = 2,
                          const std::string& id = "77") {
  AudioStreamInfo stream;
  stream.data_session_id = id;
  stream.sample_rate = 48000;
  stream.channels = channels;
  stream.bits_per_sample = 16;
  stream.requested_codec = 0;
  stream.codec = codec;
  stream.transport = AudioTransport::TCP;
  stream.parameters = "SampleRate=48000;Format=16;ChannelNum=" + std::to_string(channels) + ";Codec=0";
  return stream;
}

void put16(Bytes& out, std::size_t at, int value, bool big_endian) {
  if (big_endian) {
    out[at] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
    out[at + 1] = static_cast<std::uint8_t>(value & 0xFF);
  } else {
    out[at] = static_cast<std::uint8_t>(value & 0xFF);
    out[at + 1] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
  }
}

// 双声道 440Hz / 660Hz 正弦，frames 帧、从 start_frame 起，16 位（可大端）。
Bytes pcm(int start_frame, int frames = 1024, bool big_endian = false, double amplitude = 8000.0) {
  constexpr double PI = 3.14159265358979323846;
  Bytes out(static_cast<std::size_t>(frames) * 4);
  for (int i = 0; i < frames; ++i) {
    const double t = static_cast<double>(start_frame + i) / 48000.0;
    const int left = static_cast<int>(std::lround(amplitude * std::sin(2 * PI * 440 * t)));
    const int right = static_cast<int>(std::lround(amplitude * std::sin(2 * PI * 660 * t)));
    put16(out, static_cast<std::size_t>(i) * 4, left, big_endian);
    put16(out, static_cast<std::size_t>(i) * 4 + 2, right, big_endian);
  }
  return out;
}

// 一个 ADTS 帧：AAC-LC、48kHz、双声道、无 CRC，帧长 = 7 + body。
Bytes adts(const Bytes& body, int trailing = 0) {
  const int length = static_cast<int>(body.size()) + 7;
  Bytes out;
  out.push_back(0xFF);
  out.push_back(0xF1);
  out.push_back(0x4C);
  out.push_back(static_cast<std::uint8_t>(0x80 | (length >> 11)));
  out.push_back(static_cast<std::uint8_t>((length >> 3) & 0xFF));
  out.push_back(static_cast<std::uint8_t>(((length & 7) << 5) | 0x1F));
  out.push_back(0xFC);
  out.insert(out.end(), body.begin(), body.end());
  for (int i = 0; i < trailing; ++i) out.push_back(0x5A);
  return out;
}

// PCM 载荷前的 12 字节头：00 01 ‖ BE64 时间戳 ‖ BE16 数据长度（长度可以故意写错）。
Bytes pcm_header(std::int64_t timestamp, int data_length) {
  Bytes out(12, 0);
  out[1] = 1;
  for (int i = 0; i < 8; ++i) {
    out[2 + static_cast<std::size_t>(i)] =
        static_cast<std::uint8_t>((static_cast<std::uint64_t>(timestamp) >> (56 - 8 * i)) & 0xFF);
  }
  out[10] = static_cast<std::uint8_t>((data_length >> 8) & 0xFF);
  out[11] = static_cast<std::uint8_t>(data_length & 0xFF);
  return out;
}

Bytes rtp(int sequence, const Bytes& payload, std::int64_t ssrc = SSRC, int pt = PT,
          bool marker = false) {
  const std::int64_t timestamp = static_cast<std::int64_t>(sequence) * 1024;
  Bytes out;
  out.push_back(0x80);
  out.push_back(static_cast<std::uint8_t>((marker ? 0x80 : 0) | pt));
  out.push_back(static_cast<std::uint8_t>((sequence >> 8) & 0xFF));
  out.push_back(static_cast<std::uint8_t>(sequence & 0xFF));
  for (int i = 0; i < 4; ++i) {
    out.push_back(static_cast<std::uint8_t>((timestamp >> (24 - 8 * i)) & 0xFF));
  }
  for (int i = 0; i < 4; ++i) {
    out.push_back(static_cast<std::uint8_t>((ssrc >> (24 - 8 * i)) & 0xFF));
  }
  out.insert(out.end(), payload.begin(), payload.end());
  return out;
}

Bytes rtcp_sender_report() {
  Bytes out(28, 0);
  out[0] = 0x80;
  out[1] = 200;
  out[3] = 6;
  return out;
}

// 独立的 AES-128-CTR（用 Aes128 分组原语自己拼计数器），**不经过被测的 AesCtr**。
Bytes ctr_xor(const Bytes& iv, const Bytes& data) {
  const Bytes k = key();
  const Aes128 aes(k.data(), k.size());
  Bytes counter = iv;
  Bytes out(data.size(), 0);
  for (std::size_t offset = 0; offset < data.size(); offset += 16) {
    std::uint8_t keystream[16] = {0};
    aes.encrypt_block(counter.data(), keystream);
    for (std::size_t i = 0; i < 16 && offset + i < data.size(); ++i) {
      out[offset + i] = static_cast<std::uint8_t>(data[offset + i] ^ keystream[i]);
    }
    for (int i = 15; i >= 0; --i) {  // 大端整体加一
      counter[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(counter[static_cast<std::size_t>(i)] + 1);
      if (counter[static_cast<std::size_t>(i)] != 0) break;
    }
  }
  return out;
}

// IV16 ‖ AES-CTR 密文；IV 由 iv_seed 决定。
Bytes seal(const Bytes& plain, int iv_seed) {
  Bytes iv(16);
  for (int i = 0; i < 16; ++i) {
    iv[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(iv_seed * 31 + i * 7);
  }
  Bytes out = iv;
  const Bytes body = ctr_xor(iv, plain);
  out.insert(out.end(), body.begin(), body.end());
  return out;
}

Bytes frame_of(FrameKind kind, const Bytes& body, bool sealed = false) {
  const int n = static_cast<int>(body.size());
  Bytes out;
  switch (kind) {
  case FrameKind::LENGTH32:
    out = {static_cast<std::uint8_t>((n >> 24) & 0xFF), static_cast<std::uint8_t>((n >> 16) & 0xFF),
           static_cast<std::uint8_t>((n >> 8) & 0xFF), static_cast<std::uint8_t>(n & 0xFF)};
    break;
  case FrameKind::LENGTH16:
    out = {static_cast<std::uint8_t>((n >> 8) & 0xFF), static_cast<std::uint8_t>(n & 0xFF)};
    break;
  case FrameKind::CONTROL:
    out = {static_cast<std::uint8_t>(sealed ? 0xAB : 0x00), static_cast<std::uint8_t>((n >> 8) & 0xFF),
           static_cast<std::uint8_t>(n & 0xFF)};
    break;
  case FrameKind::INTERLEAVED:
    out = {'$', 0, static_cast<std::uint8_t>((n >> 8) & 0xFF), static_cast<std::uint8_t>(n & 0xFF)};
    break;
  }
  out.insert(out.end(), body.begin(), body.end());
  return out;
}

// count 个音频包按 kind 分帧拼成的字节流；返回（字节流，各包的 PCM 载荷）。
void pcm_stream(FrameKind kind, bool sealed, int count, Bytes& bytes, std::vector<Bytes>& payloads,
                int first_sequence = 100, bool big_endian = false) {
  bytes.clear();
  payloads.clear();
  for (int i = 0; i < count; ++i) {
    const Bytes payload = pcm(i * 1024, 1024, big_endian);
    payloads.push_back(payload);
    const Bytes packet = rtp((first_sequence + i) & 0xFFFF, payload);
    const Bytes framed = frame_of(kind, sealed ? seal(packet, i + 1) : packet, sealed);
    bytes.insert(bytes.end(), framed.begin(), framed.end());
  }
}

// 记下拆包器的全部输出（对应上游的 Recorder）。
class Recorder : public AudioDepacketizer::Output {
public:
  void on_framing(const AudioFraming& value) override { framing = value; has_framing = true; }
  void on_unknown(const std::string& reason, const Bytes& head) override {
    unknown_reason = reason;
    unknown_head = head;
    has_unknown = true;
  }
  void on_packet(const AudioPacket& packet) override {
    payloads.push_back(packet.copy_payload());
    sequences.push_back(packet.sequence);
    buses.push_back(packet.bus);
    lanes.push_back(packet.lane);
    usages.push_back(packet.usage);
    orders.push_back(packet.byte_order);
    codecs.push_back(packet.codec);
    playable.push_back(packet.playable);
  }
  void on_note(const std::string& message) override { notes.push_back(message); }

  AudioFraming framing;
  bool has_framing = false;
  std::string unknown_reason;
  Bytes unknown_head;
  bool has_unknown = false;
  std::vector<Bytes> payloads;
  std::vector<int> sequences;
  std::vector<int> buses;
  std::vector<std::int64_t> lanes;
  std::vector<int> usages;
  std::vector<PcmByteOrder> orders;
  std::vector<AudioCodec> codecs;
  std::vector<bool> playable;
  std::vector<std::string> notes;

  int count_note(const std::string& needle) const {
    int total = 0;
    for (const std::string& note : notes) {
      if (note.find(needle) != std::string::npos) total += 1;
    }
    return total;
  }
  bool any_note(const std::string& needle) const { return count_note(needle) > 0; }
  int count_prefix(const std::string& prefix) const {
    int total = 0;
    for (const std::string& note : notes) {
      if (note.rfind(prefix, 0) == 0) total += 1;
    }
    return total;
  }
};

// 按不同大小切块喂入（覆盖半包、粘包）。
void feed_in_pieces(AudioDepacketizer& depacketizer, const Bytes& bytes) {
  const std::size_t sizes[] = {1, 7, 100, 333, 4096, 13};
  std::size_t pos = 0;
  std::size_t i = 0;
  while (pos < bytes.size()) {
    const std::size_t n = std::min(sizes[i++ % 6], bytes.size() - pos);
    depacketizer.feed(bytes.data(), bytes.size(), pos, n);
    pos += n;
  }
}

std::string hex_of(const Bytes& bytes) { return hicar7::common::to_hex(bytes); }

} // namespace

// ══════════════════════════════ 拆包 ══════════════════════════════

HICAR7_TEST(audio_every_candidate_is_recognized_and_decrypted) {
  const FrameKind kinds[] = {FrameKind::LENGTH32, FrameKind::LENGTH16, FrameKind::CONTROL,
                             FrameKind::INTERLEAVED};
  for (FrameKind kind : kinds) {
    for (int sealed = 0; sealed <= 1; ++sealed) {
      Bytes bytes;
      std::vector<Bytes> payloads;
      pcm_stream(kind, sealed == 1, 6, bytes, payloads);
      AesCtr cipher(key());
      Recorder recorder;
      const AudioStreamInfo stream = stream_of();
      AudioDepacketizer depacketizer(cipher, stream, recorder);
      feed_in_pieces(depacketizer, bytes);
      depacketizer.finish();
      CHECK_TRUE(recorder.has_framing);
      CHECK_EQ(recorder.framing.frame, std::string(hicar7::dmsdp::audio::frame_kind_label(kind)));
      CHECK_EQ(recorder.framing.frame_encrypted, sealed == 1);
      CHECK_EQ(recorder.framing.payload_encrypted, false);
      CHECK_EQ(recorder.framing.playable, true);
      CHECK_EQ(recorder.framing.leading_frames, 0);
      CHECK_EQ(recorder.framing.payload_type, PT);
      CHECK_EQ(recorder.framing.ssrc, SSRC);
      CHECK_EQ(recorder.framing.rtp_header, std::string("CC=0，X=0，P=0"));
      CHECK_EQ(recorder.payloads.size(), payloads.size());
      for (std::size_t i = 0; i < payloads.size() && i < recorder.payloads.size(); ++i) {
        CHECK_EQ(hex_of(recorder.payloads[i]), hex_of(payloads[i]));
      }
      CHECK_EQ(recorder.sequences.size(), std::size_t{6});
      for (std::size_t i = 0; i < recorder.sequences.size(); ++i) {
        CHECK_EQ(recorder.sequences[i], 100 + static_cast<int>(i));
      }
      CHECK_EQ(depacketizer.sequence_gaps, 0);
      CHECK_EQ(depacketizer.bad_frames, 0);
      CHECK_EQ(depacketizer.bytes, static_cast<std::int64_t>(bytes.size()));
    }
  }
}

HICAR7_TEST(audio_byte_by_byte_feeding_gives_the_same_result) {
  Bytes bytes;
  std::vector<Bytes> payloads;
  pcm_stream(FrameKind::LENGTH32, true, 5, bytes, payloads);
  AesCtr cipher(key());
  Recorder recorder;
  const AudioStreamInfo stream = stream_of();
  AudioDepacketizer depacketizer(cipher, stream, recorder);
  for (std::size_t i = 0; i < bytes.size(); ++i) depacketizer.feed(bytes.data(), bytes.size(), i, 1);
  CHECK_TRUE(recorder.has_framing);
  CHECK_EQ(recorder.framing.frame, std::string("4 字节大端长度"));
  CHECK_EQ(recorder.payloads.size(), payloads.size());
  for (std::size_t i = 0; i < payloads.size() && i < recorder.payloads.size(); ++i) {
    CHECK_EQ(hex_of(recorder.payloads[i]), hex_of(payloads[i]));
  }
  Bytes head(bytes.begin(), bytes.begin() + 32);
  CHECK_EQ(hex_of(recorder.framing.head), hex_of(head));  // 结论里带着最早的 32 个原始字节
}

HICAR7_TEST(audio_encrypted_payload_inside_plain_rtp_is_detected) {
  std::vector<Bytes> payloads;
  Bytes bytes;
  for (int i = 0; i < 4; ++i) {
    const Bytes payload = pcm(i * 1024);
    payloads.push_back(payload);
    const Bytes framed = frame_of(FrameKind::LENGTH32, rtp(10 + i, seal(payload, 50 + i)));
    bytes.insert(bytes.end(), framed.begin(), framed.end());
  }
  AesCtr cipher(key());
  Recorder recorder;
  const AudioStreamInfo stream = stream_of();
  AudioDepacketizer depacketizer(cipher, stream, recorder);
  feed_in_pieces(depacketizer, bytes);
  CHECK_TRUE(recorder.has_framing);
  CHECK_EQ(recorder.framing.frame_encrypted, false);
  CHECK_EQ(recorder.framing.payload_encrypted, true);
  CHECK_EQ(recorder.framing.playable, true);
  CHECK_EQ(recorder.framing.payload_lengths.size(), std::size_t{3});
  for (int length : recorder.framing.payload_lengths) CHECK_EQ(length, 4096);
  for (std::size_t i = 0; i < payloads.size() && i < recorder.payloads.size(); ++i) {
    CHECK_EQ(hex_of(recorder.payloads[i]), hex_of(payloads[i]));
  }
}

HICAR7_TEST(audio_noise_like_pcm_payload_is_marked_unplayable) {
  std::mt19937 rng(7);
  std::uniform_int_distribution<int> byte(0, 255);
  Bytes bytes;
  for (int i = 0; i < 4; ++i) {
    Bytes noise(4096);
    for (auto& value : noise) value = static_cast<std::uint8_t>(byte(rng));
    const Bytes framed = frame_of(FrameKind::LENGTH16, rtp(i, noise));
    bytes.insert(bytes.end(), framed.begin(), framed.end());
  }
  AesCtr cipher(key());
  Recorder recorder;
  const AudioStreamInfo stream = stream_of();
  AudioDepacketizer depacketizer(cipher, stream, recorder);
  feed_in_pieces(depacketizer, bytes);
  CHECK_TRUE(recorder.has_framing);
  CHECK_EQ(recorder.framing.playable, false);
  CHECK_EQ(recorder.payloads.size(), std::size_t{4});  // 照样交出，由上层决定不放
  for (bool playable : recorder.playable) CHECK_EQ(playable, false);
}

HICAR7_TEST(audio_random_bytes_are_not_recognized) {
  std::mt19937 rng(42);
  std::uniform_int_distribution<int> byte(0, 255);
  Bytes bytes(300 * 1024);
  for (auto& value : bytes) value = static_cast<std::uint8_t>(byte(rng));
  AesCtr cipher(key());
  Recorder recorder;
  const AudioStreamInfo stream = stream_of();
  AudioDepacketizer depacketizer(cipher, stream, recorder);
  depacketizer.feed(bytes.data(), bytes.size(), 0, bytes.size());
  depacketizer.finish();
  CHECK_EQ(recorder.has_framing, false);
  CHECK_TRUE(recorder.has_unknown);
  CHECK_EQ(recorder.payloads.size(), std::size_t{0});
  CHECK_EQ(depacketizer.bytes, static_cast<std::int64_t>(bytes.size()));  // 失败后的字节也计数
}

HICAR7_TEST(audio_frames_that_only_look_like_version_two_are_not_locked) {
  std::mt19937 rng(3);
  std::uniform_int_distribution<int> byte(0, 255);
  Bytes bytes;
  for (int i = 0; i < 12; ++i) {
    Bytes body(200);
    for (auto& value : body) value = static_cast<std::uint8_t>(byte(rng));
    body[0] = 0x80;
    body[1] = 96;
    const Bytes framed = frame_of(FrameKind::LENGTH32, body);
    bytes.insert(bytes.end(), framed.begin(), framed.end());
  }
  AesCtr cipher(key());
  Recorder recorder;
  const AudioStreamInfo stream = stream_of();
  AudioDepacketizer depacketizer(cipher, stream, recorder);
  depacketizer.feed(bytes.data(), bytes.size(), 0, bytes.size());
  depacketizer.finish();
  CHECK_EQ(recorder.has_framing, false);
  CHECK_TRUE(recorder.has_unknown);
  CHECK_EQ(recorder.payloads.size(), std::size_t{0});
}

HICAR7_TEST(audio_leading_non_rtp_frame_and_interleaved_rtcp_are_skipped) {
  const Bytes hello = {'h', 'e', 'l', 'l', 'o', ',', ' ', 'n', 'o', 't', ' ', 'r', 't', 'p', '!', '!'};
  std::vector<Bytes> payloads;
  for (int i = 0; i < 4; ++i) payloads.push_back(pcm(i * 1024));
  Bytes bytes = frame_of(FrameKind::LENGTH32, hello);
  Bytes one = frame_of(FrameKind::LENGTH32, rtp(1, payloads[0]));
  bytes.insert(bytes.end(), one.begin(), one.end());
  Bytes rtcp = frame_of(FrameKind::LENGTH32, rtcp_sender_report());
  bytes.insert(bytes.end(), rtcp.begin(), rtcp.end());
  for (int i = 1; i < 4; ++i) {
    Bytes more = frame_of(FrameKind::LENGTH32, rtp(1 + i, payloads[static_cast<std::size_t>(i)]));
    bytes.insert(bytes.end(), more.begin(), more.end());
  }
  AesCtr cipher(key());
  Recorder recorder;
  const AudioStreamInfo stream = stream_of();
  AudioDepacketizer depacketizer(cipher, stream, recorder);
  feed_in_pieces(depacketizer, bytes);
  CHECK_EQ(recorder.framing.leading_frames, 1);
  CHECK_EQ(recorder.payloads.size(), std::size_t{4});
  CHECK_EQ(depacketizer.rtcp_packets, 1);
  CHECK_EQ(depacketizer.bad_frames, 0);  // 开头那一帧算前导，不算坏帧
}

HICAR7_TEST(audio_sequence_gaps_are_counted_and_wraps_are_not) {
  const int sequences[] = {64998, 64999, 0, 1, 65535, 0, 3};
  Bytes bytes;
  for (int i = 0; i < 7; ++i) {
    const Bytes framed = frame_of(FrameKind::LENGTH32, rtp(sequences[i], pcm(i * 1024)));
    bytes.insert(bytes.end(), framed.begin(), framed.end());
  }
  AesCtr cipher(key());
  Recorder recorder;
  const AudioStreamInfo stream = stream_of();
  AudioDepacketizer depacketizer(cipher, stream, recorder);
  feed_in_pieces(depacketizer, bytes);
  CHECK_EQ(recorder.sequences.size(), std::size_t{7});
  for (std::size_t i = 0; i < recorder.sequences.size() && i < 7; ++i) {
    CHECK_EQ(recorder.sequences[i], sequences[i]);
  }
  // 1 → 65535 和 0 → 3 是跳变；64999 → 0、65535 → 0 是回绕。
  CHECK_EQ(depacketizer.sequence_gaps, 2);
}

HICAR7_TEST(audio_interleaved_streams_are_recognized_and_tracked_per_ssrc) {
  const std::int64_t ssrcs[] = {1008, 1000, 1008, 1000, 1008, 1008, 1000};
  const int sequences[] = {500, 9, 501, 10, 502, 503, 12};
  Bytes bytes;
  for (int i = 0; i < 7; ++i) {
    const Bytes packet = rtp(sequences[i], pcm(i * 1024), ssrcs[i]);
    const Bytes framed = frame_of(FrameKind::CONTROL, seal(packet, i + 1), true);
    bytes.insert(bytes.end(), framed.begin(), framed.end());
  }
  AesCtr cipher(key());
  Recorder recorder;
  const AudioStreamInfo stream = stream_of();
  AudioDepacketizer depacketizer(cipher, stream, recorder);
  feed_in_pieces(depacketizer, bytes);
  CHECK_TRUE(recorder.has_framing);
  CHECK_EQ(recorder.framing.frame, std::string("标志 00/AB + 2 字节大端长度"));
  CHECK_EQ(recorder.framing.ssrc, 1008);  // 凑够 3 包的是第 8 路
  CHECK_EQ(recorder.sequences.size(), std::size_t{7});
  for (std::size_t i = 0; i < recorder.sequences.size() && i < 7; ++i) {
    CHECK_EQ(recorder.sequences[i], sequences[i]);  // 按到达顺序全部交出
  }
  const int expected_buses[] = {8, 0, 8, 0, 8, 8, 0};
  for (std::size_t i = 0; i < recorder.buses.size() && i < 7; ++i) {
    CHECK_EQ(recorder.buses[i], expected_buses[i]);
  }
  for (int usage : recorder.usages) CHECK_EQ(usage, 0);  // 这几路的 SSRC 没带用途
  CHECK_EQ(depacketizer.sequence_gaps, 1);               // 只有第 0 路 10 → 12 算跳变
  CHECK_TRUE(depacketizer.streams().find("第 8 路 4 包") != std::string::npos);
  CHECK_TRUE(depacketizer.streams().find("第 0 路 3 包") != std::string::npos);
  CHECK_TRUE(recorder.any_note("新的一路"));
}

HICAR7_TEST(audio_usage_bits_in_the_ssrc_are_split_from_the_bus) {
  const std::int64_t call = 0x000203EA;
  Bytes bytes;
  for (int i = 0; i < 4; ++i) {
    const Bytes framed = frame_of(FrameKind::LENGTH32, rtp(i, pcm(i * 1024), call));
    bytes.insert(bytes.end(), framed.begin(), framed.end());
  }
  AesCtr cipher(key());
  Recorder recorder;
  const AudioStreamInfo stream = stream_of();
  AudioDepacketizer depacketizer(cipher, stream, recorder);
  feed_in_pieces(depacketizer, bytes);
  CHECK_EQ(recorder.framing.ssrc, call);
  for (int bus : recorder.buses) CHECK_EQ(bus, 2);
  for (int usage : recorder.usages) CHECK_EQ(usage, 2);
}

HICAR7_TEST(audio_too_many_lanes_during_detection_are_rejected) {
  const auto build = [](int lanes) {
    Bytes bytes;
    for (int i = 0; i < lanes; ++i) {
      const Bytes framed = frame_of(FrameKind::LENGTH32, rtp(i, pcm(0), 0x5000 + i));
      bytes.insert(bytes.end(), framed.begin(), framed.end());
    }
    for (int k = 1; k <= 3; ++k) {
      const Bytes framed = frame_of(FrameKind::LENGTH32, rtp(k, pcm(0), 0x5000));
      bytes.insert(bytes.end(), framed.begin(), framed.end());
    }
    return bytes;
  };
  const auto detect = [](const Bytes& bytes) {
    AesCtr cipher(key());
    auto* recorder = new Recorder();
    auto* stream = new AudioStreamInfo(stream_of());
    auto* depacketizer = new AudioDepacketizer(cipher, *stream, *recorder);
    depacketizer->feed(bytes.data(), bytes.size(), 0, bytes.size());
    depacketizer->finish();
    const bool framed = recorder->has_framing;
    const std::size_t payloads = recorder->payloads.size();
    delete depacketizer;
    delete stream;
    delete recorder;
    return std::make_pair(framed, payloads);
  };
  CHECK_EQ(detect(build(AudioDepacketizer::MAX_LANES)).first, true);  // 4 路以内照常认
  const auto too_many = detect(build(AudioDepacketizer::MAX_LANES + 1));
  CHECK_EQ(too_many.first, false);  // 第 5 路一出现这种分帧就判不对
  CHECK_EQ(too_many.second, std::size_t{0});

  Bytes random;
  for (int i = 0; i < 8; ++i) {
    const Bytes framed = frame_of(FrameKind::LENGTH32, rtp(i, pcm(0), 0x6000 + i));
    random.insert(random.end(), framed.begin(), framed.end());
  }
  CHECK_EQ(detect(random).first, false);  // 每帧一路：认不出来
}

HICAR7_TEST(audio_pcm_byte_order_is_decided) {
  for (int big = 0; big <= 1; ++big) {
    Bytes bytes;
    std::vector<Bytes> payloads;
    pcm_stream(FrameKind::LENGTH16, true, 6, bytes, payloads, 100, big == 1);
    AesCtr cipher(key());
    Recorder recorder;
    const AudioStreamInfo stream = stream_of();
    AudioDepacketizer depacketizer(cipher, stream, recorder);
    feed_in_pieces(depacketizer, bytes);
    const PcmByteOrder expected = big == 1 ? PcmByteOrder::BIG : PcmByteOrder::LITTLE;
    CHECK_EQ(depacketizer.pcm_byte_order(), expected);
    CHECK_EQ(recorder.orders.back(), expected);
    CHECK_EQ(recorder.orders.front(), PcmByteOrder::UNDECIDED);  // 攒够数据之前不下结论
    CHECK_TRUE(recorder.any_note("字节序"));
    for (std::size_t i = 0; i < payloads.size() && i < recorder.payloads.size(); ++i) {
      CHECK_EQ(hex_of(recorder.payloads[i]), hex_of(payloads[i]));  // 载荷原样交出，转换由播放端做
    }
  }
}

HICAR7_TEST(audio_desync_after_lock_switches_to_raw_without_throwing) {
  Bytes bytes;
  std::vector<Bytes> payloads;
  pcm_stream(FrameKind::LENGTH32, false, 4, bytes, payloads);
  AesCtr cipher(key());
  Recorder recorder;
  const AudioStreamInfo stream = stream_of();
  AudioDepacketizer depacketizer(cipher, stream, recorder);
  depacketizer.feed(bytes.data(), bytes.size(), 0, bytes.size());
  CHECK_EQ(recorder.payloads.size(), std::size_t{4});
  const Bytes garbage = {0x7F, 0x7F, 0x7F, 0x7F, 1, 2, 3};
  depacketizer.feed(garbage.data(), garbage.size(), 0, garbage.size());
  const Bytes more = frame_of(FrameKind::LENGTH32, rtp(200, pcm(0)));
  depacketizer.feed(more.data(), more.size(), 0, more.size());
  depacketizer.finish();
  CHECK_EQ(recorder.payloads.size(), std::size_t{4});  // 失步之后不再拆包
  CHECK_TRUE(recorder.any_note("失步"));
  CHECK_TRUE(depacketizer.conclusion.find("失步") != std::string::npos);
}

HICAR7_TEST(audio_connection_ending_after_two_good_frames_still_locks) {
  Bytes bytes;
  std::vector<Bytes> payloads;
  pcm_stream(FrameKind::CONTROL, true, 2, bytes, payloads);
  AesCtr cipher(key());
  Recorder recorder;
  const AudioStreamInfo stream = stream_of();
  AudioDepacketizer depacketizer(cipher, stream, recorder);
  depacketizer.feed(bytes.data(), bytes.size(), 0, bytes.size());
  CHECK_EQ(recorder.has_framing, false);  // 两包还不够
  depacketizer.finish();
  CHECK_TRUE(recorder.has_framing);
  CHECK_EQ(recorder.framing.frame, std::string("标志 00/AB + 2 字节大端长度"));
  CHECK_EQ(recorder.payloads.size(), payloads.size());
}

HICAR7_TEST(audio_aac_payload_with_adts_header_is_checked_for_the_extra_layer) {
  std::mt19937 rng(9);
  std::uniform_int_distribution<int> byte(0, 255);
  const auto adts_unit = [&rng, &byte]() {
    Bytes body(300);
    for (auto& value : body) value = static_cast<std::uint8_t>(byte(rng));
    return adts(body);
  };
  const AudioStreamInfo stream = stream_of(AudioCodec::AAC);
  for (int payload_sealed = 0; payload_sealed <= 1; ++payload_sealed) {
    std::vector<Bytes> units;
    for (int i = 0; i < 4; ++i) units.push_back(adts_unit());
    Bytes bytes;
    for (int i = 0; i < 4; ++i) {
      const Bytes payload =
          payload_sealed == 1 ? seal(units[static_cast<std::size_t>(i)], 90 + i) : units[static_cast<std::size_t>(i)];
      const Bytes framed = frame_of(FrameKind::LENGTH32, rtp(i, payload));
      bytes.insert(bytes.end(), framed.begin(), framed.end());
    }
    AesCtr cipher(key());
    Recorder recorder;
    AudioDepacketizer depacketizer(cipher, stream, recorder);
    feed_in_pieces(depacketizer, bytes);
    CHECK_TRUE(recorder.has_framing);
    CHECK_EQ(recorder.framing.payload_encrypted, payload_sealed == 1);
    CHECK_EQ(recorder.framing.playable, true);
    for (std::size_t i = 0; i < units.size() && i < recorder.payloads.size(); ++i) {
      CHECK_EQ(hex_of(recorder.payloads[i]), hex_of(units[i]));
    }
  }
}

HICAR7_TEST(audio_actual_codec_follows_the_payload_not_the_request) {
  std::mt19937 rng(11);
  std::uniform_int_distribution<int> byte(0, 255);
  Bytes adts_bytes;
  for (int i = 0; i < 4; ++i) {
    Bytes body(300);
    for (auto& value : body) value = static_cast<std::uint8_t>(byte(rng));
    const Bytes unit = adts(body);
    const Bytes framed = frame_of(FrameKind::CONTROL, seal(rtp(i, unit), 20 + i), true);
    adts_bytes.insert(adts_bytes.end(), framed.begin(), framed.end());
  }
  {
    AesCtr cipher(key());
    Recorder recorder;
    const AudioStreamInfo asked_pcm = stream_of(AudioCodec::PCM);
    AudioDepacketizer depacketizer(cipher, asked_pcm, recorder);
    feed_in_pieces(depacketizer, adts_bytes);
    CHECK_EQ(recorder.framing.payload_codec, AudioCodec::AAC);
    CHECK_EQ(recorder.codecs.size(), std::size_t{4});
    for (AudioCodec codec : recorder.codecs) CHECK_EQ(codec, AudioCodec::AAC);
    for (bool playable : recorder.playable) CHECK_EQ(playable, true);
    CHECK_TRUE(recorder.any_note("手机实际发的是 AAC") && recorder.any_note("车机要的是 PCM"));
  }
  Bytes pcm_bytes;
  std::vector<Bytes> payloads;
  pcm_stream(FrameKind::CONTROL, true, 6, pcm_bytes, payloads);
  AesCtr cipher2(key());
  Recorder recorder2;
  const AudioStreamInfo asked_aac = stream_of(AudioCodec::AAC);
  AudioDepacketizer depacketizer2(cipher2, asked_aac, recorder2);
  feed_in_pieces(depacketizer2, pcm_bytes);
  CHECK_EQ(recorder2.framing.payload_codec, AudioCodec::PCM);
  for (AudioCodec codec : recorder2.codecs) CHECK_EQ(codec, AudioCodec::PCM);
  CHECK_EQ(depacketizer2.pcm_byte_order(), PcmByteOrder::LITTLE);  // 实际是 PCM 就照样判断字节序
  for (std::size_t i = 0; i < payloads.size() && i < recorder2.payloads.size(); ++i) {
    CHECK_EQ(hex_of(recorder2.payloads[i]), hex_of(payloads[i]));
  }
  CHECK_TRUE(recorder2.any_note("手机实际发的是 PCM") && recorder2.any_note("车机要的是 AAC"));
  CHECK_TRUE(depacketizer2.conclusion.find("载荷 PCM") != std::string::npos);
}

HICAR7_TEST(audio_undecidable_payload_follows_the_request) {
  const AudioCodec codecs[] = {AudioCodec::PCM, AudioCodec::AAC};
  for (AudioCodec asked : codecs) {
    std::mt19937 rng(5);
    std::uniform_int_distribution<int> byte(0, 255);
    Bytes bytes;
    for (int i = 0; i < 4; ++i) {
      Bytes body(400);
      for (auto& value : body) value = static_cast<std::uint8_t>(byte(rng));
      const Bytes framed = frame_of(FrameKind::LENGTH16, rtp(i, body));
      bytes.insert(bytes.end(), framed.begin(), framed.end());
    }
    AesCtr cipher(key());
    Recorder recorder;
    const AudioStreamInfo stream = stream_of(asked);
    AudioDepacketizer depacketizer(cipher, stream, recorder);
    feed_in_pieces(depacketizer, bytes);
    CHECK_EQ(recorder.framing.payload_codec, asked);
    CHECK_EQ(recorder.framing.playable, asked == AudioCodec::AAC);
    CHECK_TRUE(recorder.any_note("既不像 ADTS 也不像 PCM"));
  }
}

HICAR7_TEST(audio_too_short_payload_follows_the_request_and_stays_playable) {
  const AudioCodec codecs[] = {AudioCodec::PCM, AudioCodec::AAC};
  for (AudioCodec asked : codecs) {
    std::mt19937 rng(8);
    std::uniform_int_distribution<int> byte(0, 255);
    Bytes bytes;
    for (int i = 0; i < 4; ++i) {
      Bytes body(60);
      for (auto& value : body) value = static_cast<std::uint8_t>(byte(rng));
      const Bytes framed = frame_of(FrameKind::LENGTH32, rtp(i, body));
      bytes.insert(bytes.end(), framed.begin(), framed.end());
    }
    AesCtr cipher(key());
    Recorder recorder;
    const AudioStreamInfo stream = stream_of(asked);
    AudioDepacketizer depacketizer(cipher, stream, recorder);
    feed_in_pieces(depacketizer, bytes);
    CHECK_EQ(recorder.framing.payload_codec, asked);
    CHECK_EQ(recorder.framing.playable, true);
    CHECK_TRUE(recorder.any_note("载荷太短"));
  }
}

HICAR7_TEST(audio_adts_frame_followed_by_extra_bytes_is_still_aac) {
  Bytes bytes;
  for (int i = 0; i < 4; ++i) {
    const Bytes framed = frame_of(FrameKind::LENGTH32, rtp(i, adts(Bytes(200, 0), 3)));
    bytes.insert(bytes.end(), framed.begin(), framed.end());
  }
  AesCtr cipher(key());
  Recorder recorder;
  const AudioStreamInfo stream = stream_of(AudioCodec::PCM);
  AudioDepacketizer depacketizer(cipher, stream, recorder);
  feed_in_pieces(depacketizer, bytes);
  CHECK_EQ(recorder.framing.payload_codec, AudioCodec::AAC);  // 帧长小于载荷长也算 ADTS
}

HICAR7_TEST(audio_adts_behind_the_payload_header_is_aac_with_the_header_stripped) {
  std::mt19937 rng(13);
  std::uniform_int_distribution<int> byte(0, 255);
  const AudioCodec codecs[] = {AudioCodec::PCM, AudioCodec::AAC};
  for (AudioCodec asked : codecs) {
    for (int payload_sealed = 0; payload_sealed <= 1; ++payload_sealed) {
      const int sizes[] = {300, 317, 288, 301, 299};
      Bytes bytes;
      std::vector<Bytes> units;
      for (int i = 0; i < 5; ++i) {
        Bytes body(static_cast<std::size_t>(sizes[i]));
        for (auto& value : body) value = static_cast<std::uint8_t>(byte(rng));
        const Bytes unit = adts(body);
        units.push_back(unit);
        Bytes headed = pcm_header(i * 1024, static_cast<int>(unit.size()));
        headed.insert(headed.end(), unit.begin(), unit.end());
        headed.insert(headed.end(), {1, 2, 3, 4});
        const Bytes payload = payload_sealed == 1 ? seal(headed, 30 + i) : headed;
        const Bytes framed = frame_of(FrameKind::LENGTH32, rtp(i, payload));
        bytes.insert(bytes.end(), framed.begin(), framed.end());
      }
      AesCtr cipher(key());
      Recorder recorder;
      const AudioStreamInfo stream = stream_of(asked);
      AudioDepacketizer depacketizer(cipher, stream, recorder);
      feed_in_pieces(depacketizer, bytes);
      CHECK_TRUE(recorder.has_framing);
      CHECK_EQ(recorder.framing.payload_codec, AudioCodec::AAC);
      CHECK_EQ(recorder.framing.payload_encrypted, payload_sealed == 1);
      CHECK_EQ(recorder.framing.playable, true);
      CHECK_EQ(recorder.payloads.size(), units.size());
      for (std::size_t i = 0; i < units.size() && i < recorder.payloads.size(); ++i) {
        CHECK_EQ(hex_of(recorder.payloads[i]), hex_of(units[i]));  // 只剩 ADTS 帧
      }
      CHECK_EQ(depacketizer.aac_headers_stripped, static_cast<std::int64_t>(units.size()));
      CHECK_EQ(depacketizer.pcm_headers_stripped, 0);
      CHECK_EQ(recorder.count_note("AAC 载荷前有 12 字节头"), 1);
      CHECK_TRUE(depacketizer.conclusion.find("AAC 载荷去掉 12 字节头") != std::string::npos);
    }
  }
}

HICAR7_TEST(audio_payload_header_rules) {
  const Bytes unit = adts(Bytes(250, 0));  // 帧长 257，奇数
  Bytes headed = pcm_header(7, static_cast<int>(unit.size()));
  headed.insert(headed.end(), unit.begin(), unit.end());
  CHECK_EQ(PayloadHeader::adts_length(headed.data(), 0, headed.size()),
           static_cast<int>(unit.size()));
  CHECK_EQ(PayloadHeader::pcm_length(headed.data(), 0, headed.size()), -1);  // PCM 长度必须偶数
  Bytes tail = headed;
  tail.insert(tail.end(), PayloadHeader::MAX_TRAILER, 0);
  CHECK_EQ(PayloadHeader::adts_length(tail.data(), 0, tail.size()), static_cast<int>(unit.size()));
  Bytes too_long = tail;
  too_long.push_back(0);
  CHECK_EQ(PayloadHeader::adts_length(too_long.data(), 0, too_long.size()), -1);  // 超上限
  Bytes mismatch = pcm_header(7, static_cast<int>(unit.size()) + 1);
  mismatch.insert(mismatch.end(), unit.begin(), unit.end());
  mismatch.push_back(0);
  CHECK_EQ(PayloadHeader::adts_length(mismatch.data(), 0, mismatch.size()), -1);  // 长度不一致
  CHECK_EQ(PayloadHeader::adts_length(unit.data(), 0, unit.size()), -1);          // 不带头
  const Bytes tone = pcm(0, 64);
  Bytes headed_pcm = pcm_header(7, static_cast<int>(tone.size()));
  headed_pcm.insert(headed_pcm.end(), tone.begin(), tone.end());
  CHECK_EQ(PayloadHeader::pcm_length(headed_pcm.data(), 0, headed_pcm.size()),
           static_cast<int>(tone.size()));
  CHECK_EQ(PayloadHeader::adts_length(headed_pcm.data(), 0, headed_pcm.size()), -1);  // 头后不是 ADTS
}

HICAR7_TEST(audio_adts_header_check) {
  const Bytes unit = adts(Bytes(3, 0));
  CHECK_EQ(Adts::looks_like(unit.data(), 0, unit.size()), true);
  Bytes with_tail = unit;
  with_tail.insert(with_tail.end(), {1, 2});
  CHECK_EQ(Adts::looks_like(with_tail.data(), 0, with_tail.size()), true);  // 尾部多几个字节
  CHECK_EQ(Adts::looks_like(unit.data(), 0, unit.size() - 1), false);       // 声明的帧长超出数据
  Bytes bad_layer = unit;
  bad_layer[1] = 0xF3;
  CHECK_EQ(Adts::looks_like(bad_layer.data(), 0, bad_layer.size()), false);  // layer 不是 00
  Bytes bad_rate = unit;
  bad_rate[2] = static_cast<std::uint8_t>(13 << 2);
  CHECK_EQ(Adts::looks_like(bad_rate.data(), 0, bad_rate.size()), false);  // 采样率索引 13 不在表里
  Bytes with_crc = unit;
  with_crc[1] = 0xF0;
  CHECK_EQ(Adts::looks_like(with_crc.data(), 0, with_crc.size()), true);  // 带 CRC 的 9 字节头
  Bytes short_crc = adts(Bytes(0, 0));
  short_crc[1] = 0xF0;
  short_crc.insert(short_crc.end(), 5, 0);
  CHECK_EQ(Adts::looks_like(short_crc.data(), 0, short_crc.size()), false);  // 帧长 7 < 头长 9
}

HICAR7_TEST(audio_one_adts_looking_pcm_packet_does_not_flip_the_decision) {
  Bytes first = pcm(0);
  first[0] = 0xFF;
  first[1] = 0xF0;
  CHECK_EQ(Adts::looks_like(first.data(), 0, first.size()), true);  // 这一包单看确实像
  Bytes bytes = frame_of(FrameKind::LENGTH32, rtp(0, first));
  for (int i = 1; i < 5; ++i) {
    const Bytes framed = frame_of(FrameKind::LENGTH32, rtp(i, pcm(i * 1024)));
    bytes.insert(bytes.end(), framed.begin(), framed.end());
  }
  AesCtr cipher(key());
  Recorder recorder;
  const AudioStreamInfo stream = stream_of(AudioCodec::AAC);
  AudioDepacketizer depacketizer(cipher, stream, recorder);
  feed_in_pieces(depacketizer, bytes);
  CHECK_EQ(recorder.framing.payload_codec, AudioCodec::PCM);
}

HICAR7_TEST(audio_pcm_payload_that_is_not_whole_frames_is_reported_once) {
  Bytes bytes;
  for (int i = 0; i < 5; ++i) {
    Bytes clipped = pcm(i * 1024);
    clipped.resize(4094);
    const Bytes framed = frame_of(FrameKind::LENGTH32, rtp(i, clipped));
    bytes.insert(bytes.end(), framed.begin(), framed.end());
  }
  AesCtr cipher(key());
  Recorder recorder;
  const AudioStreamInfo stream = stream_of();
  AudioDepacketizer depacketizer(cipher, stream, recorder);
  feed_in_pieces(depacketizer, bytes);
  CHECK_EQ(recorder.framing.payload_codec, AudioCodec::PCM);
  CHECK_EQ(recorder.count_note("不是整帧"), 1);
}

HICAR7_TEST(audio_pcm_header_is_stripped_when_its_length_field_matches) {
  Bytes bytes;
  std::vector<Bytes> tones;
  for (int i = 0; i < 10; ++i) {  // 10 包才攒够判断字节序的样本（每包 256 帧）
    const Bytes data = pcm(i * 256, 256);
    tones.push_back(data);
    Bytes payload = pcm_header(static_cast<std::int64_t>(i) * 5333, static_cast<int>(data.size()));
    payload.insert(payload.end(), data.begin(), data.end());
    const Bytes framed = frame_of(FrameKind::CONTROL, seal(rtp(i, payload, SSRC, 0), 60 + i), true);
    bytes.insert(bytes.end(), framed.begin(), framed.end());
  }
  AesCtr cipher(key());
  Recorder recorder;
  const AudioStreamInfo stream = stream_of();
  AudioDepacketizer depacketizer(cipher, stream, recorder);
  feed_in_pieces(depacketizer, bytes);
  CHECK_EQ(recorder.framing.payload_codec, AudioCodec::PCM);
  CHECK_EQ(recorder.framing.payload_lengths.size(), std::size_t{3});
  for (int length : recorder.framing.payload_lengths) CHECK_EQ(length, 1036);  // 结论里是带头的原始长度
  for (std::size_t i = 0; i < tones.size() && i < recorder.payloads.size(); ++i) {
    CHECK_EQ(hex_of(recorder.payloads[i]), hex_of(tones[i]));  // 第 i 包去掉了头
  }
  CHECK_EQ(depacketizer.pcm_headers_stripped, 10);
  CHECK_EQ(depacketizer.pcm_without_header, 0);
  CHECK_EQ(recorder.count_note("12 字节头"), 1);  // 规则只记一次
  const int headers = recorder.count_prefix("PCM 头");
  CHECK_EQ(headers, 3);  // 前 3 包
  CHECK_TRUE(depacketizer.conclusion.find("去掉 12 字节头") != std::string::npos);
  CHECK_EQ(depacketizer.pcm_byte_order(), PcmByteOrder::LITTLE);
}

HICAR7_TEST(audio_pcm_payload_is_kept_when_the_length_field_does_not_match) {
  Bytes bytes;
  for (int i = 0; i < 5; ++i) {
    const Bytes data = pcm(i * 256, 256);
    Bytes payload = pcm_header(0, static_cast<int>(data.size()) + 4);
    payload.insert(payload.end(), data.begin(), data.end());
    const Bytes framed = frame_of(FrameKind::LENGTH32, rtp(i, payload));
    bytes.insert(bytes.end(), framed.begin(), framed.end());
  }
  AesCtr cipher(key());
  Recorder recorder;
  const AudioStreamInfo stream = stream_of();
  AudioDepacketizer depacketizer(cipher, stream, recorder);
  feed_in_pieces(depacketizer, bytes);
  CHECK_EQ(recorder.payloads[0].size(), std::size_t{1036});  // 长度对不上就原样放
  CHECK_EQ(depacketizer.pcm_headers_stripped, 0);
  CHECK_EQ(depacketizer.pcm_without_header, 5);
  CHECK_EQ(recorder.count_note("12 字节头"), 0);
}

HICAR7_TEST(audio_pcm_trailer_after_declared_data_is_dropped) {
  Bytes bytes;
  for (int i = 0; i < 6; ++i) {
    const Bytes data = pcm(i * 256, 256);
    Bytes payload = pcm_header(i, static_cast<int>(data.size()));
    payload.insert(payload.end(), data.begin(), data.end());
    payload.insert(payload.end(), {1, 2, 3, 4});
    const Bytes framed = frame_of(FrameKind::LENGTH32, rtp(i, payload));
    bytes.insert(bytes.end(), framed.begin(), framed.end());
  }
  AesCtr cipher(key());
  Recorder recorder;
  const AudioStreamInfo stream = stream_of();
  AudioDepacketizer depacketizer(cipher, stream, recorder);
  feed_in_pieces(depacketizer, bytes);
  CHECK_TRUE(!recorder.payloads.empty());
  for (const Bytes& payload : recorder.payloads) CHECK_EQ(payload.size(), std::size_t{1024});
  CHECK_EQ(depacketizer.pcm_without_header, 0);
  CHECK_EQ(recorder.count_note("包尾比头里声明的多"), 1);  // 尾巴只提示一次
}

namespace {

// 带包尾路号的 PCM 载荷（全部合成值）。
Bytes marked_pcm(int index, int trailer_bus) {
  const Bytes data = pcm(index * 256, 256);
  Bytes header(PayloadHeader::SIZE, 0);
  header[1] = static_cast<std::uint8_t>(index % 4 == 0 ? 1 : 2);
  header[2] = 1;
  header[3] = 1;
  header[5] = static_cast<std::uint8_t>(index % 4);
  header[10] = static_cast<std::uint8_t>((data.size() >> 8) & 0xFF);
  header[11] = static_cast<std::uint8_t>(data.size() & 0xFF);
  Bytes out = header;
  out.insert(out.end(), data.begin(), data.end());
  for (std::size_t i = 0; i < PayloadHeader::TRAILER_BUS_BYTES; ++i) {
    out.push_back(static_cast<std::uint8_t>((static_cast<std::uint32_t>(trailer_bus) >> (8 * i)) & 0xFF));
  }
  return out;
}

} // namespace

HICAR7_TEST(audio_trailer_bus_rules) {
  const Bytes payload = marked_pcm(0, 0x0102);
  CHECK_EQ(PayloadHeader::trailer_bus(payload.data(), 0, payload.size()), std::int64_t{0x0102});  // 小端
  Bytes shifted = {7, 7};
  shifted.insert(shifted.end(), payload.begin(), payload.end());
  CHECK_EQ(PayloadHeader::trailer_bus(shifted.data(), 2, payload.size()), std::int64_t{0x0102});
  Bytes wrong_length = payload;
  wrong_length[11] = 0x10;
  CHECK_EQ(PayloadHeader::trailer_bus(wrong_length.data(), 0, wrong_length.size()),
           std::int64_t{0x0102});  // 头里声明的长度不作数
  Bytes unmarked = payload;
  unmarked[3] = 0;
  CHECK_EQ(PayloadHeader::trailer_bus(unmarked.data(), 0, unmarked.size()), std::int64_t{-1});
  Bytes other_mark = payload;
  other_mark[2] = 2;
  CHECK_EQ(PayloadHeader::trailer_bus(other_mark.data(), 0, other_mark.size()), std::int64_t{-1});
  Bytes not_header = payload;
  not_header[0] = 5;
  CHECK_EQ(PayloadHeader::trailer_bus(not_header.data(), 0, not_header.size()), std::int64_t{-1});
  Bytes no_position = payload;
  no_position[1] = 0;
  CHECK_EQ(PayloadHeader::trailer_bus(no_position.data(), 0, no_position.size()), std::int64_t{-1});
  CHECK_EQ(PayloadHeader::trailer_bus(payload.data(), 0, PayloadHeader::SIZE + 3), std::int64_t{-1});
  CHECK_EQ(PayloadHeader::trailer_bus(payload.data(), 0, PayloadHeader::SIZE + 4), std::int64_t{0});
}

HICAR7_TEST(audio_trailer_bus_decides_the_lane_and_the_bus) {
  const std::int64_t plain = 0x000103EB;
  const std::int64_t flagged = 0x000143EB;
  struct Row {
    std::int64_t ssrc;
    int sequence;
    int bus;
  };
  const Row order[] = {{plain, 2540, 8},  {plain, 2541, 8},  {plain, 2542, 8},  {plain, 2543, 8},
                       {flagged, 0, 0},   {flagged, 1, 0},   {flagged, 2544, 8}, {flagged, 2545, 8},
                       {flagged, 2, 0},   {flagged, 3, 0},   {plain, 2546, 8},  {flagged, 2547, 8}};
  Bytes bytes;
  for (int i = 0; i < 12; ++i) {
    const Bytes framed =
        frame_of(FrameKind::LENGTH32, rtp(order[i].sequence, marked_pcm(i, order[i].bus), order[i].ssrc));
    bytes.insert(bytes.end(), framed.begin(), framed.end());
  }
  AesCtr cipher(key());
  Recorder recorder;
  const AudioStreamInfo stream = stream_of();
  AudioDepacketizer depacketizer(cipher, stream, recorder);
  feed_in_pieces(depacketizer, bytes);
  CHECK_TRUE(recorder.has_framing);
  CHECK_EQ(recorder.sequences.size(), std::size_t{12});
  for (int i = 0; i < 12 && i < static_cast<int>(recorder.sequences.size()); ++i) {
    CHECK_EQ(recorder.sequences[static_cast<std::size_t>(i)], order[i].sequence);
  }
  for (int i = 0; i < 12 && i < static_cast<int>(recorder.lanes.size()); ++i) {
    CHECK_EQ(recorder.lanes[static_cast<std::size_t>(i)], 1000 + order[i].bus);
  }
  for (int i = 0; i < 12 && i < static_cast<int>(recorder.buses.size()); ++i) {
    CHECK_EQ(recorder.buses[static_cast<std::size_t>(i)], order[i].bus);  // 路号按包尾，不按 SSRC
  }
  CHECK_EQ(depacketizer.sequence_gaps, 0);  // 两路交替不算跳变
  for (const Bytes& payload : recorder.payloads) CHECK_EQ(payload.size(), std::size_t{1024});
  CHECK_EQ(depacketizer.trailer_bus_packets, 12);
  CHECK_EQ(depacketizer.pcm_headers_stripped, 0);
  CHECK_TRUE(depacketizer.streams().find("第 8 路 8 包") != std::string::npos);
  CHECK_TRUE(depacketizer.streams().find("第 0 路 4 包") != std::string::npos);
  CHECK_EQ(recorder.count_note("末尾 4 字节是这一路的路号"), 1);  // 规则只提示一次
  CHECK_EQ(recorder.count_prefix("出现一路："), 2);
  const std::string expected = "出现一路：第 8 路（包尾路号 8；SSRC " + std::to_string(plain) +
                               "，SSRC 里是第 3 路）";
  CHECK_TRUE(recorder.any_note(expected));
  CHECK_EQ(recorder.count_note("SSRC 的路号变了"), 0);  // 低 12 位没变
}

HICAR7_TEST(audio_same_trailer_bus_with_another_ssrc_is_the_same_lane) {
  const std::int64_t ssrcs[] = {0x000103EB, 0x000103EB, 0x000103EB, 0x000103EB,
                                0x00100408, 0x00100408, 0x000103EB, 0x00100408};
  Bytes bytes;
  for (int i = 0; i < 8; ++i) {
    const Bytes framed = frame_of(FrameKind::LENGTH32, rtp(100 + i, marked_pcm(i, 8), ssrcs[i]));
    bytes.insert(bytes.end(), framed.begin(), framed.end());
  }
  AesCtr cipher(key());
  Recorder recorder;
  const AudioStreamInfo stream = stream_of();
  AudioDepacketizer depacketizer(cipher, stream, recorder);
  feed_in_pieces(depacketizer, bytes);
  CHECK_TRUE(recorder.has_framing);
  CHECK_EQ(recorder.lanes.size(), std::size_t{8});
  for (std::int64_t lane : recorder.lanes) CHECK_EQ(lane, std::int64_t{1008});
  CHECK_EQ(depacketizer.sequence_gaps, 0);
  CHECK_EQ(recorder.count_note("第 8 路里 SSRC 的路号变了：第 3 路 → 第 32 路"), 1);
}

HICAR7_TEST(audio_trailer_bus_packet_ignores_the_declared_length) {
  Bytes bytes;
  for (int i = 0; i < 6; ++i) {
    Bytes payload = marked_pcm(i, 0);
    payload[10] = 0;
    payload[11] = 0x40;
    const Bytes framed = frame_of(FrameKind::LENGTH32, rtp(i, payload));
    bytes.insert(bytes.end(), framed.begin(), framed.end());
  }
  AesCtr cipher(key());
  Recorder recorder;
  const AudioStreamInfo stream = stream_of();
  AudioDepacketizer depacketizer(cipher, stream, recorder);
  feed_in_pieces(depacketizer, bytes);
  CHECK_TRUE(recorder.has_framing);
  for (const Bytes& payload : recorder.payloads) CHECK_EQ(payload.size(), std::size_t{1024});
  CHECK_EQ(recorder.count_note("头里声明 64 字节、实际数据 1024 字节"), 1);
}

HICAR7_TEST(audio_pcm_header_is_sampled_every_five_hundred_packets) {
  Bytes bytes;
  for (int i = 0; i < 1001; ++i) {
    const Bytes data = pcm(i * 256, 256);
    const int length = i == 700 ? static_cast<int>(data.size()) + 2 : static_cast<int>(data.size());
    Bytes payload = pcm_header(i, length);
    payload.insert(payload.end(), data.begin(), data.end());
    const Bytes framed = frame_of(FrameKind::LENGTH16, rtp(i, payload));
    bytes.insert(bytes.end(), framed.begin(), framed.end());
  }
  AesCtr cipher(key());
  Recorder recorder;
  const AudioStreamInfo stream = stream_of();
  AudioDepacketizer depacketizer(cipher, stream, recorder);
  depacketizer.feed(bytes.data(), bytes.size(), 0, bytes.size());
  std::vector<int> sampled;
  for (const std::string& note : recorder.notes) {
    if (note.rfind("PCM 头", 0) != 0) continue;
    const std::size_t at = note.find("第 ");
    const std::size_t end = note.find(" 包", at);
    if (at == std::string::npos || end == std::string::npos) continue;
    sampled.push_back(std::stoi(note.substr(at + 3, end - at - 3)));
  }
  const std::vector<int> expected = {1, 2, 3, 500, 1000};
  CHECK_EQ(sampled.size(), expected.size());
  for (std::size_t i = 0; i < expected.size() && i < sampled.size(); ++i) {
    CHECK_EQ(sampled[i], expected[i]);
  }
  CHECK_EQ(depacketizer.pcm_headers_stripped, 1000);
  CHECK_EQ(depacketizer.pcm_without_header, 1);
  CHECK_EQ(recorder.count_note("对不上 12 字节头"), 1);
}

HICAR7_TEST(audio_rtp_parser_follows_rfc3550) {
  RtpView view;
  // CSRC 1 个、扩展头 1 个字、填充 2 字节（共 28 字节）。
  const Bytes packet = {0xB1, static_cast<std::uint8_t>(0x80 | 96), 0,   5,   0,   0,   0,   9,
                        0x11, 0x22, 0x33, 0x44, 1,   2,   3,   4,   0x10, 0,   0,   1,
                        9,    9,    9,    9,    0x55, 0x66, 0,  2};
  CHECK_EQ(view.parse(packet.data(), 0, packet.size()), true);
  CHECK_EQ(view.is_rtcp, false);
  CHECK_EQ(view.marker, true);
  CHECK_EQ(view.payload_type, 96);
  CHECK_EQ(view.sequence, 5);
  CHECK_EQ(view.timestamp, std::int64_t{9});
  CHECK_EQ(view.payload_start, std::size_t{24});
  CHECK_EQ(view.payload_end, std::size_t{26});
  CHECK_EQ(view.describe_header(), std::string("CC=1，X=1（扩展长度字段=1，按 32 位字计），P=1"));
  CHECK_EQ(view.parse(packet.data(), 0, 20), false);  // 扩展头被截断
  const Bytes rtcp = rtcp_sender_report();
  CHECK_EQ(view.parse(rtcp.data(), 0, rtcp.size()), true);
  CHECK_EQ(view.is_rtcp, true);
  const Bytes version_one = {0x40, 96, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1};
  CHECK_EQ(view.parse(version_one.data(), 0, version_one.size()), false);  // 版本 1
}

HICAR7_TEST(audio_pcm_probe_separates_audio_from_noise) {
  const Bytes tone = pcm(0);
  CHECK_EQ(PcmProbe::looks_like_pcm(tone.data(), 0, tone.size(), 2), true);
  const Bytes loud = pcm(0, 1024, false, 30000.0);
  CHECK_EQ(PcmProbe::looks_like_pcm(loud.data(), 0, loud.size(), 2), true);
  const Bytes silence(4096, 0);
  CHECK_EQ(PcmProbe::looks_like_pcm(silence.data(), 0, silence.size(), 2), true);
  std::mt19937 rng(1);
  std::uniform_int_distribution<int> byte(0, 255);
  Bytes noise(4096);
  for (auto& value : noise) value = static_cast<std::uint8_t>(byte(rng));
  CHECK_EQ(PcmProbe::looks_like_pcm(noise.data(), 0, noise.size(), 2), false);
  CHECK_EQ(PcmProbe::looks_like_pcm(noise.data(), 0, 100, 2), true);  // 太短不判断
}

// ══════════════════════════════ 焦点消息与路由 ══════════════════════════════

namespace {

PhoneAudioFocus parse_focus(int type, const std::string& text) {
  const Bytes data(text.begin(), text.end());
  return PhoneAudioFocus::parse(type, data);
}

} // namespace

HICAR7_TEST(audio_focus_legacy_requests_carry_the_focus_type_and_usage) {
  for (int type = 1; type <= 4; ++type) {
    const PhoneAudioFocus message = parse_focus(type, "1");
    CHECK_TRUE(message.action() == PhoneAudioFocus::Action::REQUEST);
    CHECK_EQ(message.focus_type().value_or(-1), type);
    CHECK_EQ(message.usage().value_or(-1), 1);
    CHECK_TRUE(message.route().has_value() && *message.route() == AudioRoute::MEDIA);
    CHECK_EQ(message.split(), false);
    CHECK_EQ(message.problem().has_value(), false);
  }
  const PhoneAudioFocus abandon = parse_focus(5, "12");
  CHECK_TRUE(abandon.action() == PhoneAudioFocus::Action::ABANDON);
  CHECK_EQ(abandon.focus_type().has_value(), false);
  CHECK_TRUE(abandon.route().has_value() && *abandon.route() == AudioRoute::NAVIGATION);
}

HICAR7_TEST(audio_focus_legacy_data_that_is_not_a_decimal_usage_is_kept_as_unknown) {
  const char* bad[] = {"", "x", "-1", "12345", "1 "};
  for (const char* text : bad) {
    const PhoneAudioFocus message = parse_focus(1, text);
    CHECK_TRUE(message.action() == PhoneAudioFocus::Action::REQUEST);
    CHECK_EQ(message.usage().has_value(), false);
    CHECK_TRUE(message.problem().has_value());
  }
  // 原始字节进日志只露前 16 个（40 个 0x41 → 「41」×16 再省略号）。
  const Bytes long_data(40, 0x41);
  const PhoneAudioFocus long_message = PhoneAudioFocus::parse(1, long_data);
  std::string expected_head;
  for (int i = 0; i < 16; ++i) expected_head += "41";
  CHECK_TRUE(long_message.to_string().find("40 字节：" + expected_head + "…") != std::string::npos);
}

HICAR7_TEST(audio_focus_split_messages_are_json) {
  const PhoneAudioFocus start = parse_focus(14, "{\"contentType\":1,\"focusType\":3,\"usage\":12}");
  CHECK_TRUE(start.action() == PhoneAudioFocus::Action::REQUEST);
  CHECK_EQ(start.split(), true);
  CHECK_EQ(start.focus_type().value_or(-1), 3);
  CHECK_EQ(start.usage().value_or(-1), 12);
  CHECK_EQ(start.content_type().value_or(-1), 1);
  CHECK_TRUE(start.route().has_value() && *start.route() == AudioRoute::NAVIGATION);
  CHECK_TRUE(start.to_string().find("压低别人") != std::string::npos);
  CHECK_TRUE(start.to_string().find("导航") != std::string::npos);

  const PhoneAudioFocus end = parse_focus(16, "{\"focusType\":\"5\",\"usage\":\"12\"}");
  CHECK_TRUE(end.action() == PhoneAudioFocus::Action::ABANDON);  // 数字写成字符串也认
  CHECK_EQ(end.usage().value_or(-1), 12);
  CHECK_EQ(end.content_type().has_value(), false);

  const PhoneAudioFocus odd = parse_focus(14, "{\"focusType\":9,\"usage\":12}");
  CHECK_TRUE(odd.action() == PhoneAudioFocus::Action::OTHER);
  CHECK_EQ(odd.usage().value_or(-1), 12);
  CHECK_TRUE(odd.problem().has_value());

  const char* bad[] = {"not json", "[1,2]", "{\"focusType\":3}", "{\"focusType\":3,\"usage\":true}"};
  for (const char* text : bad) {
    const PhoneAudioFocus message = parse_focus(14, text);
    CHECK_TRUE(message.action() == PhoneAudioFocus::Action::OTHER);
    CHECK_EQ(message.split(), true);
    CHECK_TRUE(message.problem().has_value());
  }
}

HICAR7_TEST(audio_focus_policy_abandon_all_and_others) {
  CHECK_EQ(parse_focus(15, "{\"multiPolicy\":\"8:1\"}").multi_policy(), true);
  CHECK_EQ(parse_focus(15, "{\"multiPolicy\":{\"a\":1}}").multi_policy(), true);
  CHECK_EQ(parse_focus(15, "{\"multiPolicy\":\"\"}").multi_policy(), false);
  CHECK_EQ(parse_focus(15, "{\"multiPolicy\":null}").multi_policy(), false);
  CHECK_EQ(parse_focus(15, "{}").multi_policy(), false);
  CHECK_TRUE(parse_focus(15, "{}").action() == PhoneAudioFocus::Action::POLICY);
  CHECK_TRUE(parse_focus(15, "oops").action() == PhoneAudioFocus::Action::OTHER);
  CHECK_TRUE(PhoneAudioFocus::parse(57, Bytes()).action() == PhoneAudioFocus::Action::ABANDON_ALL);
  const int types[] = {0, 6, 11, 12, 13, -1, 1000};
  for (int type : types) {
    const Bytes one = {1};
    CHECK_TRUE(PhoneAudioFocus::parse(type, one).action() == PhoneAudioFocus::Action::OTHER);
  }
}

HICAR7_TEST(audio_usages_map_to_routes) {
  CHECK_EQ(hicar7::dmsdp::audio::route_of_usage(1).value_or(AudioRoute::CALL), AudioRoute::MEDIA);
  CHECK_EQ(hicar7::dmsdp::audio::route_of_usage(14).value_or(AudioRoute::CALL), AudioRoute::MEDIA);
  CHECK_EQ(hicar7::dmsdp::audio::route_of_usage(12).value_or(AudioRoute::CALL),
           AudioRoute::NAVIGATION);
  CHECK_EQ(hicar7::dmsdp::audio::route_of_usage(2).value_or(AudioRoute::MEDIA), AudioRoute::CALL);
  CHECK_EQ(hicar7::dmsdp::audio::route_of_usage(3).value_or(AudioRoute::MEDIA), AudioRoute::CALL);
  CHECK_EQ(hicar7::dmsdp::audio::route_of_usage(6).value_or(AudioRoute::MEDIA), AudioRoute::RINGTONE);
  const int voice[] = {4, 5, 7, 10, 11, 13, 16, 17, 18};
  for (int usage : voice) {
    CHECK_EQ(hicar7::dmsdp::audio::route_of_usage(usage).value_or(AudioRoute::MEDIA), AudioRoute::VOICE);
  }
  const int unknown[] = {0, 15, 19, -1, 1000};
  for (int usage : unknown) {
    CHECK_EQ(hicar7::dmsdp::audio::route_of_usage(usage).has_value(), false);
  }
}

HICAR7_TEST(audio_ssrc_carries_usage_high_and_bus_low) {
  CHECK_EQ(AudioBus::of(1000), 0);
  CHECK_EQ(AudioBus::of(1008), 8);
  CHECK_EQ(AudioBus::of(1063), 63);
  CHECK_EQ(AudioBus::usage_of(1008), 0);
  CHECK_EQ(AudioBus::usage_of(0x000203EA), 2);
  CHECK_EQ(AudioBus::of(0x000203EA), 2);
  CHECK_EQ(AudioBus::usage_of(0x000603E8), 6);
  CHECK_EQ(AudioBus::of(0x000603E8), 0);
  CHECK_EQ(AudioBus::of(0x000103F0), 8);
  CHECK_EQ(AudioBus::usage_of(0xFFFFFFFF), 0xFFFF);
  const std::int64_t unknown[] = {999, 1064, 0x11223344, 0, 0xFFFFFFFF};
  for (std::int64_t ssrc : unknown) CHECK_EQ(AudioBus::of(ssrc), AudioBus::UNKNOWN);
  // 第 12～15 位是附加标志，不属于路号。
  CHECK_EQ(AudioBus::of(0x000043EB), 3);
  CHECK_EQ(AudioBus::of(0x000143EB), 3);
  CHECK_EQ(AudioBus::usage_of(0x000043EB), 0);
}

HICAR7_TEST(audio_lane_is_the_source_key_or_the_trailer_bus) {
  CHECK_EQ(AudioBus::lane(0x000003EB, -1), std::int64_t{1003});
  CHECK_EQ(AudioBus::lane(0x000143EB, -1), std::int64_t{1003});
  CHECK_EQ(AudioBus::lane(0x000143EB, 8), std::int64_t{1008});
  CHECK_EQ(AudioBus::lane(1003, 8), AudioBus::lane(1032, 8));
  CHECK_TRUE(AudioBus::lane(1003, 8) != AudioBus::lane(1003, 0));
  CHECK_EQ(AudioBus::lane(1008, -1), AudioBus::lane(1003, 8));
  CHECK_EQ(AudioBus::lane(1003, 0xFFFFFFFF), std::int64_t{999});
  CHECK_EQ(AudioBus::lane(0x000103E8, -1), AudioBus::lane(0x000103E8, 4096));
  CHECK_EQ(AudioBus::of_lane(AudioBus::lane(0x000103E8, 4096)), AudioBus::SPLIT);
  CHECK_EQ(AudioBus::of_lane(1008), 8);
  CHECK_EQ(AudioBus::of_lane(1000), 0);
  const std::int64_t unknown[] = {999, 1064, 0, 0xFFFFFFFF};
  for (std::int64_t lane : unknown) CHECK_EQ(AudioBus::of_lane(lane), AudioBus::UNKNOWN);
  CHECK_EQ(AudioBus::lane_label(AudioBus::lane(0x000143EB, -1)), std::string("第 3 路"));
  CHECK_EQ(AudioBus::lane_label(AudioBus::lane(1003, 8)), std::string("第 8 路"));
  CHECK_EQ(AudioBus::lane_label(999), std::string("源 999"));
  CHECK_EQ(AudioBus::lane_label(AudioBus::lane(0x11223344, -1)), std::string("源 836"));
}

HICAR7_TEST(audio_call_and_voice_states_are_parsed) {
  const auto parse = [](int type, const std::string& text) {
    const Bytes data(text.begin(), text.end());
    return PhoneStateMessages::parse(type, data);
  };
  CHECK_EQ(parse(504, "{\"callState\":1}").value_or(-1), 1);
  CHECK_EQ(parse(504, "{\"callState\":\"2\"}").value_or(-1), 2);  // 数字写成字符串也认
  CHECK_EQ(parse(504, "{\"callState\":0,\"other\":true}").value_or(-1), 0);
  CHECK_EQ(parse(505, "{\"voiceState\":1}").value_or(-1), 1);
  const char* bad[] = {"", "x", "[]", "{}", "{\"voiceState\":1}", "{\"callState\":true}",
                       "{\"callState\":\"a\"}"};
  for (const char* text : bad) CHECK_EQ(parse(504, text).has_value(), false);
  CHECK_EQ(parse(504, "{\"callState\":-1}").value_or(0), -1);  // 整数照样交出
  CHECK_EQ(phone_call_phase_of(-1).has_value(), false);
  CHECK_EQ(parse(505, "{\"callState\":1}").has_value(), false);  // 505 只看 voiceState
  CHECK_EQ(phone_call_phase_of(1).value_or(PhoneCallPhase::IDLE), PhoneCallPhase::RINGING);
  CHECK_EQ(phone_call_phase_of(2).value_or(PhoneCallPhase::IDLE), PhoneCallPhase::ACTIVE);
  CHECK_EQ(phone_call_phase_of(0).value_or(PhoneCallPhase::RINGING), PhoneCallPhase::IDLE);
  CHECK_EQ(phone_call_phase_of(7).has_value(), false);
  CHECK_EQ(PhoneStateMessages::accepts(1, 504), true);
  CHECK_EQ(PhoneStateMessages::accepts(4, 505), true);
  CHECK_EQ(PhoneStateMessages::accepts(3, 504), false);
  CHECK_EQ(PhoneStateMessages::accepts(1, 17), false);
  CHECK_EQ(PhoneStateMessages::accepts(4, 1), false);
}

HICAR7_TEST(audio_router_follows_the_split_rules) {
  AudioRouter router(/*multi_bus=*/true);
  CHECK_TRUE(router.route(0, 0) == AudioRoute::MEDIA);  // 还没看出分流：全部当媒体
  CHECK_TRUE(router.route(8, 0) == AudioRoute::MEDIA);

  const PhoneAudioFocus split = parse_focus(14, "{\"focusType\":3,\"usage\":12}");
  const std::optional<std::string> note = router.on_focus(split);
  CHECK_TRUE(note.has_value() && note->find("看出手机在分流") != std::string::npos);
  CHECK_EQ(router.splitting(), true);
  CHECK_TRUE(router.route(8, 0) == AudioRoute::MEDIA);
  CHECK_TRUE(router.route(0, 0) == AudioRoute::NAVIGATION);  // 第 0 路跟分流消息的用途走
  CHECK_TRUE(router.route(3, 0) == AudioRoute::MEDIA);       // 没见过的路号当媒体
  // SSRC 带用途时先看用途
  CHECK_TRUE(router.route(0, 2) == AudioRoute::CALL);
  CHECK_TRUE(router.route(0, 6) == AudioRoute::RINGTONE);
  CHECK_TRUE(router.route(0, 12) == AudioRoute::NAVIGATION);
  // 媒体用途不改第 0 路的去向：它还跟着分流消息走（音乐那一路在第 8 路，一直是媒体）
  CHECK_TRUE(router.route(8, 1) == AudioRoute::MEDIA);
  CHECK_TRUE(router.route(0, 1) == AudioRoute::NAVIGATION);
  // 放弃焦点的消息不改第 0 路的去向
  const PhoneAudioFocus abandon = parse_focus(16, "{\"focusType\":5,\"usage\":12}");
  (void)router.on_focus(abandon);
  CHECK_TRUE(router.route(0, 0) == AudioRoute::NAVIGATION);

  AudioRouter quiet(/*multi_bus=*/false);
  CHECK_TRUE(quiet.route(0, 2) == AudioRoute::CALL);      // 通话用途与多总线无关
  CHECK_TRUE(quiet.route(0, 0) == AudioRoute::MEDIA);
  CHECK_EQ(quiet.on_focus(split).has_value(), false);     // 没声明多总线：不看分流消息
  CHECK_EQ(quiet.on_bus(8).has_value(), false);

  AudioRouter by_bus(/*multi_bus=*/true);
  CHECK_EQ(by_bus.splitting(), false);
  const std::optional<std::string> bus_note = by_bus.on_bus(AudioBus::MUSIC);
  CHECK_TRUE(bus_note.has_value() && bus_note->find("看出手机在分流") != std::string::npos);
  CHECK_EQ(by_bus.splitting(), true);
  CHECK_EQ(by_bus.on_bus(AudioBus::MUSIC).has_value(), false);  // 只报一次
}

HICAR7_TEST(audio_sink_receives_packets_through_the_adapter) {
  // AudioSink 是"帧交给谁放"的端口；SinkOutput 把拆包器的出口接到它。
  class CountingSink : public hicar7::dmsdp::audio::AudioSink {
  public:
    void on_audio_packet(const AudioPacket& packet) override {
      ++packets;
      last_sequence = packet.sequence;
      last_bytes = packet.length;
    }
    int packets = 0;
    int last_sequence = 0;
    std::size_t last_bytes = 0;
  };
  CountingSink sink;
  hicar7::dmsdp::audio::SinkOutput output(sink);
  Bytes bytes;
  std::vector<Bytes> payloads;
  pcm_stream(FrameKind::LENGTH32, false, 4, bytes, payloads);
  AesCtr cipher(key());
  const AudioStreamInfo stream = stream_of();
  AudioDepacketizer depacketizer(cipher, stream, output);
  feed_in_pieces(depacketizer, bytes);
  CHECK_EQ(sink.packets, 4);
  CHECK_EQ(sink.last_sequence, 103);
  CHECK_EQ(sink.last_bytes, payloads[3].size());
}
