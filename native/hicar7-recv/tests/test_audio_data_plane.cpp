// SPDX-License-Identifier: GPL-3.0-only
// 音频数据面的测试：**字节有没有被正确转交给拆包器**（假 sink + 真拆包器）。
// 不断言"解出了音频包"——那需要构造合法的 RTP 流（拆包器自己的 44 个用例已覆盖），
// 这里只钉住适配器的职责：转发、计数、结束时不炸。
#include "dmsdp/audio/audio_data_plane.h"

#include "check.h"
#include "common/aes_ctr.h"
#include "common/bytes.h"
#include "dmsdp/audio/audio_types.h"

#include <string>
#include <vector>

using hicar7::common::AesCtr;
using hicar7::common::Bytes;
using hicar7::dmsdp::audio::AudioCodec;
using hicar7::dmsdp::audio::AudioDepacketizerPlane;
using hicar7::dmsdp::audio::AudioSink;
using hicar7::dmsdp::audio::AudioStreamInfo;
using hicar7::dmsdp::audio::AudioTransport;

namespace {

struct FakeSink : public AudioSink {
  int packets = 0;
  void on_audio_packet(const hicar7::dmsdp::audio::AudioPacket&) override { packets += 1; }
  std::string describe() const override { return "FakeSink"; }
};

AudioStreamInfo make_stream(const std::string& session_id = "42") {
  AudioStreamInfo info;
  info.data_session_id = session_id;
  info.sample_rate = 48000;
  info.channels = 2;
  info.bits_per_sample = 16;
  info.codec = AudioCodec::PCM;
  info.transport = AudioTransport::TCP;
  return info;
}

Bytes make_bytes(std::size_t size) {
  Bytes out(size);
  for (std::size_t i = 0; i < size; ++i) out[i] = static_cast<std::uint8_t>(i & 0xFF);
  return out;
}

} // namespace

HICAR7_TEST(audio_data_plane_forwards_bytes_to_the_depacketizer) {
  const Bytes key(16, 0x11);
  AesCtr cipher(key);
  FakeSink sink;
  AudioDepacketizerPlane plane(cipher, make_stream(), sink);

  CHECK_EQ(plane.depacketizer().bytes, std::int64_t{0});
  const Bytes first = make_bytes(100);
  plane.feed(first.data(), first.size(), 0, first.size());
  CHECK_EQ(plane.depacketizer().bytes, std::int64_t{100});

  const Bytes second = make_bytes(50);
  plane.feed(second.data(), second.size(), 0, second.size());
  CHECK_EQ(plane.depacketizer().bytes, std::int64_t{150});
  CHECK_EQ(plane.conclusion().empty(), false);
}

HICAR7_TEST(audio_data_plane_finish_settles_without_crashing) {
  const Bytes key(16, 0x22);
  AesCtr cipher(key);
  FakeSink sink;
  AudioDepacketizerPlane plane(cipher, make_stream("7"), sink);

  /* 只喂半截数据就结束：拆包器应当按已有数据下结论，而不是抛异常 */
  const Bytes partial = make_bytes(40);
  plane.feed(partial.data(), partial.size(), 0, partial.size());
  plane.finish();
  CHECK_EQ(plane.depacketizer().bytes, std::int64_t{40});
  CHECK_TRUE(!plane.conclusion().empty());
  CHECK_EQ(sink.packets, 0);   // 没解出音频包（随机字节不是合法 RTP）
}

HICAR7_TEST(audio_data_plane_ignores_empty_feed) {
  const Bytes key(16, 0x33);
  AesCtr cipher(key);
  FakeSink sink;
  AudioDepacketizerPlane plane(cipher, make_stream(), sink);
  plane.feed(nullptr, 0, 0, 0);
  CHECK_EQ(plane.depacketizer().bytes, std::int64_t{0});
  CHECK_EQ(sink.packets, 0);
}

/* 整链：会话 feed → AudioDataPlane → AudioDepacketizer（用的是 make_audio_plane 工厂） */
HICAR7_TEST(audio_session_feeds_the_injected_data_plane) {
  const Bytes key(16, 0x44);
  AesCtr cipher(key);
  FakeSink sink;
  hicar7::dmsdp::audio::AudioSession session{hicar7::dmsdp::audio::AudioSessionConfig{}};
  session.set_data_plane(
      hicar7::dmsdp::audio::make_audio_plane(cipher, make_stream(), sink));

  const Bytes payload = make_bytes(128);
  session.feed(payload.data(), payload.size(), 0, payload.size());
  CHECK_EQ(session.bytes_received(), std::int64_t{128});

  /* 数据面确实是那个适配器，而且字节已经进了拆包器 */
  auto* plane = dynamic_cast<AudioDepacketizerPlane*>(session.data_plane());
  CHECK_TRUE(plane != nullptr);
  if (plane != nullptr) {
    CHECK_EQ(plane->depacketizer().bytes, std::int64_t{128});
    CHECK_EQ(plane->depacketizer().packets, std::int64_t{0});   // 随机字节不是合法 RTP
  }
}
