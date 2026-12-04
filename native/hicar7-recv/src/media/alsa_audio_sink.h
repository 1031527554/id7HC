// SPDX-License-Identifier: GPL-3.0-only
// ALSA 播放实现：把拆包器交来的音频包落到车机的声卡上。
//
// M0 结论（docs/m0-findings.md §3）：车机**没有 PulseAudio**，声卡是 `aplmgu`，
// 播放节点 `pcmC0D0p` / `pcmC0D1p`，库是 `libasound.so.2`（另有厂商插件 `smartx`）。
// 所以这里是**直写 ALSA**，设备名可配（默认 `plughw:0,0` = 卡 0 设备 0）。
//
// 范围与限制（如实报告，不静默吞掉）：
//   · 支持 16 位 PCM（`AudioCodec::PCM`，字节序 UNDECIDED/LITTLE/BIG，BIG 会交换）；
//   · **压缩编码（AAC）需要额外解码器**，本轮不落地 → 计入 `unsupported` 并给出原因；
//   · 采样率/声道数变化时重开设备（车机上一次会话里通常会变，比如导航播报）；
//   · 写入失败先 `snd_pcm_recover` 重试一次（欠载恢复），仍失败则计数并继续（不崩、不阻塞协议线程）。
#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "common/bytes.h"
#include "dmsdp/audio/audio_focus.h"
#include "dmsdp/audio/audio_types.h"
#include "media/alsa_api.h"

namespace hicar7::media {

struct AlsaSinkConfig {
  std::string device = "plughw:0,0";   // 车机：aplmgu 的 pcmC0D0p
  unsigned latency_us = 120000;        // 2×60ms 的缓冲
  int soft_resample = 1;

  // ── 面向"车机自己的 sink"的三个能力（2026-12-02 加，**默认全关 ⇒ 行为与以前完全一致** ✓）
  // 背景：MGU 上第三方应用出声要走厂商插件 SmartX，sink 名形如 `plug:smartx:<Sink>`
  // （见 tools/car/probe-audio-path.sh 与 docs/on-car-runbook.md §3）。
  // 外部实战里 iD8+Harman Kardon 那条要 **8 声道**、并把 **L/R 写进每一对**、还要 **先填满缓冲**
  // （"启动阈值 = 整个缓冲"，不填满就不排空）；而 iD7+HiFi 成功那条是**立体声**。
  int device_channels = 0;             // >0 = 强制设备声道数（0 = 跟随手机协商的流 ✓）
  bool fill_pairs = false;             // 强制多声道时：把 L/R 复制进每一对（否则多出来的对写 0 ✓）
  int prefill_ms = 0;                  // >0 = 打开后先写这么多毫秒的静音把缓冲填上（0 = 不填 ✓）
};

class AlsaAudioSink : public dmsdp::audio::AudioSink {
public:
  /** 生产构造：dlopen libasound（设备在第一个音频包到来时才打开——那时才知道采样率/声道）。 */
  static std::unique_ptr<AlsaAudioSink> create(const AlsaSinkConfig& config, std::string* error);

  /** 测试构造：注入已就绪的 AlsaApi（假表）。 */
  AlsaAudioSink(AlsaApi api, AlsaSinkConfig config);
  ~AlsaAudioSink() override;

  AlsaAudioSink(const AlsaAudioSink&) = delete;
  AlsaAudioSink& operator=(const AlsaAudioSink&) = delete;

  void on_audio_packet(const dmsdp::audio::AudioPacket& packet) override;
  std::string describe() const override;

  // ── 每路增益 / 静音（M6 焦点落地）
  // 焦点消息（设备消息 module 4）映射到"每一路声音的增益与静音"：被抢焦点的路压低（ducking），
  // 失去焦点时静音，放弃焦点时恢复。**已知限制**：这不等于"采样级跨路混音"——同时到达的不同路
  // 仍按到达顺序写同一 PCM，真正的混音需要按路同步时间轴/重采样（见 docs/audio.md §14）。
  void set_route_gain(dmsdp::audio::AudioRoute route, float gain);
  float route_gain(dmsdp::audio::AudioRoute route) const;
  void set_route_muted(dmsdp::audio::AudioRoute route, bool muted);
  bool route_muted(dmsdp::audio::AudioRoute route) const;
  void reset_routes();
  /** 按一条手机焦点消息调整各路（规则见 docs/audio.md §14）。 */
  void on_focus(const dmsdp::audio::PhoneAudioFocus& focus) override;
  /** 焦点规则本体（不依赖线上消息格式，便于直接测）。 */
  void apply_focus(dmsdp::audio::PhoneAudioFocus::Action action,
                   std::optional<dmsdp::audio::AudioRoute> route);
  /** 被抢焦点时的压低增益（上游的 ducking 语义）。 */
  static constexpr float DUCK_GAIN = 0.3f;

  std::uint64_t packets() const { return packets_; }
  std::uint64_t frames_written() const { return frames_written_; }
  std::uint64_t bytes_written() const { return bytes_written_; }
  std::uint64_t recoveries() const { return recoveries_; }
  std::uint64_t unsupported() const { return unsupported_; }
  std::uint64_t write_errors() const { return write_errors_; }
  std::uint64_t muted_packets() const { return muted_packets_; }
  std::uint64_t scaled_packets() const { return scaled_packets_; }
  std::uint64_t focus_requests() const { return focus_requests_; }
  /** 因"设备声道数 ≠ 流声道数"而做过声道映射的包数（含加声道与截断） */
  std::uint64_t upmixed_packets() const { return upmixed_packets_; }
  std::uint64_t channel_truncated_packets() const { return channel_truncated_packets_; }
  /** 预填缓冲写出去的静音字节数（0 = 没开预填） */
  std::uint64_t prefill_bytes() const { return prefill_bytes_; }
  bool device_open() const { return pcm_ != nullptr; }
  int sample_rate() const { return rate_; }
  /** **设备**实际打开的声道数（可能被 `device_channels` 强制） */
  int channels() const { return channels_; }
  /** 手机协商出来的流声道数 */
  int source_channels() const { return source_channels_; }
  const std::string& last_error() const { return last_error_; }
  const std::string& last_unsupported_reason() const { return unsupported_reason_; }

private:
  bool ensure_device(int rate, int channels);
  void close_device();
  /** 打开后可选地把缓冲填上静音（外部经验：某些 sink 的启动阈值＝整个缓冲）。 */
  void prefill_silence();
  /** 返回 false 表示这一包没能完整写出（原因在 last_error_）。 */
  bool write_all(const std::uint8_t* data, std::size_t bytes, int channels);

  AlsaApi api_;
  AlsaSinkConfig config_;
  SndPcm pcm_ = nullptr;
  int rate_ = 0;
  int channels_ = 0;          // **设备**声道数（被 device_channels 强制后可能与流不同）
  int source_channels_ = 0;   // 手机协商的流声道数
  common::Bytes transform_scratch_;
  common::Bytes channel_scratch_;   // 声道映射用（设备声道 ≠ 流声道 时）
  std::string last_error_;
  std::string unsupported_reason_;
  std::uint64_t packets_ = 0;
  std::uint64_t frames_written_ = 0;
  std::uint64_t bytes_written_ = 0;
  std::uint64_t recoveries_ = 0;
  std::uint64_t unsupported_ = 0;
  std::uint64_t write_errors_ = 0;
  std::uint64_t muted_packets_ = 0;
  std::uint64_t scaled_packets_ = 0;
  std::uint64_t focus_requests_ = 0;
  std::uint64_t upmixed_packets_ = 0;
  std::uint64_t channel_truncated_packets_ = 0;
  std::uint64_t prefill_bytes_ = 0;
  /* 按 AudioRoute 的序号索引（MEDIA..RINGTONE 共 5 个） */
  static constexpr int ROUTE_COUNT = 5;
  static int route_index(dmsdp::audio::AudioRoute route);
  float route_gain_[ROUTE_COUNT] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
  bool route_muted_[ROUTE_COUNT] = {false, false, false, false, false};
};

} // namespace hicar7::media
