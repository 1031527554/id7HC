// SPDX-License-Identifier: GPL-3.0-only
#include "media/alsa_audio_capture.h"

#include <utility>

namespace hicar7::media {
namespace {

/* ALSA 的错误码（负数）。只用来区分"可恢复"与"真错" */
constexpr long kEpipe = -32;      // 欠载/溢出：采集侧最常见，恢复后继续
constexpr long kEstrpipe = -86;   // 挂起（设备被抢），需要 snd_pcm_recover

bool is_recoverable(long code) { return code == kEpipe || code == kEstrpipe; }

} // namespace

AlsaAudioCapture::~AlsaAudioCapture() { close(); }

AlsaAudioCapture::AlsaAudioCapture(AlsaApi api, AlsaCaptureConfig config)
    : api_(std::move(api)), config_(std::move(config)) {}

std::unique_ptr<AlsaAudioCapture> AlsaAudioCapture::create(const AlsaCaptureConfig& config,
                                                           std::string* error) {
  if (error != nullptr) error->clear();
  AlsaApi api;
  if (!api.load(error)) return nullptr;
  return std::unique_ptr<AlsaAudioCapture>(new AlsaAudioCapture(std::move(api), config));
}

bool AlsaAudioCapture::open(int rate, int channels) {
  last_error_.clear();
  if (rate <= 0) {
    last_error_ = "采样率必须为正数，实际 " + std::to_string(rate);
    return false;
  }
  if (channels <= 0) {
    last_error_ = "声道数必须为正数，实际 " + std::to_string(channels);
    return false;
  }
  if (!api_.loaded()) {
    last_error_ = "ALSA 还没加载";
    return false;
  }
  const AlsaFunctionTable& table = api_.table();
  if (table.snd_pcm_open == nullptr) {
    last_error_ = "缺少 snd_pcm_open（libasound 不在？）";
    return false;
  }
  if (table.snd_pcm_set_params == nullptr) {
    last_error_ = "缺少 snd_pcm_set_params";
    return false;
  }
  if (table.snd_pcm_readi == nullptr) {
    /* 这台机器的 alsa-lib 没绑上采集（我们的表把它做成**可选**，所以会走到这里）✓ */
    last_error_ = "缺少 snd_pcm_readi：这台机器的 alsa-lib 不带采集（或没绑上）";
    return false;
  }
  close();
  SndPcm pcm = nullptr;
  const int rc = table.snd_pcm_open(&pcm, config_.device.c_str(), kSndPcmStreamCapture,
                                    /*mode=*/0);
  if (rc < 0) {
    last_error_ = "打不开采集设备 " + config_.device + "：" + api_.error_text(rc);
    return false;
  }
  const int prc = table.snd_pcm_set_params(pcm, kSndPcmFormatS16Le, kSndPcmAccessRwInterleaved,
                                           static_cast<unsigned>(channels),
                                           static_cast<unsigned>(rate), config_.soft_resample,
                                           config_.latency_us);
  if (prc < 0) {
    last_error_ = "设置采集参数失败：" + api_.error_text(prc);
    if (table.snd_pcm_close != nullptr) table.snd_pcm_close(pcm);
    return false;
  }
  pcm_ = pcm;
  rate_ = rate;
  channels_ = channels;
  return true;
}

void AlsaAudioCapture::close() {
  if (pcm_ != nullptr && api_.table().snd_pcm_close != nullptr) {
    api_.table().snd_pcm_close(pcm_);
  }
  pcm_ = nullptr;
  rate_ = 0;
  channels_ = 0;
}

long AlsaAudioCapture::read_frames(std::uint8_t* buffer, std::size_t frames) {
  last_error_.clear();
  if (pcm_ == nullptr) {
    last_error_ = "采集设备还没打开";
    return -1;
  }
  if (buffer == nullptr || frames == 0) {
    last_error_ = "读取参数不合法（buffer 为空或帧数为 0）";
    return -1;
  }
  const AlsaFunctionTable& table = api_.table();
  if (table.snd_pcm_readi == nullptr) {
    last_error_ = "缺少 snd_pcm_readi（不假装读到静音）";
    return -1;
  }
  const long rc = table.snd_pcm_readi(pcm_, buffer, static_cast<unsigned long>(frames));
  if (rc < 0) {
    /* 先尝试恢复（采集侧的 xrun/挂起很常见）；恢复成功 ⇒ 这一次算"没数据"，不是错 ✓ */
    if (is_recoverable(rc) && table.snd_pcm_recover != nullptr &&
        table.snd_pcm_recover(pcm_, static_cast<int>(rc), /*silent=*/1) == 0) {
      recoveries_ += 1;
      return 0;
    }
    read_errors_ += 1;
    last_error_ = "采集读取失败：" + api_.error_text(static_cast<int>(rc));
    return -1;
  }
  reads_ += 1;
  frames_read_ += static_cast<std::uint64_t>(rc);
  bytes_read_ += static_cast<std::uint64_t>(rc) * static_cast<std::uint64_t>(channels_) * 2u;
  return rc;
}

std::string AlsaAudioCapture::describe() const {
  std::string text = "AlsaAudioCapture(" + config_.device;
  if (pcm_ != nullptr) {
    text += ", " + std::to_string(rate_) + "Hz/" + std::to_string(channels_) + "ch";
  } else {
    text += ", closed";
  }
  text += ", frames=" + std::to_string(frames_read_);
  text += ", recoveries=" + std::to_string(recoveries_);
  text += ", errors=" + std::to_string(read_errors_);
  return text + ")";
}

} // namespace hicar7::media
