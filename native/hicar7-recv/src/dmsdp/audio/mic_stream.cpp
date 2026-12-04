// SPDX-License-Identifier: GPL-3.0-only
#include "dmsdp/audio/mic_stream.h"

#include "common/error.h"

namespace hicar7::dmsdp::audio {
namespace {

constexpr int kChannelMono = 16;      // 2102 的 profiles[].channel：16 = 单声道
constexpr int kChannelStereo = 12;    // 12 = 立体声
constexpr int kFormat16Bit = 1;
constexpr std::size_t kHeaderValueLimit = 200;   // 诊断里每个头值至多留这么多字符

const char* kind_label(MicEvent::Kind kind) {
  switch (kind) {
    case MicEvent::Kind::kRequested: return "手机要用车机麦克风";
    case MicEvent::Kind::kSetupReceived: return "手机发来麦克风 SETUP";
    case MicEvent::Kind::kSetupAnswered: return "已回麦克风 SETUP 的 200";
    case MicEvent::Kind::kStarted: return "手机连上麦克风数据端口，开始推流";
    case MicEvent::Kind::kParametersChanged: return "手机改了麦克风参数";
    case MicEvent::Kind::kStopped: return "麦克风会话结束";
    case MicEvent::Kind::kNote: return "";
  }
  return "";
}

} // namespace

bool mic_codec_from_para(int value, MicCodec* out) {
  if (value == 0) {
    if (out != nullptr) *out = MicCodec::AAC;
    return true;
  }
  if (value == 1) {
    if (out != nullptr) *out = MicCodec::PCM;
    return true;
  }
  return false;   // 不认识就别猜 ✗
}

int mic_codec_compressed_flag(MicCodec codec) {
  return codec == MicCodec::AAC ? 1 : 0;
}

const char* mic_codec_label(MicCodec codec) { return codec == MicCodec::AAC ? "AAC" : "PCM"; }

void MicProfile::validate() const {
  if (sample_rate < 8000 || sample_rate > 48000) {
    throw common::RangeError("麦克风采样率超出范围: " + std::to_string(sample_rate));
  }
  if (channels < 1 || channels > 2) {
    throw common::RangeError("麦克风只支持单声道或双声道: " + std::to_string(channels));
  }
}

std::string MicProfile::json() const {
  validate();
  const std::string codecs = pcm_only ? "[" + std::to_string(1) + "]" : "[]";
  const int channel = channels == 1 ? kChannelMono : kChannelStereo;
  return "{\"codecs\":" + codecs + ",\"currentVolume\":{\"a\":false},\"extendInfo\":{}," +
         "\"profiles\":[{\"sampleRate\":" + std::to_string(sample_rate) +
         ",\"channel\":" + std::to_string(channel) + ",\"format\":" + std::to_string(kFormat16Bit) +
         "}],\"soundEffect\":0}";
}

MicProfile MicProfile::pcm_16k_mono() {
  MicProfile profile;
  profile.sample_rate = 16000;
  profile.channels = 1;
  profile.pcm_only = true;
  return profile;
}

bool MicParameters::same_format(const MicParameters& other) const {
  return sample_rate == other.sample_rate && channels == other.channels &&
         bits_per_sample == other.bits_per_sample && codec == other.codec;
}

std::string MicParameters::to_string() const {
  return "麦克风会话 " + data_session_id + "（" + std::to_string(sample_rate) + "Hz / " +
         std::to_string(channels) + " 声道 / " + std::to_string(bits_per_sample) + " 位，" +
         mic_codec_label(codec) + "）";
}

const char* mic_end_reason_label(MicEndReason reason) {
  switch (reason) {
    case MicEndReason::kPeerTeardown: return "手机拆除";
    case MicEndReason::kReplaced: return "手机开了新的麦克风会话";
    case MicEndReason::kPeerClosed: return "手机关掉了麦克风连接";
    case MicEndReason::kListenFailed: return "车机开不了端口";
    case MicEndReason::kSessionClosed: return "整个连接结束";
  }
  return "未知";
}

std::string MicSummary::to_string() const {
  std::string text = "麦克风汇总：会话 " + data_session_id + "｜";
  text += (server_port == 0) ? "没回 SETUP" : ("数据端口 " + std::to_string(server_port));
  text += "｜手机连入：" + std::string(connected ? "是" : "否");
  text += "｜送出 " + std::to_string(packets) + " 包 " + std::to_string(bytes) + " 字节、约 " +
          std::to_string(audio_millis) + "ms 声音";
  text += "｜丢弃 " + std::to_string(dropped) + " 块";
  return text;
}

std::string describe_headers(const std::vector<std::pair<std::string, std::string>>& headers) {
  std::string text;
  for (const auto& entry : headers) {
    if (!text.empty()) text += "；";
    std::string value = entry.second;
    if (value.size() > kHeaderValueLimit) value.resize(kHeaderValueLimit);   // 每个值至多 200 字符 ✓
    text += entry.first + ": " + value;
  }
  return text;
}

std::string MicEvent::to_string() const {
  switch (kind) {
    case Kind::kRequested:
      return "手机要用车机麦克风：" + parameters.to_string() + "，ParaAudio=" + parameters.parameters;
    case Kind::kSetupReceived:
      return "手机发来麦克风 SETUP（client_port=" + std::to_string(client_port) +
             "），开数据端口；头部 " + describe_headers(headers);
    case Kind::kSetupAnswered:
      return "已回麦克风 SETUP 的 200（server_port=" + std::to_string(server_port) + "），等手机连入";
    case Kind::kStarted:
      return "手机连上麦克风数据端口，开始推流：" + parameters.to_string();
    case Kind::kParametersChanged:
      return "手机改了麦克风参数：" + parameters.to_string() + "，ParaAudio=" + parameters.parameters;
    case Kind::kStopped:
      return std::string("麦克风会话结束（") + mic_end_reason_label(reason) + "）；" + summary.to_string();
    case Kind::kNote:
      return message;
  }
  return kind_label(kind);
}

} // namespace hicar7::dmsdp::audio
