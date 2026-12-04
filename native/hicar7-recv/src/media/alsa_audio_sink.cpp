// SPDX-License-Identifier: GPL-3.0-only
#include "media/alsa_audio_sink.h"

#include <utility>

namespace hicar7::media {
namespace {

/** 16 位样本的字节交换（大端流 → ALSA 要的小端）。 */
void swap16_in_place(common::Bytes& bytes) {
  for (std::size_t i = 0; i + 1 < bytes.size(); i += 2) {
    const std::uint8_t tmp = bytes[i];
    bytes[i] = bytes[i + 1];
    bytes[i + 1] = tmp;
  }
}

/** 16 位小端样本乘一个增益（四舍五入 + 饱和到 int16）。gain 必须 < 1 才调用。 */
void scale16_in_place(common::Bytes& bytes, float gain) {
  for (std::size_t i = 0; i + 1 < bytes.size(); i += 2) {
    const std::int16_t sample = static_cast<std::int16_t>(
        static_cast<std::uint16_t>(bytes[i]) | (static_cast<std::uint16_t>(bytes[i + 1]) << 8));
    float scaled = static_cast<float>(sample) * gain;
    if (scaled > 32767.0f) scaled = 32767.0f;
    if (scaled < -32768.0f) scaled = -32768.0f;
    const std::int16_t rounded = static_cast<std::int16_t>(scaled >= 0.0f ? scaled + 0.5f : scaled - 0.5f);
    bytes[i] = static_cast<std::uint8_t>(static_cast<std::uint16_t>(rounded) & 0xFF);
    bytes[i + 1] = static_cast<std::uint8_t>((static_cast<std::uint16_t>(rounded) >> 8) & 0xFF);
  }
}

} // namespace

std::unique_ptr<AlsaAudioSink> AlsaAudioSink::create(const AlsaSinkConfig& config, std::string* error) {
  AlsaApi api;
  if (!api.load(error)) return nullptr;
  return std::make_unique<AlsaAudioSink>(std::move(api), config);
}

AlsaAudioSink::AlsaAudioSink(AlsaApi api, AlsaSinkConfig config)
    : api_(std::move(api)), config_(std::move(config)) {}

AlsaAudioSink::~AlsaAudioSink() { close_device(); }

bool AlsaAudioSink::ensure_device(int rate, int channels) {
  /* 设备声道数可以**强制**（`--audio-channels`）：车机的 SmartX sink 有的要 8 声道 ✓，
     有的（iD7 的 CarLifeMedia）是立体声 ✓。默认 0 = 跟随手机协商的流 ✓ ⇒ 行为与以前一致 ✓。 */
  const int open_channels = config_.device_channels > 0 ? config_.device_channels : channels;
  if (pcm_ != nullptr && rate_ == rate && channels_ == open_channels &&
      source_channels_ == channels) {
    return true;
  }
  if (pcm_ != nullptr) {
    /* 采样率/声道变了（导航播报等）：重开设备 */
    close_device();
  }
  const AlsaFunctionTable& table = api_.table();
  if (!api_.loaded() || table.snd_pcm_open == nullptr) {
    last_error_ = "ALSA 未就绪";
    return false;
  }
  SndPcm pcm = nullptr;
  int status = table.snd_pcm_open(&pcm, config_.device.c_str(), kSndPcmStreamPlayback, 0);
  if (status < 0 || pcm == nullptr) {
    last_error_ = "打开音频设备 " + config_.device + " 失败：" + api_.error_text(status);
    return false;
  }
  status = table.snd_pcm_set_params(pcm, kSndPcmFormatS16Le, kSndPcmAccessRwInterleaved,
                                    static_cast<unsigned>(open_channels), static_cast<unsigned>(rate),
                                    config_.soft_resample, config_.latency_us);
  if (status < 0) {
    last_error_ = "设置音频参数（" + std::to_string(rate) + "Hz/" + std::to_string(open_channels) +
                  "ch/s16le）失败：" + api_.error_text(status);
    table.snd_pcm_close(pcm);
    return false;
  }
  pcm_ = pcm;
  rate_ = rate;
  channels_ = open_channels;
  source_channels_ = channels;
  if (config_.prefill_ms > 0) prefill_silence();   // 失败只记 last_error_，不拦播放 ✓
  return true;
}

void AlsaAudioSink::prefill_silence() {
  if (pcm_ == nullptr || rate_ <= 0 || channels_ <= 0) return;
  const int frames = rate_ * config_.prefill_ms / 1000;
  if (frames <= 0) return;
  const std::size_t bytes = static_cast<std::size_t>(frames) * channels_ * 2;
  common::Bytes silence(bytes, 0);   // 全 0 = 16 位静音 ✓
  if (!write_all(silence.data(), silence.size(), channels_)) {
    /* 预填失败不算致命：外部经验里"填不满就不排空"是**车机 sink 的行为**，
       我们如实记下来，让摘要里 prefill 计数能说明"填了但没成功" ✓ */
    last_error_ += "（预填静音失败）";
    return;
  }
  prefill_bytes_ += bytes;
}

bool AlsaAudioSink::write_all(const std::uint8_t* data, std::size_t bytes, int channels) {
  const AlsaFunctionTable& table = api_.table();
  const std::size_t frame_bytes = static_cast<std::size_t>(channels) * 2;
  if (frame_bytes == 0 || bytes < frame_bytes) return true;   // 不足一帧：丢掉并计入（下面调用方计数）
  const std::size_t total_frames = bytes / frame_bytes;
  std::size_t offset_frames = 0;
  while (offset_frames < total_frames) {
    const unsigned long want = static_cast<unsigned long>(total_frames - offset_frames);
    const void* ptr = data + offset_frames * frame_bytes;
    long written = table.snd_pcm_writei(pcm_, ptr, want);
    if (written < 0) {
      /* 欠载/挂起：恢复一次再重试（这是流式播放的常态，不该当成致命错误） */
      const int recovered = table.snd_pcm_recover != nullptr
                                ? table.snd_pcm_recover(pcm_, static_cast<int>(written), 1)
                                : -1;
      recoveries_ += 1;
      if (recovered < 0) {
        last_error_ = "写音频失败：" + api_.error_text(static_cast<int>(written));
        write_errors_ += 1;
        return false;
      }
      written = table.snd_pcm_writei(pcm_, ptr, want);
      if (written < 0) {
        last_error_ = "恢复后仍写失败：" + api_.error_text(static_cast<int>(written));
        write_errors_ += 1;
        return false;
      }
    }
    if (written == 0) {
      last_error_ = "写音频返回 0 帧（设备未推进）";
      write_errors_ += 1;
      return false;
    }
    offset_frames += static_cast<std::size_t>(written);
  }
  return true;
}

void AlsaAudioSink::on_audio_packet(const dmsdp::audio::AudioPacket& packet) {
  using dmsdp::audio::AudioCodec;
  using dmsdp::audio::PcmByteOrder;

  if (packet.data == nullptr || packet.length == 0 || packet.stream == nullptr) {
    unsupported_ += 1;
    unsupported_reason_ = "空的音频包";
    return;
  }
  /* 静音的通道：**不写、不开设备**，但要如实计数（否则"没声音"这件事就查不出来） */
  const int route = route_index(packet.route);
  if (route_muted_[route]) {
    muted_packets_ += 1;
    return;
  }
  const dmsdp::audio::AudioStreamInfo& stream = *packet.stream;
  if (packet.codec != AudioCodec::PCM) {
    /* AAC 之类需要解码器：明确计入并说明，不假装放出来了 */
    unsupported_ += 1;
    unsupported_reason_ = std::string("压缩编码（") + dmsdp::audio::to_string(packet.codec) +
                          "）需要额外解码器，本轮不落地";
    return;
  }
  if (stream.bits_per_sample != 0 && stream.bits_per_sample != 16) {
    unsupported_ += 1;
    unsupported_reason_ = "只支持 16 位 PCM，实际 " + std::to_string(stream.bits_per_sample) + " 位";
    return;
  }
  if (stream.sample_rate <= 0 || stream.channels <= 0 || stream.channels > 8) {
    unsupported_ += 1;
    unsupported_reason_ = "采样率/声道数不可用（rate=" + std::to_string(stream.sample_rate) +
                          " channels=" + std::to_string(stream.channels) + "）";
    return;
  }
  if (!ensure_device(stream.sample_rate, stream.channels)) return;   // last_error_ 已填

  const std::uint8_t* data = packet.data + packet.offset;
  std::size_t bytes = packet.length;
  const float gain = route_gain_[route];
  if (packet.byte_order == PcmByteOrder::BIG || gain < 1.0f) {
    transform_scratch_.assign(data, data + bytes);
    if (packet.byte_order == PcmByteOrder::BIG) swap16_in_place(transform_scratch_);
    if (gain < 1.0f) {
      scale16_in_place(transform_scratch_, gain);
      scaled_packets_ += 1;
    }
    data = transform_scratch_.data();
  }

  const std::size_t frame_bytes = static_cast<std::size_t>(stream.channels) * 2;
  const std::size_t frames = bytes / frame_bytes;
  if (frames == 0) {
    unsupported_ += 1;
    unsupported_reason_ = "不足一帧的音频载荷";
    return;
  }

  /* 设备声道数 ≠ 流声道数（只有 `--audio-channels` 强制时才会发生）⇒ 做声道映射：
       · 设备更多（加声道）：源是单声道就复制到每个声道；源是立体声就按"每对写 L/R" ✓
         —— `fill_pairs` 开 ⇒ 把 L/R 复制进**每一对**（外部经验：只有一对能到喇叭 ✓）；
            `fill_pairs` 关 ⇒ 只有第一对写 L/R，多出来的对写 0 ✓（两种都由用例钉住 ✓）。
       · 设备更少（截断）：每帧只取前 device_channels 个样本 ✓，并单独计数 ✓。 */
  const int device_channels = channels_;
  if (device_channels != stream.channels) {
    const std::size_t source_frame = static_cast<std::size_t>(stream.channels) * 2;
    const std::size_t device_frame = static_cast<std::size_t>(device_channels) * 2;
    channel_scratch_.assign(frames * device_frame, 0);
    for (std::size_t f = 0; f < frames; f++) {
      const std::uint8_t* in = data + f * source_frame;
      std::uint8_t* out = channel_scratch_.data() + f * device_frame;
      if (device_channels < stream.channels) {
        std::memcpy(out, in, device_frame);            // 截断：只留前 N 个声道 ✓
        continue;
      }
      if (stream.channels == 1) {
        for (int c = 0; c < device_channels; c++) std::memcpy(out + c * 2, in, 2);   // 单声道复制 ✓
        continue;
      }
      const int pairs = device_channels / 2;
      for (int p = 0; p < pairs; p++) {
        if (p == 0 || config_.fill_pairs) {
          std::memcpy(out + p * 4, in, 4);           // 每对都写 L/R ✓
        }
      }
      if (device_channels % 2 != 0) {
        std::memcpy(out + (device_channels - 1) * 2, in, 2);   // 奇数声道：最后补左声道 ✓
      }
    }
    if (device_channels > stream.channels) {
      upmixed_packets_ += 1;
    } else {
      channel_truncated_packets_ += 1;
    }
    data = channel_scratch_.data();
    bytes = frames * device_frame;
  }

  if (!write_all(data, bytes, channels_)) return;
  packets_ += 1;
  bytes_written_ += bytes;
  frames_written_ += frames;
}

void AlsaAudioSink::close_device() {
  if (pcm_ == nullptr) return;
  const AlsaFunctionTable& table = api_.table();
  if (table.snd_pcm_drain != nullptr) table.snd_pcm_drain(pcm_);
  if (table.snd_pcm_close != nullptr) table.snd_pcm_close(pcm_);
  pcm_ = nullptr;
  rate_ = 0;
  channels_ = 0;
}

std::string AlsaAudioSink::describe() const {
  if (pcm_ == nullptr) return "ALSA sink(" + config_.device + ", 未打开)";
  return "ALSA sink(" + config_.device + ", " + std::to_string(rate_) + "Hz/" +
         std::to_string(channels_) + "ch s16le)";
}

/* ── 每路增益 / 静音 + 焦点策略 ── */

int AlsaAudioSink::route_index(dmsdp::audio::AudioRoute route) {
  switch (route) {
    case dmsdp::audio::AudioRoute::MEDIA: return 0;
    case dmsdp::audio::AudioRoute::NAVIGATION: return 1;
    case dmsdp::audio::AudioRoute::VOICE: return 2;
    case dmsdp::audio::AudioRoute::CALL: return 3;
    case dmsdp::audio::AudioRoute::RINGTONE: return 4;
  }
  return 0;
}

void AlsaAudioSink::set_route_gain(dmsdp::audio::AudioRoute route, float gain) {
  if (gain < 0.0f) gain = 0.0f;
  if (gain > 1.0f) gain = 1.0f;
  route_gain_[route_index(route)] = gain;
}

float AlsaAudioSink::route_gain(dmsdp::audio::AudioRoute route) const {
  return route_gain_[route_index(route)];
}

void AlsaAudioSink::set_route_muted(dmsdp::audio::AudioRoute route, bool muted) {
  route_muted_[route_index(route)] = muted;
}

bool AlsaAudioSink::route_muted(dmsdp::audio::AudioRoute route) const {
  return route_muted_[route_index(route)];
}

void AlsaAudioSink::reset_routes() {
  for (int i = 0; i < ROUTE_COUNT; ++i) {
    route_gain_[i] = 1.0f;
    route_muted_[i] = false;
  }
}

void AlsaAudioSink::on_focus(const dmsdp::audio::PhoneAudioFocus& focus) {
  apply_focus(focus.action(), focus.route());
}

void AlsaAudioSink::apply_focus(dmsdp::audio::PhoneAudioFocus::Action action,
                                std::optional<dmsdp::audio::AudioRoute> route) {
  using Action = dmsdp::audio::PhoneAudioFocus::Action;
  using Route = dmsdp::audio::AudioRoute;
  /* 规则（docs/audio.md §14）：**通话/语音助手抢占**时把媒体与导航压低到 DUCK_GAIN；
     对应的路自己请求焦点时恢复到 1.0；放弃焦点（含 ABANDON_ALL）恢复全部。
     策略/分流消息不改增益（分流是路由层的事，不是增益）。 */
  switch (action) {
    case Action::REQUEST:
      focus_requests_ += 1;
      if (route.has_value() && (*route == Route::CALL || *route == Route::VOICE)) {
        set_route_gain(Route::MEDIA, DUCK_GAIN);
        set_route_gain(Route::NAVIGATION, DUCK_GAIN);
      } else if (route.has_value()) {
        set_route_gain(*route, 1.0f);
      }
      return;
    case Action::ABANDON:
      if (route.has_value()) set_route_gain(*route, 1.0f);
      return;
    case Action::ABANDON_ALL:
      reset_routes();
      return;
    case Action::POLICY:
    case Action::OTHER:
      return;
  }
}

} // namespace hicar7::media
