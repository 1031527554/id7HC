// SPDX-License-Identifier: GPL-3.0-only
// ALSA 采集实现：把**车机麦克风**采进来，供 HiCar 上行音频使用。
//
// 为什么现在才做：协议侧其实早就写好了"声明麦克风"的代码（device_message_handler 的
// SERVICE_TYPE_MIC/MIC_SERVICE_ID、dmsdp 的 MicConfig），但 `ReceiverConfig` 一直传的是
// `std::nullopt` ⇒ **我们没有对外声明麦克风** ✓（这点是好的：声明了却收不上来，手机侧上行会静音 ✗）。
// 采集这一侧（读 PCM + 打包上行）此前完全没实现 ✗，本文件补的是前半段：**读**。
//
// 车机事实（M0 + 探针实测）：
//   · 声卡 `aplmgu`，**采集**节点 `pcmC0D2c` 与 `pcmC0D3c`（`/proc/asound/pcm` 里名为 "BT Capture 1/2"，
//     是厂商命名，不代表必须走蓝牙）；
//   · **不需要蓝牙**：走本地 ALSA 采集即可 ✓（蓝牙只影响"发现/配对"，与麦克风无关 ✓）；
//   · 哪一个是**车厢麦克风**、是否被厂商栈占用 ⇒ **必须上车实测**（已写进 on-car-runbook）。
//
// 范围与限制（如实报告）：
//   · 16 位交错 PCM（`kSndPcmFormatS16Le`）；采样率/声道由调用方给出；
//   · `snd_pcm_readi` **缺失**时明确报错并返回 -1（不假装读到静音 ✗）；
//   · 读失败先 `snd_pcm_recover` 恢复一次（xrun/挂起），恢复成功按"本次没数据"处理（返回 0）；
//     恢复不了才计入 read_errors 并返回 -1（原因在 last_error）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "media/alsa_api.h"

namespace hicar7::media {

struct AlsaCaptureConfig {
  /* 车机采集节点。`plughw:0,2` = 卡 0 设备 2（= pcmC0D2c）。到底哪个是车厢麦克风要上车定 ✗ */
  std::string device = "plughw:0,2";
  unsigned latency_us = 120000;   // 2×60ms 缓冲，与播放侧一致
  int soft_resample = 1;
};

class AlsaAudioCapture {
public:
  /** 生产构造：dlopen libasound。设备在 `open(rate, channels)` 时才真正打开 ✓ */
  static std::unique_ptr<AlsaAudioCapture> create(const AlsaCaptureConfig& config, std::string* error);

  /** 测试构造：注入已就绪的 AlsaApi（假表）。 */
  AlsaAudioCapture(AlsaApi api, AlsaCaptureConfig config);
  ~AlsaAudioCapture();

  AlsaAudioCapture(const AlsaAudioCapture&) = delete;
  AlsaAudioCapture& operator=(const AlsaAudioCapture&) = delete;

  /** 打开采集设备。参数非法/缺符号/打开失败都会**填 last_error 并返回 false**（不静默） */
  bool open(int rate, int channels);
  void close();
  bool device_open() const { return pcm_ != nullptr; }

  /** 读一批交错 16 位样本。
      返回 >0 = 读到的**帧数**；0 = 这次没数据（含"恢复成功"）；-1 = 出错（原因在 last_error）。 */
  long read_frames(std::uint8_t* buffer, std::size_t frames);

  std::uint64_t reads() const { return reads_; }
  std::uint64_t frames_read() const { return frames_read_; }
  std::uint64_t bytes_read() const { return bytes_read_; }
  std::uint64_t recoveries() const { return recoveries_; }
  std::uint64_t read_errors() const { return read_errors_; }
  int sample_rate() const { return rate_; }
  int channels() const { return channels_; }
  const std::string& last_error() const { return last_error_; }
  std::string describe() const;

private:
  AlsaApi api_;
  AlsaCaptureConfig config_;
  SndPcm pcm_ = nullptr;
  int rate_ = 0;
  int channels_ = 0;
  std::string last_error_;
  std::uint64_t reads_ = 0;
  std::uint64_t frames_read_ = 0;
  std::uint64_t bytes_read_ = 0;
  std::uint64_t recoveries_ = 0;
  std::uint64_t read_errors_ = 0;
};

} // namespace hicar7::media
