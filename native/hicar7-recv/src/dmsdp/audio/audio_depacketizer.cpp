// SPDX-License-Identifier: GPL-3.0-only
#include "dmsdp/audio/audio_depacketizer.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace hicar7::dmsdp::audio {
namespace {

constexpr std::size_t MAX_NOTES = 20;
constexpr std::size_t HEADER_SAMPLES = 3;
constexpr std::int64_t HEADER_SAMPLE_EVERY = 500;
constexpr std::size_t INITIAL_BUFFER = 16 * 1024;
constexpr std::size_t MIN_BODY = RtpView::MIN_RTCP;

int be16(const std::uint8_t* data, std::size_t at) {
  return (static_cast<int>(data[at]) << 8) | static_cast<int>(data[at + 1]);
}

std::int64_t be32(const std::uint8_t* data, std::size_t at) {
  return (static_cast<std::int64_t>(data[at]) << 24) | (static_cast<std::int64_t>(data[at + 1]) << 16) |
         (static_cast<std::int64_t>(data[at + 2]) << 8) | static_cast<std::int64_t>(data[at + 3]);
}

std::string hex_range(const std::uint8_t* data, std::size_t offset, std::size_t length) {
  Bytes view(data + offset, data + offset + length);
  return common::to_hex(view);
}

} // namespace

// ── FrameKind

const char* frame_kind_label(FrameKind kind) {
  switch (kind) {
  case FrameKind::LENGTH32: return "4 字节大端长度";
  case FrameKind::LENGTH16: return "2 字节大端长度";
  case FrameKind::CONTROL: return "标志 00/AB + 2 字节大端长度";
  case FrameKind::INTERLEAVED: return "'$' + 通道号 + 2 字节大端长度";
  }
  return "?";
}

int frame_kind_header_bytes(FrameKind kind) {
  switch (kind) {
  case FrameKind::LENGTH32: return 4;
  case FrameKind::LENGTH16: return 2;
  case FrameKind::CONTROL: return 3;
  case FrameKind::INTERLEAVED: return 4;
  }
  return 0;
}

int frame_kind_body_length(FrameKind kind, const std::uint8_t* data, std::size_t at, std::size_t end) {
  const std::size_t header = static_cast<std::size_t>(frame_kind_header_bytes(kind));
  switch (kind) {
  case FrameKind::LENGTH32: {
    if (end - at < header) return NEED_MORE;
    const std::int64_t length = be32(data, at);
    return (length < static_cast<std::int64_t>(MIN_BODY) || length > FRAME_MAX_BODY) ? INVALID : static_cast<int>(length);
  }
  case FrameKind::LENGTH16: {
    if (end - at < header) return NEED_MORE;
    const int length = be16(data, at);
    return length < static_cast<int>(MIN_BODY) ? INVALID : length;
  }
  case FrameKind::CONTROL: {
    if (end - at < header) return NEED_MORE;
    const int flag = data[at];
    if (flag != 0x00 && flag != 0xAB) return INVALID;
    const int length = be16(data, at + 1);
    return length < static_cast<int>(MIN_BODY) ? INVALID : length;
  }
  case FrameKind::INTERLEAVED: {
    if (end - at < 1) return NEED_MORE;
    if (data[at] != '$') return INVALID;
    if (end - at < header) return NEED_MORE;
    const int length = be16(data, at + 2);
    return length < static_cast<int>(MIN_BODY) ? INVALID : length;
  }
  }
  return INVALID;
}

// ── Adts

int Adts::frame_length(const std::uint8_t* data, std::size_t offset, std::size_t length) {
  constexpr std::size_t HEADER = 7;
  constexpr std::size_t HEADER_WITH_CRC = 9;
  constexpr int MAX_SAMPLE_RATE_INDEX = 12;
  if (length < HEADER) return -1;
  const auto u8 = [&](std::size_t i) { return static_cast<int>(data[offset + i]); };
  if (u8(0) != 0xFF || (u8(1) & 0xF6) != 0xF0) return -1;
  const std::size_t header = (u8(1) & 0x01) != 0 ? HEADER : HEADER_WITH_CRC;
  if (((u8(2) >> 2) & 0x0F) > MAX_SAMPLE_RATE_INDEX) return -1;
  const int frame_length = ((u8(3) & 0x03) << 11) | (u8(4) << 3) | (u8(5) >> 5);
  const bool in_range = frame_length >= static_cast<int>(header) && frame_length <= static_cast<int>(length);
  return in_range ? frame_length : -1;
}

bool Adts::looks_like(const std::uint8_t* data, std::size_t offset, std::size_t length) {
  return frame_length(data, offset, length) >= 0;
}

// ── RtpView

bool RtpView::parse(const std::uint8_t* data_in, std::size_t start, std::size_t end) {
  constexpr int RTCP_FIRST = 200;
  constexpr int RTCP_LAST = 204;
  const std::size_t n = end - start;
  if (n < MIN_RTCP) return false;
  const int b0 = data_in[start];
  if ((b0 >> 6) != 2) return false;
  const int b1 = data_in[start + 1];
  data = data_in;
  data_size = end;
  if (b1 >= RTCP_FIRST && b1 <= RTCP_LAST) {
    if ((static_cast<std::size_t>(be16(data_in, start + 2)) + 1) * 4 > n) return false;
    is_rtcp = true;
    payload_type = b1;
    return true;
  }
  if (n < FIXED_HEADER) return false;
  is_rtcp = false;
  marker = (b1 & 0x80) != 0;
  payload_type = b1 & 0x7F;
  sequence = be16(data_in, start + 2);
  timestamp = be32(data_in, start + 4);
  ssrc = be32(data_in, start + 8);
  csrc_count_ = b0 & 0x0F;
  extension_ = (b0 & 0x10) != 0;
  padding_ = (b0 & 0x20) != 0;
  extension_length_ = 0;
  std::size_t header = FIXED_HEADER + 4 * static_cast<std::size_t>(csrc_count_);
  if (header > n) return false;
  if (extension_) {
    if (header + 4 > n) return false;
    extension_length_ = be16(data_in, start + header + 2);
    header += 4 + 4 * static_cast<std::size_t>(extension_length_);
    if (header > n) return false;
  }
  std::size_t payload_length = n - header;
  if (padding_) {
    const int padding = data_in[end - 1];
    if (padding == 0 || static_cast<std::size_t>(padding) > payload_length) return false;
    payload_length -= static_cast<std::size_t>(padding);
  }
  if (payload_length == 0) return false;
  payload_start = start + header;
  payload_end = payload_start + payload_length;
  return true;
}

std::string RtpView::describe_header() const {
  std::string out = "CC=" + std::to_string(csrc_count_) + "，X=" + (extension_ ? "1" : "0");
  if (extension_) {
    out += "（扩展长度字段=" + std::to_string(extension_length_) + "，按 32 位字计）";
  }
  out += "，P=" + std::string(padding_ ? "1" : "0");
  return out;
}

// ── PayloadHeader

int PayloadHeader::declared_length(const std::uint8_t* data, std::size_t offset, std::size_t length) {
  if (length <= SIZE) return -1;
  if (data[offset] != 0 || data[offset + 1] < 1 || data[offset + 1] > 3) return -1;
  const int declared = be16(data, offset + SIZE - 2);
  const std::size_t rest = length - SIZE;
  if (declared < 0) return -1;
  const std::size_t declared_size = static_cast<std::size_t>(declared);
  return (declared_size <= rest && rest - declared_size <= MAX_TRAILER) ? declared : -1;
}

int PayloadHeader::pcm_length(const std::uint8_t* data, std::size_t offset, std::size_t length) {
  const int declared = declared_length(data, offset, length);
  return (declared > 0 && declared % 2 == 0) ? declared : -1;
}

int PayloadHeader::adts_length(const std::uint8_t* data, std::size_t offset, std::size_t length) {
  const int declared = declared_length(data, offset, length);
  if (declared <= 0) return -1;
  return Adts::frame_length(data, offset + SIZE, static_cast<std::size_t>(declared)) == declared
             ? declared
             : -1;
}

std::int64_t PayloadHeader::trailer_bus(const std::uint8_t* data, std::size_t offset,
                                        std::size_t length) {
  if (length < SIZE + TRAILER_BUS_BYTES) return -1;
  if (data[offset] != 0 || data[offset + 1] < 1 || data[offset + 1] > 3) return -1;
  if (data[offset + 2] != 1 || data[offset + 3] == 0) return -1;
  const std::size_t at = offset + length - TRAILER_BUS_BYTES;
  std::int64_t value = 0;
  for (int i = static_cast<int>(TRAILER_BUS_BYTES) - 1; i >= 0; --i) {
    value = (value << 8) | static_cast<std::int64_t>(data[at + static_cast<std::size_t>(i)]);
  }
  return value;
}

int PayloadHeader::declared_field(const std::uint8_t* data, std::size_t offset) {
  return be16(data, offset + SIZE - 2);
}

// ── PcmProbe

int PcmProbe::sample(const std::uint8_t* data, std::size_t offset, std::size_t index, bool big_endian) {
  const int a = data[offset + 2 * index];
  const int b = data[offset + 2 * index + 1];
  return big_endian ? ((a << 8) | (b & 0xFF)) : ((b << 8) | (a & 0xFF));
}

double PcmProbe::mean_abs_delta(const std::uint8_t* data, std::size_t offset, std::size_t length,
                                int channels, bool big_endian) {
  const std::size_t stride = static_cast<std::size_t>(std::min(std::max(channels, 1), 8));
  const std::size_t samples = length / 2;
  if (samples < stride || samples - stride < static_cast<std::size_t>(MIN_DELTAS)) {
    return std::nan("");
  }
  std::int64_t sum = 0;
  for (std::size_t i = stride; i < samples; ++i) {
    const int current = sample(data, offset, i, big_endian);
    const int previous = sample(data, offset, i - stride, big_endian);
    sum += current > previous ? current - previous : previous - current;
  }
  return static_cast<double>(sum) / static_cast<double>(samples - stride);
}

bool PcmProbe::can_judge(std::size_t length, int channels) {
  const std::size_t stride = static_cast<std::size_t>(std::min(std::max(channels, 1), 8));
  const std::size_t samples = length / 2;
  return samples >= stride && samples - stride >= static_cast<std::size_t>(MIN_DELTAS);
}

bool PcmProbe::looks_like_pcm(const std::uint8_t* data, std::size_t offset, std::size_t length,
                              int channels) {
  const double little = mean_abs_delta(data, offset, length, channels, false);
  if (std::isnan(little)) return true;  // 数据太短不判断，当作像
  const double big = mean_abs_delta(data, offset, length, channels, true);
  return std::min(little, big) < NOISE_LEVEL;
}

// ── ByteOrderDetector

bool ByteOrderDetector::offer(const std::uint8_t* data, std::size_t offset, std::size_t length) {
  constexpr std::int64_t MIN_DELTAS_TO_DECIDE = 4096;
  constexpr double RATIO = 0.5;
  if (order_ != PcmByteOrder::UNDECIDED) return false;
  const double le = PcmProbe::mean_abs_delta(data, offset, length, channels_, false);
  if (std::isnan(le)) return false;
  const double be = PcmProbe::mean_abs_delta(data, offset, length, channels_, true);
  const std::size_t stride = static_cast<std::size_t>(std::min(std::max(channels_, 1), 8));
  const std::size_t samples = length / 2;
  const std::int64_t count = samples > stride ? static_cast<std::int64_t>(samples - stride) : 0;
  little_ += le * static_cast<double>(count);
  big_ += be * static_cast<double>(count);
  deltas_ += count;
  if (deltas_ < MIN_DELTAS_TO_DECIDE || std::max(little_, big_) == 0.0) return false;
  if (little_ < big_ * RATIO) {
    order_ = PcmByteOrder::LITTLE;
    return true;
  }
  if (big_ < little_ * RATIO) {
    order_ = PcmByteOrder::BIG;
    return true;
  }
  return false;
}

// ── AudioDepacketizer

bool AudioDepacketizer::is_next_sequence(int previous, int next) {
  return next == ((previous + 1) & 0xFFFF) || (next == 0 && previous >= 64999);
}

AudioDepacketizer::AudioDepacketizer(common::AesCtr& cipher, const AudioStreamInfo& stream, Output& out)
    : cipher_(cipher), stream_(stream), out_(out), buffer_(INITIAL_BUFFER), byte_order_(stream.channels) {
  packet_.stream = &stream_;
  for (int i = 0; i < FRAME_KIND_COUNT; ++i) {
    const FrameKind kind = static_cast<FrameKind>(i);
    // 「每帧尝试解密」排在前面；同一种帧头下两种解释不会同时连续命中。
    Trial sealed_trial;
    sealed_trial.frame = kind;
    sealed_trial.sealed = true;
    trials_.push_back(std::move(sealed_trial));
    Trial plain_trial;
    plain_trial.frame = kind;
    plain_trial.sealed = false;
    trials_.push_back(std::move(plain_trial));
  }
}

AudioDepacketizer::~AudioDepacketizer() = default;

void AudioDepacketizer::feed(const std::uint8_t* data, std::size_t size, std::size_t offset,
                             std::size_t length) {
  if (offset > size || length > size - offset) throw common::RangeError("范围非法");
  if (length == 0) return;
  bytes += static_cast<std::int64_t>(length);
  keep_head(data + offset, 0, length);
  if (mode_ == Mode::RAW) return;
  buffer_.append(data, size, offset, length);
  if (mode_ == Mode::DETECTING) {
    conclusion = "还没识别出分帧";
    detect(false);
  } else {
    drain();
  }
}

void AudioDepacketizer::finish() {
  if (mode_ == Mode::DETECTING && bytes > 0) detect(true);
  if (mode_ == Mode::STREAMING && buffer_.size() > 0) {
    note("连接结束时留下 " + std::to_string(buffer_.size()) + " 字节不完整的帧");
  }
  buffer_.clear();
}

void AudioDepacketizer::keep_head(const std::uint8_t* data, std::size_t offset, std::size_t length) {
  if (head_.size() >= HEAD_BYTES) return;
  const std::size_t room = HEAD_BYTES - head_.size();
  const std::size_t n = std::min(room, length);
  head_.insert(head_.end(), data + offset, data + offset + n);
}

void AudioDepacketizer::note(const std::string& message) { out_.on_note(message); }

void AudioDepacketizer::note_limited(const std::string& message) {
  notes_ += 1;
  if (notes_ <= static_cast<std::int64_t>(MAX_NOTES)) {
    note(message);
  } else if (notes_ == static_cast<std::int64_t>(MAX_NOTES) + 1) {
    note("拆包的诊断信息太多，后面的不再逐条记录（见结束时的汇总）");
  }
}

bool AudioDepacketizer::Trial::locked() const {
  for (const Lane& lane : lanes) {
    if (lane.frames.size() >= static_cast<std::size_t>(LOCK_PACKETS)) return true;
  }
  return false;
}

const AudioDepacketizer::Lane* AudioDepacketizer::Trial::locking_lane() const {
  const Lane* best = nullptr;
  for (const Lane& lane : lanes) {
    if (best == nullptr || lane.frames.size() > best->frames.size()) best = &lane;
  }
  return best;
}

std::string AudioDepacketizer::Trial::label() const {
  return std::string(frame_kind_label(frame)) + (sealed ? "，整帧解密" : "，帧内明文");
}

void AudioDepacketizer::Trial::advance(AudioDepacketizer& owner) {
  const Bytes& array = owner.buffer_.array();
  while (!rejection.has_value() && !locked()) {
    const std::size_t at = owner.buffer_.start() + position;
    const int frame_number = leading + rtcp + static_cast<int>(rtp_frames.size()) + 1;
    const int body = frame_kind_body_length(frame, array.data(), at, owner.buffer_.end());
    if (body == NEED_MORE) return;
    if (body == INVALID) {
      rejection = "第 " + std::to_string(frame_number) + " 帧的帧头不对";
      return;
    }
    const std::size_t total = static_cast<std::size_t>(frame_kind_header_bytes(frame)) +
                              static_cast<std::size_t>(body);
    if (owner.buffer_.end() - at < total) return;
    const std::size_t body_at = position + static_cast<std::size_t>(frame_kind_header_bytes(frame));
    if (!owner.parse_frame(array.data(), owner.buffer_.start() + body_at,
                           static_cast<std::size_t>(body), sealed)) {
      if (rtp_frames.empty() && leading < MAX_LEADING) {
        leading += 1;
        position += total;
        continue;
      }
      rejection = "第 " + std::to_string(frame_number) + " 帧不是 RTP";
      return;
    }
    if (owner.rtp_.is_rtcp) {
      rtcp += 1;
      position += total;
      continue;
    }
    Lane* lane = nullptr;
    for (Lane& candidate : lanes) {
      if (candidate.ssrc == owner.rtp_.ssrc) {
        lane = &candidate;
        break;
      }
    }
    if (lane == nullptr && lanes.size() >= static_cast<std::size_t>(MAX_LANES)) {
      rejection = "第 " + std::to_string(frame_number) + " 帧又是新的一路（超过 " +
                  std::to_string(MAX_LANES) + " 路）";
      return;
    }
    if (lane == nullptr) {
      Lane created;
      created.ssrc = owner.rtp_.ssrc;
      created.payload_type = owner.rtp_.payload_type;
      created.last_sequence = owner.rtp_.sequence;
      created.frames.push_back({body_at, static_cast<std::size_t>(body)});
      lanes.push_back(std::move(created));
    } else if (owner.rtp_.payload_type != lane->payload_type ||
               !is_next_sequence(lane->last_sequence, owner.rtp_.sequence)) {
      rejection = "第 " + std::to_string(frame_number) + " 帧的 RTP 头和同一路的前一包对不上";
      return;
    } else {
      lane->last_sequence = owner.rtp_.sequence;
      lane->frames.push_back({body_at, static_cast<std::size_t>(body)});
    }
    rtp_frames.push_back({body_at, static_cast<std::size_t>(body)});
    position += total;
  }
}

void AudioDepacketizer::detect(bool final_pass) {
  const bool over_limit = buffer_.size() >= DETECT_LIMIT;
  for (Trial& trial : trials_) {
    trial.advance(*this);
    if (trial.locked()) {
      lock(trial);
      return;
    }
  }
  if (final_pass) {
    // 连接已经结束：同一路连续两包对得上也接受。
    for (Trial& trial : trials_) {
      const Lane* lane = trial.locking_lane();
      if (!trial.rejection.has_value() && lane != nullptr && lane->frames.size() >= 2) {
        lock(trial);
        return;
      }
    }
  }
  bool all_rejected = true;
  std::string joined;
  for (const Trial& trial : trials_) {
    if (!trial.rejection.has_value()) all_rejected = false;
    if (!joined.empty()) joined += "；";
    joined += trial.label() + "：" + (trial.rejection.has_value() ? *trial.rejection : std::string("(未定)"));
  }
  if (all_rejected) {
    give_up("每种分帧都对不上（" + joined + "）");
  } else if (over_limit) {
    give_up("前 " + std::to_string(buffer_.size()) + " 字节里没能识别出分帧");
  } else if (final_pass) {
    give_up("连接结束时还没识别出分帧（共 " + std::to_string(buffer_.size()) + " 字节）");
  }
}

void AudioDepacketizer::give_up(const std::string& reason) {
  mode_ = Mode::RAW;
  conclusion = "分帧识别不出来";
  Bytes head = head_;
  buffer_.clear();
  out_.on_unknown(reason, head);
}

void AudioDepacketizer::lock(Trial& trial) {
  plan_ = &trial;
  mode_ = Mode::STREAMING;
  std::string header;
  const Lane* lane = trial.locking_lane();
  std::vector<Bytes> payloads;
  if (lane != nullptr) {
    for (const auto& frame : lane->frames) {
      if (parse_frame(buffer_.array().data(), buffer_.start() + frame.first, frame.second,
                      trial.sealed)) {
        if (header.empty()) header = rtp_.describe_header();
        payloads.emplace_back(rtp_.data + rtp_.payload_start, rtp_.data + rtp_.payload_end);
      }
    }
  }
  decide_payload(payloads);

  std::vector<Bytes> shown;
  shown.reserve(payloads.size());
  for (const Bytes& payload : payloads) {
    if (payload_encrypted_) {
      const std::optional<Bytes> plain = decrypt_payload_copy(payload.data(), 0, payload.size());
      shown.push_back(plain.has_value() ? *plain : payload);
    } else {
      shown.push_back(payload);
    }
  }

  AudioFraming framing;
  framing.frame = frame_kind_label(trial.frame);
  framing.frame_encrypted = trial.sealed;
  framing.payload_encrypted = payload_encrypted_;
  framing.payload_codec = payload_codec_;
  framing.leading_frames = trial.leading;
  framing.payload_type = lane != nullptr ? lane->payload_type : 0;
  framing.ssrc = lane != nullptr ? lane->ssrc : 0;
  framing.rtp_header = header;
  for (const Bytes& payload : shown) framing.payload_lengths.push_back(static_cast<int>(payload.size()));
  framing.playable = playable_;
  framing.head = head_;
  if (!shown.empty()) {
    const std::size_t n = std::min(shown[0].size(), HEAD_BYTES);
    framing.payload_head.assign(shown[0].begin(), shown[0].begin() + static_cast<std::ptrdiff_t>(n));
  }

  conclusion = std::string("分帧=") + frame_kind_label(trial.frame) + "，载荷 " +
               to_string(payload_codec_) + (payload_encrypted_ ? "，载荷再解一层" : "") +
               (playable_ ? "" : "，载荷像噪声（静音）");
  out_.on_framing(framing);
  note(std::string("手机实际发的是 ") + to_string(payload_codec_) + "（按载荷判断；车机要的是 " +
       to_string(stream_.codec) + "）");
  drain();
}

void AudioDepacketizer::decide_payload(const std::vector<Bytes>& payloads) {
  payload_encrypted_ = false;
  playable_ = true;
  payload_codec_ = stream_.codec;
  if (payloads.empty()) return;

  std::vector<Bytes> decrypted;
  bool all_decrypted = true;
  for (const Bytes& payload : payloads) {
    const std::optional<Bytes> plain = decrypt_payload_copy(payload.data(), 0, payload.size());
    if (!plain.has_value()) {
      all_decrypted = false;
      break;
    }
    decrypted.push_back(*plain);
  }

  const auto is_adts = [](const Bytes& p) {
    return Adts::looks_like(p.data(), 0, p.size()) ||
           PayloadHeader::adts_length(p.data(), 0, p.size()) >= 0;
  };
  const auto is_pcm = [this](const Bytes& p) {
    return PcmProbe::looks_like_pcm(p.data(), 0, p.size(), stream_.channels);
  };
  const auto judgeable = [this](const std::vector<Bytes>& list) {
    for (const Bytes& p : list) {
      if (PcmProbe::can_judge(p.size(), stream_.channels)) return true;
    }
    return false;
  };
  const auto majority = [](const std::vector<Bytes>& list, const auto& test) {
    std::size_t count = 0;
    for (const Bytes& p : list) {
      if (test(p)) count += 1;
    }
    return count * 2 > list.size();
  };

  if (majority(payloads, is_adts)) {
    payload_codec_ = AudioCodec::AAC;
  } else if (all_decrypted && majority(decrypted, is_adts)) {
    payload_codec_ = AudioCodec::AAC;
    payload_encrypted_ = true;
  } else if (judgeable(payloads) && majority(payloads, is_pcm)) {
    payload_codec_ = AudioCodec::PCM;
  } else if (all_decrypted && judgeable(decrypted) && majority(decrypted, is_pcm)) {
    payload_codec_ = AudioCodec::PCM;
    payload_encrypted_ = true;
  } else if (!judgeable(payloads)) {
    note(std::string("载荷太短、判断不了是不是 PCM，按车机要的 ") + to_string(stream_.codec) + " 处理");
  } else {
    note(std::string("载荷既不像 ADTS 也不像 PCM，按车机要的 ") + to_string(stream_.codec) + " 处理");
    playable_ = stream_.codec != AudioCodec::PCM;
  }
}

std::optional<Bytes> AudioDepacketizer::decrypt_payload_copy(const std::uint8_t* data, std::size_t offset,
                                                             std::size_t length) const {
  if (length <= common::AesCtr::IV_BYTES) return std::nullopt;
  Bytes iv(common::AesCtr::IV_BYTES);
  std::memcpy(iv.data(), data + offset, common::AesCtr::IV_BYTES);
  Bytes plain(length - common::AesCtr::IV_BYTES);
  cipher_.transform(iv.data(), iv.size(), 0, data, length, offset + common::AesCtr::IV_BYTES,
                    plain.size(), plain.data(), plain.size(), 0);
  return plain;
}

bool AudioDepacketizer::parse_frame(const std::uint8_t* data, std::size_t body_at,
                                    std::size_t body_length, bool sealed) {
  if (!sealed) return rtp_.parse(data, body_at, body_at + body_length);
  if (body_length < common::AesCtr::IV_BYTES + RtpView::MIN_RTCP) return false;
  const std::size_t plain_length = body_length - common::AesCtr::IV_BYTES;
  if (frame_scratch_.size() < plain_length) frame_scratch_.assign(plain_length, 0);
  std::memcpy(iv_, data + body_at, common::AesCtr::IV_BYTES);
  cipher_.transform(iv_, common::AesCtr::IV_BYTES, 0, data, body_at + body_length,
                    body_at + common::AesCtr::IV_BYTES, plain_length, frame_scratch_.data(),
                    frame_scratch_.size(), 0);
  return rtp_.parse(frame_scratch_.data(), 0, plain_length);
}

void AudioDepacketizer::drain() {
  Trial* trial = plan_;
  if (trial == nullptr) return;
  while (mode_ == Mode::STREAMING) {
    const int body = frame_kind_body_length(trial->frame, buffer_.array().data(), buffer_.start(),
                                           buffer_.end());
    if (body == NEED_MORE) return;
    if (body == INVALID) {
      mode_ = Mode::RAW;
      conclusion += "，之后失步";
      buffer_.clear();
      note("帧头对不上了（失步），这条连接之后不再拆包，只交原始字节");
      return;
    }
    const std::size_t total = static_cast<std::size_t>(frame_kind_header_bytes(trial->frame)) +
                              static_cast<std::size_t>(body);
    if (buffer_.size() < total) return;
    on_frame(*trial, buffer_.array().data(),
             buffer_.start() + static_cast<std::size_t>(frame_kind_header_bytes(trial->frame)),
             static_cast<std::size_t>(body));
    buffer_.consume(total);
  }
}

void AudioDepacketizer::on_frame(Trial& trial, const std::uint8_t* data, std::size_t body_at,
                                 std::size_t body_length) {
  if (!parse_frame(data, body_at, body_length, trial.sealed)) {
    if (packets == 0 && rtcp_packets == 0 && leading_skipped_ < trial.leading) {
      leading_skipped_ += 1;
    } else {
      bad_frames += 1;
      note_limited("一帧解不出 RTP，跳过（帧体 " + std::to_string(body_length) + " 字节）");
    }
    return;
  }
  if (rtp_.is_rtcp) {
    rtcp_packets += 1;
    return;
  }

  const std::uint8_t* payload = rtp_.data;
  std::size_t from = rtp_.payload_start;
  std::size_t length = rtp_.payload_end - rtp_.payload_start;
  if (payload_encrypted_) {
    if (length <= common::AesCtr::IV_BYTES) {
      bad_frames += 1;
      note_limited("载荷只有 " + std::to_string(length) + " 字节，装不下 IV，跳过");
      return;
    }
    std::memcpy(iv_, payload + from, common::AesCtr::IV_BYTES);
    length -= common::AesCtr::IV_BYTES;
    if (payload_scratch_.size() < length) payload_scratch_.assign(length, 0);
    cipher_.transform(iv_, common::AesCtr::IV_BYTES, 0, payload, rtp_.data_size,
                      from + common::AesCtr::IV_BYTES, length, payload_scratch_.data(),
                      payload_scratch_.size(), 0);
    payload = payload_scratch_.data();
    from = 0;
  }

  const std::int64_t trailer_bus = PayloadHeader::trailer_bus(payload, from, length);
  if (trailer_bus >= 0) {
    on_trailer_bus(payload, from, length);
    from += PayloadHeader::SIZE;
    length -= PayloadHeader::SIZE + PayloadHeader::TRAILER_BUS_BYTES;
  } else if (payload_codec_ == AudioCodec::AAC) {
    const int declared = PayloadHeader::adts_length(payload, from, length);
    if (declared >= 0) {
      on_aac_header();
      from += PayloadHeader::SIZE;
      length = static_cast<std::size_t>(declared);
    }
  } else if (payload_codec_ == AudioCodec::PCM) {
    const int declared = PayloadHeader::pcm_length(payload, from, length);
    if (declared >= 0) {
      on_pcm_header(payload, from);
      const std::size_t declared_size = static_cast<std::size_t>(declared);
      const std::size_t trailer = length - PayloadHeader::SIZE - declared_size;
      if (trailer > 0 && !pcm_trailer_noted_) {
        pcm_trailer_noted_ = true;
        note("PCM 包尾比头里声明的多 " + std::to_string(trailer) + " 字节（序号 " +
             std::to_string(rtp_.sequence) + "，载荷 " + std::to_string(length) + " 字节），只放声明的 " +
             std::to_string(declared) + " 字节");
      }
      from += PayloadHeader::SIZE;
      length = declared_size;
    } else {
      pcm_without_header += 1;
      if (pcm_headers_stripped > 0 && pcm_without_header == 1) {
        note("有 PCM 包对不上 12 字节头的规则，这样的包原样放（序号 " + std::to_string(rtp_.sequence) +
             "，" + std::to_string(length) + " 字节）");
      }
    }
  }

  if (payload_codec_ == AudioCodec::PCM) {
    if (byte_order_.offer(payload, from, length)) {
      note(std::string("PCM 字节序判断为") + to_string(byte_order_.order()));
    }
    const std::size_t frame_bytes = 2 * static_cast<std::size_t>(std::max(stream_.channels, 1));
    if (length % frame_bytes != 0 && !odd_pcm_noted_) {
      odd_pcm_noted_ = true;
      note("PCM 载荷 " + std::to_string(length) + " 字节不是整帧（" + std::to_string(frame_bytes) +
           " 字节）的倍数：播放时每包的尾巴会被丢掉，可能错位成噪声");
    }
  }

  const std::int64_t lane = AudioBus::lane(rtp_.ssrc, trailer_bus);
  track_lane(lane, rtp_.ssrc, rtp_.sequence, trailer_bus);

  packet_.sequence = rtp_.sequence;
  packet_.timestamp = rtp_.timestamp;
  packet_.ssrc = rtp_.ssrc;
  packet_.lane = lane;
  packet_.payload_type = rtp_.payload_type;
  packet_.bus = AudioBus::of_lane(lane);
  packet_.usage = AudioBus::usage_of(rtp_.ssrc);
  packet_.marker = rtp_.marker;
  packet_.data = payload;
  packet_.offset = from;
  packet_.length = length;
  packet_.byte_order = byte_order_.order();
  packet_.playable = playable_;
  packet_.codec = payload_codec_;
  packets += 1;
  out_.on_packet(packet_);
}

void AudioDepacketizer::track_lane(std::int64_t lane, std::int64_t ssrc, int sequence,
                                   std::int64_t trailer_bus) {
  TrackedLane* tracked = nullptr;
  for (TrackedLane& candidate : lanes_) {
    if (candidate.lane == lane) {
      tracked = &candidate;
      break;
    }
  }
  if (tracked == nullptr) {
    if (lanes_.size() >= static_cast<std::size_t>(MAX_TRACKED_LANES)) {
      untracked_packets_ += 1;
      return;
    }
    TrackedLane created;
    created.lane = lane;
    created.stats.last_sequence = sequence;
    created.stats.key = AudioBus::key_of(ssrc);
    lanes_.push_back(created);
    if (trailer_bus >= 0) {
      note("出现一路：" + AudioBus::lane_label(lane) + "（包尾路号 " + std::to_string(trailer_bus) +
           "；SSRC " + std::to_string(ssrc) + "，SSRC 里是" + AudioBus::label(AudioBus::of(ssrc)) +
           "），按包尾分路");
    } else if (lanes_.size() > 1) {
      note("这条连接上出现了新的一路：" + AudioBus::lane_label(lane) + "（SSRC " +
           std::to_string(ssrc) + "），各路分开计序号");
    }
    return;
  }
  LaneStats& stats = tracked->stats;
  if (!stats.key_change_noted && AudioBus::key_of(ssrc) != stats.key) {
    stats.key_change_noted = true;
    note(AudioBus::lane_label(lane) + "里 SSRC 的路号变了：" + AudioBus::label(AudioBus::of_lane(stats.key)) +
         " → " + AudioBus::label(AudioBus::of(ssrc)) + "（SSRC " + std::to_string(ssrc) +
         "），包尾路号没变，还算同一路");
  }
  if (!is_next_sequence(stats.last_sequence, sequence)) {
    sequence_gaps += 1;
    note_limited(AudioBus::lane_label(lane) + " RTP 序号跳变：" + std::to_string(stats.last_sequence) +
                 " → " + std::to_string(sequence));
  }
  stats.last_sequence = sequence;
  stats.packets += 1;
}

void AudioDepacketizer::on_trailer_bus(const std::uint8_t* payload, std::size_t from,
                                       std::size_t length) {
  trailer_bus_packets += 1;
  const std::size_t data = length - PayloadHeader::SIZE - PayloadHeader::TRAILER_BUS_BYTES;
  if (trailer_bus_packets == 1) {
    conclusion += "，载荷去掉 12 字节头和 4 字节包尾路号";
    note("载荷前有 12 字节头（第 2 字节为 1、第 3 字节不为 0）、末尾 4 字节是这一路的路号（小端）：去掉头和包尾再放，"
         "按包尾路号分路，SSRC 里的路号不算（序号 " + std::to_string(rtp_.sequence) + "，载荷 " +
         std::to_string(length) + " 字节）");
  }
  if (payload_codec_ == AudioCodec::PCM && trailer_bus_packets <= static_cast<std::int64_t>(HEADER_SAMPLES)) {
    note("PCM 头（第 " + std::to_string(packets + 1) + " 包，序号 " + std::to_string(rtp_.sequence) +
         "）：" + hex_range(payload, from, PayloadHeader::SIZE));
  }
  const int declared = PayloadHeader::declared_field(payload, from);
  if (static_cast<std::size_t>(declared) != data && !trailer_length_noted_) {
    trailer_length_noted_ = true;
    note("带包尾路号的包，头里声明 " + std::to_string(declared) + " 字节、实际数据 " +
         std::to_string(data) + " 字节，按实际的放（序号 " + std::to_string(rtp_.sequence) + "）");
  }
}

void AudioDepacketizer::on_pcm_header(const std::uint8_t* payload, std::size_t from) {
  pcm_headers_stripped += 1;
  if (pcm_headers_stripped == 1) {
    conclusion += "，PCM 载荷去掉 12 字节头";
    note("PCM 载荷前有 12 字节头（第 10～11 字节按大端是其后的数据长度，包尾可能多几个字节），去掉头再放、只放声明的长度；对不上的包原样放");
  }
  const std::int64_t index = packets + 1;
  if (pcm_headers_stripped <= static_cast<std::int64_t>(HEADER_SAMPLES) ||
      index % HEADER_SAMPLE_EVERY == 0) {
    note("PCM 头（第 " + std::to_string(index) + " 包，序号 " + std::to_string(rtp_.sequence) +
         "）：" + hex_range(payload, from, PayloadHeader::SIZE));
  }
}

void AudioDepacketizer::on_aac_header() {
  aac_headers_stripped += 1;
  if (aac_headers_stripped == 1) {
    conclusion += "，AAC 载荷去掉 12 字节头";
    note("AAC 载荷前有 12 字节头（第 10～11 字节按大端是其后 ADTS 帧的长度，包尾可能多几个字节），只把头后的 ADTS 帧送解码器；对不上的包原样送");
  }
}

std::string AudioDepacketizer::streams() const {
  std::string out;
  for (const TrackedLane& tracked : lanes_) {
    if (!out.empty()) out += "、";
    out += AudioBus::lane_label(tracked.lane) + " " + std::to_string(tracked.stats.packets) + " 包";
  }
  if (untracked_packets_ > 0) {
    out += "、其余 " + std::to_string(untracked_packets_) + " 包没分路记";
  }
  return out;
}

} // namespace hicar7::dmsdp::audio
