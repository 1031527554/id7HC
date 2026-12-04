// SPDX-License-Identifier: GPL-3.0-only
#include "dmsdp/audio/mic_session.h"

#include <cctype>
#include <cstddef>
#include <map>
#include <string>
#include <vector>

#include "dmsdp/dmsdp_config.h"

namespace hicar7::dmsdp::audio {
namespace {

constexpr int kDefaultSampleRate = 48000;
constexpr int kDefaultChannels = 2;
constexpr int kDefaultBits = 16;
constexpr int kPcmBitrateLimit = 520000;   // 采样率×声道×位深 不超过它 ⇒ 手机用 PCM
constexpr std::size_t kMaxParameterChars = 200;
constexpr char kTriggerField[] = "msdp_trigger_method";

std::string lower(std::string text) {
  for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

bool is_ascii_decimal(const std::string& text) {
  if (text.empty()) return false;
  for (char c : text) {
    if (c < '0' || c > '9') return false;
  }
  return true;
}

std::string trim(const std::string& text) {
  std::size_t begin = 0;
  std::size_t end = text.size();
  while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])) != 0) begin += 1;
  while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) end -= 1;
  return text.substr(begin, end - begin);
}

} // namespace

std::optional<std::string> mic_trigger_method(const DmsdpMessage& message) {
  if (message.body_size() > 0) {
    const std::string body(reinterpret_cast<const char*>(message.body().data()), message.body().size());
    std::size_t at = 0;
    while (at <= body.size()) {
      const std::size_t end = body.find('\n', at);
      const std::string line = body.substr(at, end == std::string::npos ? std::string::npos : end - at);
      const std::size_t colon = line.find(':');
      if (colon != std::string::npos && colon > 0) {
        if (lower(trim(line.substr(0, colon))) == kTriggerField) {
          return trim(line.substr(colon + 1));
        }
      }
      if (end == std::string::npos) break;
      at = end + 1;
    }
  }
  return message.header(kTriggerField);   // 正文没有就看同名头部 ✓
}

std::optional<std::pair<int, int>> mic_client_ports(const std::optional<std::string>& transport) {
  if (!transport.has_value()) return std::nullopt;
  /* 在 `;` 分隔的片段里找 client_port=…（名字不分大小写 ✓） */
  std::string value;
  std::size_t at = 0;
  const std::string& text = *transport;
  while (at <= text.size()) {
    const std::size_t end = text.find(';', at);
    const std::string part = trim(text.substr(at, end == std::string::npos ? std::string::npos : end - at));
    if (lower(part).rfind("client_port=", 0) == 0) {
      value = part.substr(std::string("client_port=").size());
      break;
    }
    if (end == std::string::npos) return std::nullopt;
    at = end + 1;
  }
  if (value.empty()) return std::nullopt;
  /* Q 可能是负数（`P--1`）：第一个 `-` 从下标 1 起找 ✓ */
  const std::size_t dash = value.find('-', 1);
  const std::string first = dash == std::string::npos ? value : value.substr(0, dash);
  if (first.empty() || first.size() > 5 || !is_ascii_decimal(first)) return std::nullopt;
  const int rtp = std::stoi(first);
  if (rtp < 1 || rtp > 0xFFFF) return std::nullopt;
  if (dash == std::string::npos) return std::make_pair(rtp, -1);
  std::string second = value.substr(dash + 1);
  const bool negative = !second.empty() && second.front() == '-';
  const std::string digits = negative ? second.substr(1) : second;
  if (digits.empty() || digits.size() > 5 || !is_ascii_decimal(digits)) return std::nullopt;
  const int rtcp = std::stoi(digits);
  return std::make_pair(rtp, negative ? -rtcp : rtcp);
}

std::optional<MicParameters> mic_parse_parameters(const std::string& session_id,
                                                  const std::string& text) {
  std::map<std::string, std::string> values;
  std::size_t at = 0;
  while (at <= text.size()) {
    std::size_t end = text.find_first_of(";,", at);
    const std::string part = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
    const std::size_t eq = part.find('=');
    if (eq != std::string::npos && eq > 0) {
      values[lower(trim(part.substr(0, eq)))] = trim(part.substr(eq + 1));
    }
    if (end == std::string::npos) break;
    at = end + 1;
  }
  auto number = [&values](const std::string& name) -> std::optional<int> {
    const auto found = values.find(name);
    if (found == values.end()) return std::nullopt;
    const std::string& raw = found->second;
    if (raw.empty() || raw.size() > 6 || !is_ascii_decimal(raw)) return std::nullopt;
    return std::stoi(raw);
  };

  /* 缺省：采样率 48000、声道 2、位深 16 ✓（与上游一致） */
  const std::optional<int> rate_opt = number("samplerate");
  const std::optional<int> channels_opt = number("channelnum");
  const std::optional<int> bits_opt = number("format");
  const int sample_rate = rate_opt.value_or(kDefaultSampleRate);
  const int channels = channels_opt.value_or(kDefaultChannels);
  const int bits = bits_opt.value_or(kDefaultBits);
  /* 有名字但值非法（例如 7 位数字）⇒ 不猜，直接拒 ✓ */
  if ((values.count("samplerate") > 0 && !rate_opt.has_value()) ||
      (values.count("channelnum") > 0 && !channels_opt.has_value()) ||
      (values.count("format") > 0 && !bits_opt.has_value())) {
    return std::nullopt;
  }
  if (sample_rate < 8000 || sample_rate > 48000 || channels < 1 || channels > 2 ||
      bits != kDefaultBits) {
    return std::nullopt;
  }

  MicCodec codec = MicCodec::PCM;
  if (values.count("codec") > 0) {
    const std::optional<int> codec_value = number("codec");
    if (!codec_value.has_value()) return std::nullopt;
    if (!mic_codec_from_para(*codec_value, &codec)) return std::nullopt;   // 不认识的编号不猜 ✓
  } else if (static_cast<long long>(sample_rate) * channels * bits <= kPcmBitrateLimit) {
    codec = MicCodec::PCM;   // 手机的规则：比特率不超过 520000 就用 PCM ✓
  } else {
    codec = MicCodec::AAC;
  }

  MicParameters parameters;
  parameters.data_session_id = session_id;
  parameters.sample_rate = sample_rate;
  parameters.channels = channels;
  parameters.bits_per_sample = bits;
  parameters.codec = codec;
  parameters.parameters = text.size() > kMaxParameterChars ? text.substr(0, kMaxParameterChars) : text;
  return parameters;
}

common::Bytes mic_reply_message(const std::string& session_id, const std::string& cseq) {
  return DmsdpMessage::encode(kMicStatusOk,
                              {{"ServiceID", MIC_SERVICE_ID},
                               {"ServiceType", kMicDataServiceType},
                               {"DataSessionID", session_id},
                               {"CSeq", cseq}});
}

common::Bytes mic_options_message(const std::string& session_id, int cseq, MicCodec codec) {
  return DmsdpMessage::encode("OPTIONS * " + std::string(DmsdpMessage::VERSION),
                              {{"ServiceID", MIC_SERVICE_ID},
                               {"ServiceType", kMicDataServiceType},
                               {"DataSessionID", session_id},
                               {"CSeq", std::to_string(cseq)},
                               {"CryptoVer", "1"},
                               {"CryptoAbility", "222"},
                               {"CryptoAlg", "aes128-ctr"},
                               {"Fillp", "0"},
                               {"TCP", "1"},
                               {"Codec", std::to_string(mic_codec_compressed_flag(codec))},
                               {"Simple", "1"}});
}

common::Bytes mic_setup_reply_message(const std::string& session_id, const std::string& cseq,
                                      int client_rtp, int client_rtcp, int server_port) {
  const std::string transport = "RTP/AVP/UDP;unicast;client_port=" + std::to_string(client_rtp) +
                                "-" + std::to_string(client_rtcp) + ";server_port=" +
                                std::to_string(server_port) + "--1";
  return DmsdpMessage::encode(kMicStatusOk,
                              {{"ServiceID", MIC_SERVICE_ID},
                               {"ServiceType", kMicDataServiceType},
                               {"DataSessionID", session_id},
                               {"CSeq", cseq},
                               {"Transport", transport}});
}

} // namespace hicar7::dmsdp::audio
