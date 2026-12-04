// SPDX-License-Identifier: GPL-3.0-only
// 音频数据面：**收到的字节 → 拆包器 → 播放实现**。
//
// 这是 `AudioSession` 的 `AudioDataPlane` 协作者的生产实现：
//   · 拆包器（`AudioDepacketizer`）负责分帧识别、两层解密、载荷头剥离、按路分号；
//   · 出口 `SinkOutput` 把 `on_packet` 接到播放实现（车上就是 `media::AlsaAudioSink`）。
//
// 它自己不做任何 I/O 决策：连接的开/关由会话层通知（`feed` / `finish`），
// 因此可以用假 sink + 真拆包器在离车环境验证"字节有没有被正确转交并计数"。
#pragma once

#include <cstddef>
#include <cstdint>

#include "common/aes_ctr.h"
#include "dmsdp/audio/audio_depacketizer.h"
#include "dmsdp/audio/audio_session.h"
#include "dmsdp/audio/audio_types.h"

namespace hicar7::dmsdp::audio {

class AudioDepacketizerPlane : public AudioDataPlane {
public:
  /** cipher 必须比本对象活得久（会话层持有）。 */
  AudioDepacketizerPlane(common::AesCtr& cipher, const AudioStreamInfo& stream, AudioSink& sink)
      : output_(sink), depacketizer_(cipher, stream, output_) {}

  void feed(const std::uint8_t* data, std::size_t size, std::size_t offset,
            std::size_t length) override {
    depacketizer_.feed(data, size, offset, length);
  }
  void finish() override { depacketizer_.finish(); }

  AudioDepacketizer& depacketizer() { return depacketizer_; }
  const AudioDepacketizer& depacketizer() const { return depacketizer_; }
  const std::string& conclusion() const { return depacketizer_.conclusion; }

private:
  SinkOutput output_;                 // 先于拆包器声明：拆包器持有它的引用
  AudioDepacketizer depacketizer_;
};

/** 建一个数据面（拆包器 + 播放）。cipher 必须比返回的对象活得久。
    密钥来源见 docs/audio.md §10：**就是控制连接那一个会话密钥**，没有单独派生。 */
inline std::unique_ptr<AudioDataPlane> make_audio_plane(common::AesCtr& cipher,
                                                        const AudioStreamInfo& stream,
                                                        AudioSink& sink) {
  return std::make_unique<AudioDepacketizerPlane>(cipher, stream, sink);
}

} // namespace hicar7::dmsdp::audio
