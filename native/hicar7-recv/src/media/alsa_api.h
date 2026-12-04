// SPDX-License-Identifier: GPL-3.0-only
// ALSA 的**动态绑定**：M0 实测车机有 `libasound.so.2`（+ 厂商插件 `smartx`）、声卡 `aplmgu`
// （播放 `pcmC0D0p`/`pcmC0D1p`），**没有 PulseAudio**，而且没有 alsa-lib 开发头文件。
// 所以这里自己声明所需接口 + 运行时 dlopen，并按需取函数指针。
//
// 与 VA-API 那层同构：函数指针放在**可注入的表**里 —— 生产用 dlopen 填，测试用假表填，
// 于是播放逻辑能在没有声卡、没有 libasound 的机器上被完整测到。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace hicar7::media {

/* 不透明句柄 */
using SndPcm = void*;

/* asoundlib.h 里的常量（编号稳定） */
constexpr int kSndPcmStreamPlayback = 0;
constexpr int kSndPcmStreamCapture = 1;   // 采集（麦克风）：车机有 pcmC0D2c / pcmC0D3c
constexpr int kSndPcmFormatS16Le = 2;
constexpr int kSndPcmAccessRwInterleaved = 3;

/** dlopen 出来的函数指针表；测试可以直接填假函数。 */
struct AlsaFunctionTable {
  int (*snd_pcm_open)(SndPcm*, const char*, int, int) = nullptr;
  int (*snd_pcm_set_params)(SndPcm, int, int, unsigned, unsigned, int, unsigned) = nullptr;
  long (*snd_pcm_writei)(SndPcm, const void*, unsigned long) = nullptr;
  int (*snd_pcm_drain)(SndPcm) = nullptr;
  int (*snd_pcm_close)(SndPcm) = nullptr;
  int (*snd_pcm_recover)(SndPcm, int, int) = nullptr;
  const char* (*snd_strerror)(int) = nullptr;
  /* 采集用：**放在末尾**且**可选** ——
     · 末尾：不打乱已有的按位置初始化（测试/生产都可能按顺序填表）；
     · 可选：缺它不影响播放，采集侧会明确报"缺少 snd_pcm_readi" ✓；
       若做成必需，会改变"第一个缺失符号"的报错行为，也让只有播放的老库加载失败 ✗。 */
  long (*snd_pcm_readi)(SndPcm, void*, unsigned long) = nullptr;
};

class AlsaApi {
public:
  AlsaApi() = default;
  ~AlsaApi();
  AlsaApi(const AlsaApi&) = delete;
  AlsaApi& operator=(const AlsaApi&) = delete;
  AlsaApi(AlsaApi&& other) noexcept;
  AlsaApi& operator=(AlsaApi&& other) noexcept;

  /** dlopen 填表。失败时 error 里带上库名或**第一个缺失的符号**。 */
  bool load(std::string* error, const std::string& library = "libasound.so.2");

  /** 直接用注入的表（测试用）。 */
  void use_table(const AlsaFunctionTable& table, std::string label);

  bool loaded() const { return loaded_; }
  const std::string& label() const { return label_; }
  const AlsaFunctionTable& table() const { return table_; }

  /** 人类可读的错误文本（有 snd_strerror 就用它）。 */
  std::string error_text(int code) const;

  void close();

private:
  void* handle_ = nullptr;
  AlsaFunctionTable table_{};
  bool loaded_ = false;
  std::string label_ = "unloaded";
};

} // namespace hicar7::media
