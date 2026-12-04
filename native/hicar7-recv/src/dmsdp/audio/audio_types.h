// SPDX-License-Identifier: GPL-3.0-only
// dmsdp 音频侧的**与平台无关**的词汇：编码/传输/字节序、出声通道、多音频总线、一包音频、分帧结论。
//
// 派生自 OpenHC (GPL-3.0-only) core/dmsdp/audio/{AudioStream.kt, AudioRouting.kt, AudioFocusMessages.kt}。
// 与上游的差异（见 docs/audio.md）：
//   · 上游的 `AudioEvent` 密封类属于"音频数据会话"（开会话端口、发 SETUP、处理应答），那一层与平台 I/O 相关，
//     本轮不移植；这里只保留拆包器需要的出口（分帧/未知/包/诊断）。
//   · 上游 `AudioPacket.data` 是 ByteArray，这里是指向拆包器缓冲的指针 + 偏移：**只在回调期间有效**，
//     要留到回调之后用 `copy_payload()`（与上游语义一致，省一次拷贝）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "common/bytes.h"

namespace hicar7::dmsdp::audio {

using common::Bytes;

// ── 编码 / 传输 / 字节序（AudioStream.kt:9-30）

enum class AudioTransport { TCP, UDP, FILLP };
enum class AudioCodec { PCM, AAC };

// 16 位 PCM 的字节序；判断出来之前按小端放。
// 名字不用 LITTLE_ENDIAN/BIG_ENDIAN：这两个是 glibc <endian.h> 的宏，会撞。
enum class PcmByteOrder { UNDECIDED, LITTLE, BIG };

const char* to_string(AudioTransport transport);
const char* to_string(AudioCodec codec);
const char* to_string(PcmByteOrder order);

// ── 出声通道（AudioFocusMessages.kt:17-49 的 AudioRoute）

enum class AudioRoute { MEDIA, NAVIGATION, VOICE, CALL, RINGTONE };

const char* to_string(AudioRoute route);

// 用途号与安卓 USAGE_* 相同；0 与其他值 → nullopt。
std::optional<AudioRoute> route_of_usage(int usage);

constexpr int USAGE_MEDIA = 1;
constexpr int USAGE_CALL = 2;
constexpr int USAGE_CALL_SIGNALLING = 3;
constexpr int USAGE_RINGTONE = 6;
constexpr int USAGE_NAVIGATION = 12;
constexpr int USAGE_GAME = 14;

// ── 多音频总线（AudioRouting.kt:11-55 的 AudioBus）
//
// SSRC 低 12 位是 1000 + 路号；高 16 位是用途号（0 表示没带）；第 12～15 位是附加标志，不属于路号。
struct AudioBus {
  static constexpr int UNKNOWN = -1;
  static constexpr int MUSIC = 8;
  static constexpr int SPLIT = 0;

  // 分路用的源编号：SSRC 低 12 位。
  static std::int64_t key_of(std::int64_t ssrc);
  // 路号：SSRC 低 12 位减 1000，不在约定范围时 UNKNOWN。
  static int of(std::int64_t ssrc);
  // 用途号：SSRC 高 16 位。
  static int usage_of(std::int64_t ssrc);
  // 一路的编号：不带包尾路号时是 key_of(ssrc)，带的时候是 1000 + 包尾路号（都只留低 12 位）。
  static std::int64_t lane(std::int64_t ssrc, std::int64_t trailer_bus);
  static int of_lane(std::int64_t lane);
  static std::string label(int bus);
  static std::string lane_label(std::int64_t lane);
};

// ── 一次音频数据会话的参数（AudioStream.kt:33-54）

struct AudioStreamInfo {
  // 控制连接上的声音（不走音频数据连接）用的「数据会话」号。
  static constexpr const char* CONTROL_SESSION_ID = "control";

  std::string data_session_id;
  int sample_rate = 0;
  int channels = 0;
  int bits_per_sample = 0;
  std::optional<int> requested_codec;  // 手机在 ParaAudio 里写的 Codec
  AudioCodec codec = AudioCodec::PCM;  // 车机要求的编码（实际以载荷判断为准）
  AudioTransport transport = AudioTransport::TCP;
  std::string parameters;

  std::string to_string() const;
};

// ── 拆出的一包音频（AudioStream.kt:61-123）
//
// [data]/[offset]/[length] 指向拆包器的缓冲，**只在回调期间有效**。
struct AudioPacket {
  const AudioStreamInfo* stream = nullptr;
  int sequence = 0;
  std::int64_t timestamp = 0;
  std::int64_t ssrc = 0;
  int payload_type = 0;
  bool marker = false;
  const std::uint8_t* data = nullptr;
  std::size_t offset = 0;
  std::size_t length = 0;
  PcmByteOrder byte_order = PcmByteOrder::UNDECIDED;
  bool playable = true;
  AudioCodec codec = AudioCodec::PCM;
  int bus = AudioBus::UNKNOWN;
  std::int64_t lane = 0;
  int usage = 0;
  AudioRoute route = AudioRoute::MEDIA;

  Bytes copy_payload() const;
  std::string to_string() const;
};

// ── 分帧识别的结论（AudioStream.kt:129-170）

struct AudioFraming {
  std::string frame;             // 帧头格式，例如「4 字节大端长度」
  bool frame_encrypted = false;  // 整帧是 IV16 ‖ AES-CTR 密文
  bool payload_encrypted = false;
  AudioCodec payload_codec = AudioCodec::PCM;
  int leading_frames = 0;  // 第一个 RTP 包之前跳过的、帧头合法但内容不是 RTP 的帧数
  int payload_type = 0;
  std::int64_t ssrc = 0;
  std::string rtp_header;                 // 头部标志原值（CC/X/P）
  std::vector<int> payload_lengths;       // 识别时前几包的载荷长度
  bool playable = true;
  Bytes head;          // 连接上最早的至多 32 个原始字节
  Bytes payload_head;  // 第一包载荷（解密后）的前至多 32 字节

  std::string to_string() const;
};

// ── 平台无关的出口："一帧音频交给谁放"
//
// **真正的播放不在这里**（M0 已定：车机无 PulseAudio → 直写 ALSA，见 docs/audio.md §3/§6）。
// 拆包器只把帧交给实现者；实现者负责声音落地。回调在协议线程上同步调用，不要阻塞。
class PhoneAudioFocus;   // 前向声明（焦点消息的完整定义在 audio_focus.h）

class AudioSink {
public:
  virtual ~AudioSink() = default;
  // 一包音频。packet 与其载荷只在回调期间有效（要留就 copy_payload）。
  virtual void on_audio_packet(const AudioPacket& packet) = 0;
  // 手机焦点消息（module 4）：实现者据此调每路增益/静音。默认什么都不做（出声音的实现才关心）。
  virtual void on_focus(const PhoneAudioFocus& /*focus*/) {}
  virtual std::string describe() const { return "AudioSink(播放实现待 M0)"; }
};

} // namespace hicar7::dmsdp::audio
