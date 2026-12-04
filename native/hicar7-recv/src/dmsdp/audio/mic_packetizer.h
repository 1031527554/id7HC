// SPDX-License-Identifier: GPL-3.0-only
// 车机麦克风的**上行打包**：一块声音 → 若干 RTP 包 → 每包加密成一帧。
// 逐字节镜像上游 OpenHC `core/dmsdp/audio/MicPacketizer.kt`（GPL-3.0-only）✓，外壳与手机发来的
// 媒体声音**相同**（我们的下行 `audio_depacketizer` 解的就是同一个壳 ⇒ 可用它做往返验证 ✓）。
//
// ```
// 帧  = 0xAB ‖ 长度 BE16 ‖ IV16 ‖ AES-128-CTR(会话密钥, IV)(RTP 包)     长度 = 16 + RTP 包长
// RTP = 0x80 ‖ PT（最高位是 marker）‖ 序号 BE16 ‖ 时间戳 BE32 ‖ SSRC BE32 ‖ 载荷
// ```
// · SSRC 固定 `0x0000044C`：低 12 位是流号 1100（**录音流**），高 16 位用途为 0；
// · 时间戳是 90kHz，**由调用方给**（同一块声音的各片共用一个）；序号每包加一、16 位回绕；
// · PCM（PT 0）：16 位小端交错样本，一块最多 4096 字节；每片 ≤1024 字节，前面带 12 字节分片头
//   （[1]=分片位置 1 首/2 中/3 尾、[4..5]=分片序号 BE、[10..11]=本片字节数 BE）；**最后一片置 marker**；
// · AAC（PT 96）：一个带 ADTS 头的编码帧一个包，置 marker；上限 1472 字节（手机端每帧最多读 1500 含 IV）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "common/aes_ctr.h"
#include "common/bytes.h"

namespace hicar7::dmsdp::audio {

class MicPacketizer {
public:
  MicPacketizer(const common::AesCtr& cipher, common::RandomSource& random)
      : cipher_(&cipher), random_(&random) {}

  static constexpr std::uint32_t SSRC = 0x0000044Cu;   // 录音流：流号 1100（0x44C），用途 0
  static constexpr int PT_PCM = 0;
  static constexpr int PT_AAC = 96;

  static constexpr std::size_t RTP_HEADER = 12;
  static constexpr std::size_t PCM_HEADER = 12;
  static constexpr std::size_t PCM_FRAGMENT = 1024;     // 每片至多这么多**数据**字节
  static constexpr std::size_t MAX_PCM_BUFFER = 4096;   // 一块 PCM 的上限
  static constexpr std::size_t MAX_SEALED = 1500;       // 手机收端每帧至多读这么多（含 IV）
  static constexpr std::size_t MAX_AAC_FRAME =
      MAX_SEALED - common::AesCtr::IV_BYTES - RTP_HEADER;   // = 1472

  static constexpr std::uint8_t FRAME_ENCRYPTED = 0xAB;
  static constexpr std::size_t FRAME_HEADER = 3;

  static constexpr std::uint8_t POSITION_FIRST = 1;
  static constexpr std::uint8_t POSITION_MIDDLE = 2;
  static constexpr std::uint8_t POSITION_LAST = 3;

  /** 一块 PCM（1..MAX_PCM_BUFFER 字节）打成若干帧，按顺序写到连接上即可。
      参数越界/超限抛 `common::RangeError`（与上游 `require` 对应 ✓）。
      `timestamp` = 这块第一个采样的 90kHz 时间戳（低 32 位）。 */
  std::vector<common::Bytes> pcm(const std::uint8_t* data, std::size_t size, std::size_t offset,
                                 std::size_t length, std::uint32_t timestamp);

  /** 一个 AAC 帧（1..MAX_AAC_FRAME 字节，带 ADTS 头）打成一帧。 */
  common::Bytes aac(const std::uint8_t* data, std::size_t size, std::size_t offset,
                    std::size_t length, std::uint32_t timestamp);

  std::uint64_t packets() const { return packets_; }
  /** 送出的**线上字节数**（含 3 字节帧头与 IV）。 */
  std::uint64_t bytes() const { return bytes_; }
  std::uint16_t next_sequence() const { return sequence_; }

private:
  /** 写 RTP 头（会推进序号）。 */
  void write_rtp_header(std::uint8_t* target, int payload_type, bool marker,
                        std::uint32_t timestamp);
  /** `0xAB ‖ 长度 ‖ IV ‖ 密文`（长度 = 16 + length）。 */
  common::Bytes seal(const std::uint8_t* source, std::size_t length);

  const common::AesCtr* cipher_;
  common::RandomSource* random_;
  std::uint16_t sequence_ = 0;
  std::uint64_t packets_ = 0;
  std::uint64_t bytes_ = 0;
};

} // namespace hicar7::dmsdp::audio
