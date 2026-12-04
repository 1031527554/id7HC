// SPDX-License-Identifier: GPL-3.0-only
// 麦克风数据会话的**编码与数据模型**。逐条镜像上游 OpenHC
// `core/dmsdp/audio/MicStream.kt`（GPL-3.0-only）✓ —— 会话流程（MicSession）用的就是这里的类型。
//
// 为什么先做这一层：它自包含、可离线测 ✓，而且把"手机要什么、我们声明什么、20ms 一块多大"
// 这些**协议事实**钉死；之后接会话/通道时就不会边写边猜 ✗。
//
// 两个容易搞错的点（上游注释里专门警告过）：
//   · **两套 Codec 编号**：手机在 `ParaAudio`/`AudioParameter` 里写 0=AAC、1=PCM；
//     而**车机**在 OPTIONS 的 `Codec` 头里写 1=压缩、0=PCM（`compressed_flag` ✓）。
//   · 声明 16kHz 单声道时，手机算出来「采样率×声道×位深 ≤ 520000」会自动改用 **PCM** ✓。
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace hicar7::dmsdp::audio {

/** 手机侧的编码编号（`ParaAudio`/`AudioParameter` 里的 Codec 值）。 */
enum class MicCodec { AAC, PCM };

/** 从手机给的编号取编码；不认识返回 nullopt（调用方按"不支持"处理，别猜 ✗）。 */
bool mic_codec_from_para(int value, MicCodec* out);

/** 车机在 OPTIONS 的 `Codec` 头里该写的值：压缩写 1、PCM 写 0。 */
int mic_codec_compressed_flag(MicCodec codec);

const char* mic_codec_label(MicCodec codec);   // "AAC" / "PCM"

/** 车机向手机声明的麦克风能力（= 服务属性 `2102` 的 JSON 文本）。 */
struct MicProfile {
  int sample_rate = 16000;      // 8000..48000
  int channels = 1;             // 1..2
  bool pcm_only = true;         // true ⇒ codecs 里只列 PCM

  /** 校验（越界抛 RangeError，对应上游 `require` ✓）。 */
  void validate() const;

  /** 2102 的值（JSON 文本，形状与扬声器能力相同）。 */
  std::string json() const;

  /** 16kHz 单声道 16 位、只给 PCM：通话与语音识别够用，手机一定落到 PCM ✓。 */
  static MicProfile pcm_16k_mono();
};

/** 一次麦克风数据会话的参数（手机在 `ParaAudio` 或之后的 `AudioParameter` 里给）。 */
struct MicParameters {
  std::string data_session_id;   // 手机给的 DataSessionID，原样文本
  int sample_rate = 0;
  int channels = 1;
  int bits_per_sample = 16;      // 本机只送 16 位
  MicCodec codec = MicCodec::PCM;
  std::string parameters;        // `ParaAudio` 原文（只有采样参数，不含标识）

  /** 一个采样帧（所有声道）的字节数。 */
  int frame_bytes() const { return channels * bits_per_sample / 8; }

  /** 20ms 一块 PCM 的字节数（车机每 20ms 送一次 ⇒ 每秒 50 块 ✓）。 */
  int chunk_bytes() const { return sample_rate / kChunksPerSecond * frame_bytes(); }

  /** 采样参数（不看数据会话号）是否相同。 */
  bool same_format(const MicParameters& other) const;

  /** 一行中文摘要（可直接写日志；不含密钥与设备标识 ✓）。 */
  std::string to_string() const;

  static constexpr int kChunksPerSecond = 50;
};

/** 一次麦克风数据会话为什么结束。 */
enum class MicEndReason {
  kPeerTeardown,     // 手机拆除
  kReplaced,         // 手机开了新的麦克风会话
  kPeerClosed,       // 手机关掉了麦克风连接
  kListenFailed,     // 车机开不了端口
  kSessionClosed,    // 整个连接结束
};

const char* mic_end_reason_label(MicEndReason reason);

/** 一次麦克风数据会话的统计，结束时随 `Stopped` 事件给出。 */
struct MicSummary {
  std::string data_session_id;
  int server_port = 0;        // 回给手机的数据端口；0 = 没回过 200
  bool connected = false;
  std::uint64_t packets = 0;  // 送出的 RTP 包数
  std::uint64_t bytes = 0;    // 线上字节数（含帧头、IV）
  std::uint64_t audio_millis = 0;   // 送出的声音时长（按采样数算）
  std::uint64_t dropped = 0;        // 连接没建立或格式对不上而丢掉的声音块数

  std::string to_string() const;
};

/** 状态变化与诊断（一个事件 = 一种 kind + 相关字段；`Note` 用于不影响流程的信息）。 */
struct MicEvent {
  enum class Kind {
    kRequested,           // 手机要用车机麦克风（触发 OPTIONS），已回 200 并发出能力协商
    kSetupReceived,       // 手机发来 SETUP（带它的收端端口），车机正在开数据端口
    kSetupAnswered,       // 数据端口开好、200 已回，等手机连入
    kStarted,             // 手机连上了数据端口：开始采集、推流
    kParametersChanged,   // 手机改了采样参数：之后按新参数送
    kStopped,             // 数据会话结束：停止采集
    kNote,                // 不影响流程的信息
  };

  Kind kind = Kind::kNote;
  MicParameters parameters;                 // kNote 时可能为空（用 has_parameters 判断）
  bool has_parameters = false;
  int client_port = 0;                      // kSetupReceived
  int server_port = 0;                      // kSetupAnswered
  std::vector<std::pair<std::string, std::string>> headers;   // kSetupReceived
  MicEndReason reason = MicEndReason::kSessionClosed;         // kStopped
  MicSummary summary;                                          // kStopped
  std::string message;                                         // kNote

  /** 一行中文，可直接写日志（不含密钥与设备标识 ✓）。 */
  std::string to_string() const;
};

/** 把头部列成一行（每个值至多 200 字符），给诊断用。 */
std::string describe_headers(const std::vector<std::pair<std::string, std::string>>& headers);

/** 会话交给上层的出口（协议线程上同步调用；回调里别阻塞——采集要在自己的线程上开 ✓）。 */
class MicStreamListener {
public:
  virtual ~MicStreamListener() = default;
  virtual void on_mic_event(const MicEvent& event) { (void)event; }
};

} // namespace hicar7::dmsdp::audio
