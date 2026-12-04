// SPDX-License-Identifier: GPL-3.0-only
// ALSA 播放层的离线测试：**假函数表**驱动（无声卡、无 libasound）。
// 覆盖：设备打开参数、写入帧数、**大端样本交换**、压缩编码如实计入、欠载恢复、
//       采样率变化重开设备、析构 drain+close、库/符号缺失的可定位错误。
#include "media/alsa_audio_sink.h"

#include "check.h"
#include "common/bytes.h"
#include "dmsdp/audio/audio_types.h"
#include "media/alsa_api.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using hicar7::common::Bytes;
using hicar7::dmsdp::audio::AudioCodec;
using hicar7::dmsdp::audio::AudioPacket;
using hicar7::dmsdp::audio::AudioStreamInfo;
using hicar7::dmsdp::audio::PcmByteOrder;
using hicar7::media::AlsaApi;
using hicar7::media::AlsaAudioSink;
using hicar7::media::AlsaFunctionTable;
using hicar7::media::AlsaSinkConfig;

namespace {

struct FakeAlsa {
  std::vector<std::string> opens;
  int last_format = -1;
  int last_access = -1;
  unsigned last_channels = 0;
  unsigned last_rate = 0;
  unsigned last_latency = 0;
  std::vector<Bytes> writes;           // 每次 writei 的内容
  int recover_calls = 0;
  int drain_calls = 0;
  int close_calls = 0;
  int fail_writes = 0;                 // >0 时 writei 先返回这个负值
  int recover_result = 0;              // snd_pcm_recover 的返回值
  void* next_pcm = reinterpret_cast<void*>(0x1000);
};

FakeAlsa* g = nullptr;

int fake_open(void** pcm, const char* name, int stream, int mode) {
  (void)stream;
  (void)mode;
  if (g != nullptr) g->opens.push_back(name != nullptr ? name : "");
  *pcm = g != nullptr ? g->next_pcm : nullptr;
  return 0;
}
int fake_set_params(void*, int format, int access, unsigned channels, unsigned rate, int, unsigned latency) {
  if (g != nullptr) {
    g->last_format = format;
    g->last_access = access;
    g->last_channels = channels;
    g->last_rate = rate;
    g->last_latency = latency;
  }
  return 0;
}
long fake_writei(void*, const void* buffer, unsigned long frames) {
  if (g != nullptr) {
    if (g->fail_writes > 0) {
      g->fail_writes -= 1;
      return -32;                     // -EPIPE 之类
    }
    const std::uint8_t* bytes = static_cast<const std::uint8_t*>(buffer);
    g->writes.emplace_back(bytes, bytes + frames * g->last_channels * 2);
  }
  return static_cast<long>(frames);
}
int fake_drain(void*) {
  if (g != nullptr) g->drain_calls += 1;
  return 0;
}
int fake_close(void*) {
  if (g != nullptr) g->close_calls += 1;
  return 0;
}
int fake_recover(void*, int, int) {
  if (g != nullptr) g->recover_calls += 1;
  return g != nullptr ? g->recover_result : 0;
}
const char* fake_strerror(int code) { return code == 0 ? "success" : "fake alsa error"; }

AlsaFunctionTable make_table() {
  AlsaFunctionTable t;
  t.snd_pcm_open = &fake_open;
  t.snd_pcm_set_params = &fake_set_params;
  t.snd_pcm_writei = &fake_writei;
  t.snd_pcm_drain = &fake_drain;
  t.snd_pcm_close = &fake_close;
  t.snd_pcm_recover = &fake_recover;
  t.snd_strerror = &fake_strerror;
  return t;
}

struct Fixture {
  FakeAlsa state;
  AlsaApi api;
  AlsaSinkConfig config;

  Fixture() {
    g = &state;
    api.use_table(make_table(), "fake-libasound");
  }
  ~Fixture() { g = nullptr; }

  std::unique_ptr<AlsaAudioSink> make_sink() {
    return std::make_unique<AlsaAudioSink>(std::move(api), config);
  }
};

AudioStreamInfo make_stream(int rate, int channels, AudioCodec codec = AudioCodec::PCM, int bits = 16) {
  AudioStreamInfo info;
  info.data_session_id = "s1";
  info.sample_rate = rate;
  info.channels = channels;
  info.bits_per_sample = bits;
  info.codec = codec;
  return info;
}

Bytes make_pcm(std::size_t frames, int channels) {
  Bytes out(frames * static_cast<std::size_t>(channels) * 2);
  for (std::size_t i = 0; i < out.size(); i += 2) {
    out[i] = static_cast<std::uint8_t>(i & 0xFF);
    out[i + 1] = static_cast<std::uint8_t>((i >> 8) & 0xFF);
  }
  return out;
}

AudioPacket make_packet(const AudioStreamInfo& stream, const Bytes& payload, PcmByteOrder order,
                        AudioCodec codec = AudioCodec::PCM) {
  AudioPacket packet;
  packet.stream = &stream;
  packet.data = payload.data();
  packet.offset = 0;
  packet.length = payload.size();
  packet.byte_order = order;
  packet.codec = codec;
  return packet;
}

} // namespace

HICAR7_TEST(alsa_api_load_reports_missing_library_and_symbol) {
  AlsaApi api;
  std::string error;
  CHECK_TRUE(!api.load(&error, "libasound.so.999-nonexistent"));
  CHECK_TRUE(error.find("libasound.so.999-nonexistent") != std::string::npos);
  AlsaApi api2;
  std::string error2;
  CHECK_TRUE(!api2.load(&error2, "libc.so.6"));
  CHECK_TRUE(error2.find("snd_pcm_open") != std::string::npos);
}

HICAR7_TEST(alsa_sink_opens_with_expected_params_and_writes_frames) {
  Fixture fixture;
  auto sink = fixture.make_sink();
  const AudioStreamInfo stream = make_stream(48000, 2);
  const Bytes payload = make_pcm(1024, 2);
  sink->on_audio_packet(make_packet(stream, payload, PcmByteOrder::LITTLE));

  CHECK_TRUE(sink->device_open());
  CHECK_EQ(fixture.state.opens.size(), std::size_t{1});
  CHECK_EQ(fixture.state.opens[0], std::string("plughw:0,0"));
  CHECK_EQ(fixture.state.last_format, 2);            // SND_PCM_FORMAT_S16_LE
  CHECK_EQ(fixture.state.last_access, 3);            // SND_PCM_ACCESS_RW_INTERLEAVED
  CHECK_EQ(int(fixture.state.last_channels), 2);
  CHECK_EQ(int(fixture.state.last_rate), 48000);
  CHECK_TRUE(fixture.state.last_latency > 0);
  CHECK_EQ(sink->packets(), std::uint64_t{1});
  CHECK_EQ(sink->frames_written(), std::uint64_t{1024});
  CHECK_EQ(sink->bytes_written(), std::uint64_t{4096});
  CHECK_TRUE(sink->describe().find("48000Hz/2ch") != std::string::npos);
  CHECK_TRUE(sink->last_error().empty());
}

HICAR7_TEST(alsa_sink_swaps_big_endian_samples) {
  Fixture fixture;
  auto sink = fixture.make_sink();
  const AudioStreamInfo stream = make_stream(44100, 1);
  const Bytes payload = {0x11, 0x22, 0x33, 0x44};   // 大端：0x1122, 0x3344
  sink->on_audio_packet(make_packet(stream, payload, PcmByteOrder::BIG));

  CHECK_EQ(fixture.state.writes.size(), std::size_t{1});
  const Bytes& written = fixture.state.writes[0];
  CHECK_EQ(int(written[0]), 0x22);   // 交换后 0x2211
  CHECK_EQ(int(written[1]), 0x11);
  CHECK_EQ(int(written[2]), 0x44);
  CHECK_EQ(int(written[3]), 0x33);
}

HICAR7_TEST(alsa_sink_counts_unsupported_codecs_and_bad_formats) {
  Fixture fixture;
  auto sink = fixture.make_sink();
  const AudioStreamInfo aac = make_stream(48000, 2, AudioCodec::AAC);
  const Bytes payload = make_pcm(10, 2);
  sink->on_audio_packet(make_packet(aac, payload, PcmByteOrder::LITTLE, AudioCodec::AAC));
  CHECK_EQ(sink->unsupported(), std::uint64_t{1});
  CHECK_TRUE(sink->last_unsupported_reason().find("压缩编码") != std::string::npos);
  CHECK_TRUE(!sink->device_open());               // 没有为不支持的包开设备

  const AudioStreamInfo hd = make_stream(48000, 2, AudioCodec::PCM, 24);
  sink->on_audio_packet(make_packet(hd, payload, PcmByteOrder::LITTLE));
  CHECK_EQ(sink->unsupported(), std::uint64_t{2});
  CHECK_TRUE(sink->last_unsupported_reason().find("16 位") != std::string::npos);

  AudioStreamInfo bad = make_stream(0, 2);
  sink->on_audio_packet(make_packet(bad, payload, PcmByteOrder::LITTLE));
  CHECK_EQ(sink->unsupported(), std::uint64_t{3});
}

HICAR7_TEST(alsa_sink_recovers_from_underrun_and_keeps_going) {
  Fixture fixture;
  auto sink = fixture.make_sink();
  const AudioStreamInfo stream = make_stream(48000, 2);
  const Bytes payload = make_pcm(64, 2);

  fixture.state.fail_writes = 1;                 // 第一次 writei 失败
  fixture.state.recover_result = 0;              // recover 成功 → 重试应当成功
  sink->on_audio_packet(make_packet(stream, payload, PcmByteOrder::LITTLE));
  CHECK_EQ(fixture.state.recover_calls, 1);
  CHECK_EQ(sink->recoveries(), std::uint64_t{1});
  CHECK_EQ(sink->packets(), std::uint64_t{1});   // 恢复后写成功
  CHECK_EQ(sink->write_errors(), std::uint64_t{0});

  // recover 也失败 → 计入 write_errors，但**不崩**，后续包还能放
  fixture.state.fail_writes = 1;
  fixture.state.recover_result = -1;
  sink->on_audio_packet(make_packet(stream, payload, PcmByteOrder::LITTLE));
  CHECK_EQ(sink->write_errors(), std::uint64_t{1});
  CHECK_TRUE(sink->last_error().find("写音频失败") != std::string::npos);
  CHECK_EQ(sink->packets(), std::uint64_t{1});   // 这一包没计入成功

  fixture.state.recover_result = 0;
  sink->on_audio_packet(make_packet(stream, payload, PcmByteOrder::LITTLE));
  CHECK_EQ(sink->packets(), std::uint64_t{2});   // 继续能用
}

HICAR7_TEST(alsa_sink_reopens_on_rate_change_and_closes_on_destroy) {
  Fixture fixture;
  {
    auto sink = fixture.make_sink();
    const AudioStreamInfo first = make_stream(48000, 2);
    const Bytes payload = make_pcm(16, 2);
    sink->on_audio_packet(make_packet(first, payload, PcmByteOrder::LITTLE));
    CHECK_EQ(fixture.state.opens.size(), std::size_t{1});

    const AudioStreamInfo second = make_stream(16000, 1);   // 导航播报：变了
    sink->on_audio_packet(make_packet(second, payload, PcmByteOrder::LITTLE));
    CHECK_EQ(fixture.state.opens.size(), std::size_t{2});
    CHECK_EQ(fixture.state.drain_calls, 1);                 // 旧设备被 drain
    CHECK_EQ(fixture.state.close_calls, 1);
    CHECK_EQ(int(fixture.state.last_rate), 16000);
    CHECK_TRUE(sink->describe().find("16000Hz/1ch") != std::string::npos);
  }
  CHECK_EQ(fixture.state.drain_calls, 2);                   // 析构时再 drain 一次
  CHECK_EQ(fixture.state.close_calls, 2);
}

/* ── 每路增益 / 静音 / 焦点策略（M6 焦点落地） ── */

HICAR7_TEST(alsa_sink_applies_route_gain_to_samples) {
  Fixture fixture;
  auto sink = fixture.make_sink();
  const AudioStreamInfo stream = make_stream(48000, 1);
  /* 一个已知样本 0x4000 = 16384；增益 0.5 → 8192 = 0x2000 */
  const Bytes payload = {0x00, 0x40, 0x00, 0xC0};   // +16384, -16384
  sink->set_route_gain(hicar7::dmsdp::audio::AudioRoute::MEDIA, 0.5f);
  AudioPacket packet = make_packet(stream, payload, PcmByteOrder::LITTLE);
  packet.route = hicar7::dmsdp::audio::AudioRoute::MEDIA;
  sink->on_audio_packet(packet);

  CHECK_EQ(fixture.state.writes.size(), std::size_t{1});
  const Bytes& written = fixture.state.writes[0];
  CHECK_EQ(int(written[0]), 0x00);
  CHECK_EQ(int(written[1]), 0x20);   // 8192
  CHECK_EQ(int(written[2]), 0x00);
  CHECK_EQ(int(written[3]), 0xE0);   // -8192
  CHECK_EQ(sink->scaled_packets(), std::uint64_t{1});
  CHECK_EQ(sink->route_gain(hicar7::dmsdp::audio::AudioRoute::MEDIA), 0.5f);
  /* 其它路不受影响 */
  CHECK_EQ(sink->route_gain(hicar7::dmsdp::audio::AudioRoute::NAVIGATION), 1.0f);
}

HICAR7_TEST(alsa_sink_drops_muted_route_and_counts_it) {
  Fixture fixture;
  auto sink = fixture.make_sink();
  const AudioStreamInfo stream = make_stream(48000, 1);
  const Bytes payload = make_pcm(10, 1);
  sink->set_route_muted(hicar7::dmsdp::audio::AudioRoute::NAVIGATION, true);

  AudioPacket nav = make_packet(stream, payload, PcmByteOrder::LITTLE);
  nav.route = hicar7::dmsdp::audio::AudioRoute::NAVIGATION;
  sink->on_audio_packet(nav);
  CHECK_EQ(sink->muted_packets(), std::uint64_t{1});
  CHECK_EQ(fixture.state.writes.size(), std::size_t{0});
  CHECK_TRUE(!sink->device_open());          // 静音的路不该把设备打开

  AudioPacket media = make_packet(stream, payload, PcmByteOrder::LITTLE);
  media.route = hicar7::dmsdp::audio::AudioRoute::MEDIA;
  sink->on_audio_packet(media);
  CHECK_EQ(fixture.state.writes.size(), std::size_t{1});   // 别的路照放
  CHECK_EQ(sink->muted_packets(), std::uint64_t{1});
}

HICAR7_TEST(alsa_sink_focus_ducks_and_restores) {
  Fixture fixture;
  auto sink = fixture.make_sink();
  using Action = hicar7::dmsdp::audio::PhoneAudioFocus::Action;
  using Route = hicar7::dmsdp::audio::AudioRoute;

  /* 通话抢焦点 → 媒体与导航被压低 */
  sink->apply_focus(Action::REQUEST, Route::CALL);
  CHECK_EQ(sink->route_gain(Route::MEDIA), AlsaAudioSink::DUCK_GAIN);
  CHECK_EQ(sink->route_gain(Route::NAVIGATION), AlsaAudioSink::DUCK_GAIN);
  CHECK_EQ(sink->focus_requests(), std::uint64_t{1});

  /* 导航自己请求焦点 → 导航恢复 */
  sink->apply_focus(Action::REQUEST, Route::NAVIGATION);
  CHECK_EQ(sink->route_gain(Route::NAVIGATION), 1.0f);
  CHECK_EQ(sink->route_gain(Route::MEDIA), AlsaAudioSink::DUCK_GAIN);   // 媒体仍被压低

  /* 通话放弃焦点 → 该路恢复；全部放弃 → 全恢复 */
  sink->apply_focus(Action::ABANDON, Route::CALL);
  CHECK_EQ(sink->route_gain(Route::CALL), 1.0f);
  sink->apply_focus(Action::REQUEST, Route::VOICE);
  CHECK_EQ(sink->route_gain(Route::MEDIA), AlsaAudioSink::DUCK_GAIN);
  sink->apply_focus(Action::ABANDON_ALL, std::nullopt);
  CHECK_EQ(sink->route_gain(Route::MEDIA), 1.0f);
  CHECK_EQ(sink->route_gain(Route::NAVIGATION), 1.0f);

  /* 策略/分流消息不改增益 */
  sink->set_route_gain(Route::MEDIA, 0.5f);
  sink->apply_focus(Action::POLICY, Route::MEDIA);
  CHECK_EQ(sink->route_gain(Route::MEDIA), 0.5f);
  CHECK_EQ(sink->focus_requests(), std::uint64_t{3});
}
// ── 面向车机 SmartX sink 的三项能力（2026-12-02 加）。默认全关 ⇒ 行为与以前完全一致 ✓。
// 背景：iD8+Harman Kardon 那条要 8 声道、每对都写 L/R、并先把缓冲填满；
// 而 iD7 成功那条是立体声（`plug:smartx:CarLifeMedia_CF_48_STEREO`）。见 docs/on-car-runbook.md §3。
HICAR7_TEST(alsa_sink_forced_channels_with_fill_pairs_upmixes_every_pair) {
  Fixture f;
  f.config.device_channels = 8;      // 强制 8 声道（车机 HK sink）
  f.config.fill_pairs = true;        // 每对都写 L/R
  auto sink = f.make_sink();
  const AudioStreamInfo stream = make_stream(48000, 2);
  const Bytes pcm = make_pcm(4, 2);                                     // 4 帧立体声
  const AudioPacket packet = make_packet(stream, pcm, PcmByteOrder::LITTLE);

  sink->on_audio_packet(packet);

  CHECK_EQ(f.state.last_channels, 8u);                                  // 设备按 8 声道打开 ✓
  CHECK_EQ(sink->channels(), 8);
  CHECK_EQ(sink->source_channels(), 2);
  CHECK_EQ(sink->upmixed_packets(), std::uint64_t{1});
  CHECK_EQ(sink->bytes_written(), static_cast<std::uint64_t>(4 * 8 * 2));
  CHECK_EQ(f.state.writes.size(), std::size_t{1});
  const Bytes& written = f.state.writes[0];
  bool every_pair_is_lr = true;
  for (int pair = 0; pair < 4; pair++) {
    const std::size_t at = static_cast<std::size_t>(pair) * 4;
    if (written[at] != pcm[0] || written[at + 1] != pcm[1] || written[at + 2] != pcm[2] ||
        written[at + 3] != pcm[3]) {
      every_pair_is_lr = false;
    }
  }
  CHECK_TRUE(every_pair_is_lr);                                         // L,R 复制进每一对 ✓
}

HICAR7_TEST(alsa_sink_forced_channels_without_fill_pairs_keeps_extra_pairs_silent) {
  Fixture f;
  f.config.device_channels = 8;
  f.config.fill_pairs = false;       // 只有第一对出声，其余写 0 ✓
  auto sink = f.make_sink();
  const AudioStreamInfo stream = make_stream(48000, 2);
  const Bytes pcm = make_pcm(2, 2);
  sink->on_audio_packet(make_packet(stream, pcm, PcmByteOrder::LITTLE));

  CHECK_EQ(f.state.last_channels, 8u);
  const Bytes& written = f.state.writes[0];
  CHECK_EQ(written.size(), std::size_t{2 * 8 * 2});
  /* 第一对 = 源 ✓ */
  CHECK_EQ(written[0], pcm[0]);
  CHECK_EQ(written[1], pcm[1]);
  /* 其余三对全 0 ✓ —— 注意要**逐帧**看：第 2 帧的第一对在偏移 16 上，不能从第 4 字节一路查到尾
     （我第一版就是这么错的 ✗：把第 2 帧的第一对也当成"多余声道"了 ✓）。 */
  bool rest_silent = true;
  for (std::size_t frame = 0; frame < 2; frame++) {
    for (std::size_t i = 4; i < 16; i++) {                  // 每帧 16 字节，后三对 = 4..15 ✓
      if (written[frame * 16 + i] != 0) rest_silent = false;
    }
  }
  CHECK_TRUE(rest_silent);
}

HICAR7_TEST(alsa_sink_prefill_writes_silence_before_the_audio) {
  Fixture f;
  f.config.prefill_ms = 20;          // 48000Hz/2ch ⇒ 960 帧 = 3840 字节静音 ✓
  auto sink = f.make_sink();
  const AudioStreamInfo stream = make_stream(48000, 2);
  const Bytes pcm = make_pcm(2, 2);
  sink->on_audio_packet(make_packet(stream, pcm, PcmByteOrder::LITTLE));

  CHECK_EQ(f.state.writes.size(), std::size_t{2});      // 先静音、后音频 ✓
  CHECK_EQ(sink->prefill_bytes(), std::uint64_t{3840});
  bool silence = true;
  for (std::uint8_t byte : f.state.writes[0]) {
    if (byte != 0) silence = false;
  }
  CHECK_TRUE(silence);
  CHECK_EQ(f.state.writes[1].size(), pcm.size());        // 第二笔才是真音频 ✓
}

HICAR7_TEST(alsa_sink_default_keeps_previous_behavior_unchanged) {
  Fixture f;                          // 三个新选项全用默认值 ✓
  auto sink = f.make_sink();
  const AudioStreamInfo stream = make_stream(48000, 2);
  const Bytes pcm = make_pcm(2, 2);
  sink->on_audio_packet(make_packet(stream, pcm, PcmByteOrder::LITTLE));

  CHECK_EQ(f.state.last_channels, 2u);                    // 跟随流 ✓
  CHECK_EQ(sink->channels(), 2);
  CHECK_EQ(sink->source_channels(), 2);
  CHECK_EQ(sink->upmixed_packets(), std::uint64_t{0});
  CHECK_EQ(sink->channel_truncated_packets(), std::uint64_t{0});
  CHECK_EQ(sink->prefill_bytes(), std::uint64_t{0});
  CHECK_EQ(f.state.writes.size(), std::size_t{1});        // 没有预填那一笔 ✓
}