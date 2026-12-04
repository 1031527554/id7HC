// SPDX-License-Identifier: GPL-3.0-only
// 音频数据连接的拆包：TCP 字节流 → 帧 → RTP → 载荷（**纯逻辑，与平台无关**）。
//
// 派生自 OpenHC (GPL-3.0-only) core/dmsdp/audio/AudioDepacketizer.kt（825 行）。
//
// 这条连接上的分帧还没有确定的说法，所以先**识别**：按 FrameKind 里的几种帧头、每种再分「帧内直接是 RTP」
// 和「帧内是 IV16 ‖ AES-128-CTR 密文、解开才是 RTP」，逐个试。RTP 版本位只有 2 位，随机数据一帧命中的概率是
// 四分之一，所以要**同一路（同一个 SSRC）连续 LOCK_PACKETS 个 RTP 包**都满足（帧长首尾相接、版本是 2、
// 载荷类型不变、序号逐个加一）才算认出来。中间夹着的 RTCP 包不打断判断。
//
// **有意不按"格式不对就抛异常"处理**：声音是附带的功能，它的数据对不上不能连累投屏。识别不出来或之后失步都转成
// 原始模式（出一条诊断，之后只靠上层的原始字节回调交出数据）。单个坏帧只计数、跳过。
//
// 不是线程安全的；只在协议线程上用。
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "common/aes_ctr.h"
#include "common/bytes.h"
#include "common/receive_buffer.h"
#include "dmsdp/audio/audio_types.h"

namespace hicar7::dmsdp::audio {

constexpr int NEED_MORE = -1;
constexpr int INVALID = -2;

// ── 候选的帧头格式（帧体长度都不含帧头本身）

enum class FrameKind { LENGTH32, LENGTH16, CONTROL, INTERLEAVED };

constexpr int FRAME_KIND_COUNT = 4;
const char* frame_kind_label(FrameKind kind);
int frame_kind_header_bytes(FrameKind kind);
// 从 data[at] 起算帧体长度：帧头还不全返回 NEED_MORE，帧头不合法返回 INVALID。
int frame_kind_body_length(FrameKind kind, const std::uint8_t* data, std::size_t at, std::size_t end);
constexpr long FRAME_MAX_BODY = 64L * 1024;

// ── ADTS 头的粗判（ISO/IEC 13818-7）

struct Adts {
  static bool looks_like(const std::uint8_t* data, std::size_t offset, std::size_t length);
  // 像 ADTS 头时返回头里的帧长，否则返回 -1。
  static int frame_length(const std::uint8_t* data, std::size_t offset, std::size_t length);
};

// ── 按 RFC 3550 解析的 RTP 头（也认 RTCP）

class RtpView {
public:
  static constexpr std::size_t FIXED_HEADER = 12;
  static constexpr std::size_t MIN_RTCP = 8;

  bool parse(const std::uint8_t* data, std::size_t start, std::size_t end);

  const std::uint8_t* data = nullptr;  // 解析时用的数组
  std::size_t data_size = 0;           // 该数组的总长度（解密时要传上限）
  bool is_rtcp = false;
  int payload_type = 0;
  bool marker = false;
  int sequence = 0;
  std::int64_t timestamp = 0;
  std::int64_t ssrc = 0;
  std::size_t payload_start = 0;
  std::size_t payload_end = 0;

  std::string describe_header() const;

private:
  int csrc_count_ = 0;
  bool extension_ = false;
  int extension_length_ = 0;
  bool padding_ = false;
};

// ── 载荷前面的 12 字节头

struct PayloadHeader {
  static constexpr std::size_t SIZE = 12;
  static constexpr std::size_t MAX_TRAILER = 16;       // 头后实际字节数比声明多出的上限
  static constexpr std::size_t TRAILER_BUS_BYTES = 4;  // 包尾路号占的字节数

  static int pcm_length(const std::uint8_t* data, std::size_t offset, std::size_t length);
  static int adts_length(const std::uint8_t* data, std::size_t offset, std::size_t length);
  static std::int64_t trailer_bus(const std::uint8_t* data, std::size_t offset, std::size_t length);
  static int declared_field(const std::uint8_t* data, std::size_t offset);

private:
  static int declared_length(const std::uint8_t* data, std::size_t offset, std::size_t length);
};

// ── 16 位 PCM 的粗判断（按同声道相邻采样的平均绝对差）

struct PcmProbe {
  static constexpr int MIN_DELTAS = 64;
  static constexpr double NOISE_LEVEL = 13000.0;

  static double mean_abs_delta(const std::uint8_t* data, std::size_t offset, std::size_t length,
                               int channels, bool big_endian);
  static bool can_judge(std::size_t length, int channels);
  static bool looks_like_pcm(const std::uint8_t* data, std::size_t offset, std::size_t length,
                             int channels);
  static int sample(const std::uint8_t* data, std::size_t offset, std::size_t index, bool big_endian);
};

// ── 逐包累计两种字节序的平均绝对差，攒够且差距明显时下结论

class ByteOrderDetector {
public:
  explicit ByteOrderDetector(int channels) : channels_(channels) {}
  // 返回 true 表示这一次刚下结论。
  bool offer(const std::uint8_t* data, std::size_t offset, std::size_t length);
  PcmByteOrder order() const { return order_; }

private:
  int channels_;
  PcmByteOrder order_ = PcmByteOrder::UNDECIDED;
  double little_ = 0.0;
  double big_ = 0.0;
  std::int64_t deltas_ = 0;
};

// ── 拆包器

class AudioDepacketizer {
public:
  // 出口：与上游同名四个回调。都在协议线程上同步调用，不要阻塞。
  class Output {
  public:
    virtual ~Output() = default;
    virtual void on_framing(const AudioFraming& framing) = 0;
    virtual void on_unknown(const std::string& reason, const Bytes& head) = 0;
    virtual void on_packet(const AudioPacket& packet) = 0;
    virtual void on_note(const std::string& message) = 0;
  };

  // 连续这么多个 RTP 包对得上才算认出分帧。
  static constexpr int LOCK_PACKETS = 3;
  // 第一个 RTP 包之前最多跳过几个内容不是 RTP 的帧。
  static constexpr int MAX_LEADING = 2;
  // 识别期间最多容许几路（随机数据每帧都像新的一路，很快超限）。
  static constexpr int MAX_LANES = 4;
  // 认出来之后最多分开记几路的序号（本机限制）。
  static constexpr int MAX_TRACKED_LANES = 16;
  // 识别窗口（本机限制）。
  static constexpr std::size_t DETECT_LIMIT = 256 * 1024;
  static constexpr std::size_t HEAD_BYTES = 32;

  AudioDepacketizer(common::AesCtr& cipher, const AudioStreamInfo& stream, Output& out);
  ~AudioDepacketizer();

  AudioDepacketizer(const AudioDepacketizer&) = delete;
  AudioDepacketizer& operator=(const AudioDepacketizer&) = delete;

  void feed(const std::uint8_t* data, std::size_t size, std::size_t offset, std::size_t length);
  void feed(const Bytes& data) { feed(data.data(), data.size(), 0, data.size()); }
  // 连接结束（被关或出错）：还在识别就按已有数据下结论，残留的半帧只记一笔。
  void finish();

  // 序号逐个加一；65535 之后回到 0，也接受 64999 之后回到 0（投屏视频流就是这样回绕的）。
  static bool is_next_sequence(int previous, int next);

  // ── 统计与结论（上游同名成员）
  std::int64_t bytes = 0;
  std::int64_t packets = 0;
  std::int64_t rtcp_packets = 0;
  std::int64_t sequence_gaps = 0;
  std::int64_t bad_frames = 0;
  std::int64_t pcm_headers_stripped = 0;
  std::int64_t pcm_without_header = 0;
  std::int64_t aac_headers_stripped = 0;
  std::int64_t trailer_bus_packets = 0;
  std::string conclusion = "没有收到数据";

  PcmByteOrder pcm_byte_order() const { return byte_order_.order(); }
  // 各路收到的包数，一句话（给汇总用）。
  std::string streams() const;

private:
  enum class Mode { DETECTING, STREAMING, RAW };

  struct Lane {
    std::int64_t ssrc = -1;
    int payload_type = -1;
    int last_sequence = -1;
    std::vector<std::pair<std::size_t, std::size_t>> frames;  // (帧体位置, 帧体长度)
  };

  struct LaneStats {
    int last_sequence = 0;
    std::int64_t key = 0;
    std::int64_t packets = 1;
    bool key_change_noted = false;
  };

  // 已记账的一路（按**出现顺序**保存，和上游 LinkedHashMap 一致：汇总里的顺序可复现）。
  struct TrackedLane {
    std::int64_t lane = 0;
    LaneStats stats;
  };

  // 一种候选分帧的识别进度。增量推进：每次只看新到的完整帧，不从头重算。
  struct Trial {
    FrameKind frame = FrameKind::LENGTH32;
    bool sealed = false;
    std::size_t position = 0;
    int leading = 0;
    int rtcp = 0;
    std::vector<std::pair<std::size_t, std::size_t>> rtp_frames;
    std::vector<Lane> lanes;
    std::optional<std::string> rejection;

    bool locked() const;
    const Lane* locking_lane() const;
    std::string label() const;
    void advance(AudioDepacketizer& owner);
  };

  void detect(bool final_pass);
  void give_up(const std::string& reason);
  void lock(Trial& trial);
  void decide_payload(const std::vector<Bytes>& payloads);
  std::optional<Bytes> decrypt_payload_copy(const std::uint8_t* data, std::size_t offset,
                                            std::size_t length) const;
  void drain();
  void on_frame(Trial& trial, const std::uint8_t* data, std::size_t body_at, std::size_t body_length);
  void track_lane(std::int64_t lane, std::int64_t ssrc, int sequence, std::int64_t trailer_bus);
  void on_trailer_bus(const std::uint8_t* payload, std::size_t from, std::size_t length);
  void on_pcm_header(const std::uint8_t* payload, std::size_t from);
  void on_aac_header();
  bool parse_frame(const std::uint8_t* data, std::size_t body_at, std::size_t body_length, bool sealed);
  void keep_head(const std::uint8_t* data, std::size_t offset, std::size_t length);
  void note(const std::string& message);
  void note_limited(const std::string& message);

  common::AesCtr& cipher_;
  const AudioStreamInfo& stream_;
  Output& out_;

  common::ReceiveBuffer buffer_;
  Mode mode_ = Mode::DETECTING;
  std::vector<Trial> trials_;
  Trial* plan_ = nullptr;
  bool payload_encrypted_ = false;
  bool playable_ = true;
  AudioCodec payload_codec_ = AudioCodec::PCM;
  int leading_skipped_ = 0;
  bool odd_pcm_noted_ = false;
  bool pcm_trailer_noted_ = false;
  bool trailer_length_noted_ = false;
  std::int64_t notes_ = 0;

  Bytes head_;
  Bytes frame_scratch_;
  Bytes payload_scratch_;
  std::uint8_t iv_[common::AesCtr::IV_BYTES] = {0};
  RtpView rtp_;
  AudioPacket packet_;
  ByteOrderDetector byte_order_;
  std::vector<TrackedLane> lanes_;
  std::int64_t untracked_packets_ = 0;
};

// 把拆包器的出口接到 `AudioSink`（"这一帧交给谁放"）。真正的播放实现等 M0 音频结论。
class SinkOutput : public AudioDepacketizer::Output {
public:
  explicit SinkOutput(AudioSink& sink) : sink_(&sink) {}
  void on_framing(const AudioFraming&) override {}
  void on_unknown(const std::string&, const Bytes&) override {}
  void on_packet(const AudioPacket& packet) override { sink_->on_audio_packet(packet); }
  void on_note(const std::string&) override {}

private:
  AudioSink* sink_;
};

} // namespace hicar7::dmsdp::audio
