// SPDX-License-Identifier: GPL-3.0-only
#include "dmsdp/audio/audio_session_messages.h"

#include <cctype>
#include <map>
#include <vector>

namespace hicar7::dmsdp::audio {
namespace {

bool all_digits(const std::string& text) {
  if (text.empty()) return false;
  for (const char c : text) {
    if (std::isdigit(static_cast<unsigned char>(c)) == 0) return false;
  }
  return true;
}

} // namespace

int codec_wire(AudioCodec codec) {
  switch (codec) {
    case AudioCodec::PCM: return 0;
    case AudioCodec::AAC: return 1;
  }
  return 0;
}

const char* codec_label(AudioCodec codec) {
  switch (codec) {
    case AudioCodec::PCM: return "PCM";
    case AudioCodec::AAC: return "AAC";
  }
  return "?";
}

common::Bytes setup_message(const std::string& service_id, const std::string& session_id, int cseq,
                            int port, AudioTransport transport, AudioCodec codec) {
  std::vector<DmsdpMessage::Header> headers;
  headers.reserve(12);
  headers.emplace_back(HEADER_SERVICE_ID, service_id);
  headers.emplace_back(HEADER_SERVICE_TYPE, DATA_SERVICE_TYPE);
  headers.emplace_back(HEADER_DATA_SESSION_ID, session_id);
  headers.emplace_back(HEADER_CSEQ, std::to_string(cseq));
  headers.emplace_back(HEADER_SIMPLE, "1");
  headers.emplace_back(HEADER_CRYPTO_VER, "1");
  headers.emplace_back(HEADER_CRYPTO_ABILITY, "222");
  headers.emplace_back(HEADER_CRYPTO_ALG, "aes128-ctr");
  headers.emplace_back(HEADER_FILLP, transport == AudioTransport::FILLP ? "1" : "0");
  /* UDP 不写 `TCP: 0`，而是**不带这个头** */
  if (transport == AudioTransport::TCP) headers.emplace_back(HEADER_TCP, "1");
  headers.emplace_back(HEADER_CODEC, std::to_string(codec_wire(codec)));
  /* 第二个口是 RTCP 口，必须写 -1（不建 RTCP）：手机建发送端前检查它小于 0，
     只写一个口会被当成 0 而直接失败。Transport 不管哪种方式都写 RTP/AVP/UDP。 */
  headers.emplace_back(HEADER_TRANSPORT,
                       "RTP/AVP/UDP;unicast;client_port=" + std::to_string(port) + "--1");
  return DmsdpMessage::encode(std::string("SETUP * ") + DmsdpMessage::VERSION, headers);
}

common::Bytes reply_message(const std::string& service_id, const std::string& session_id,
                            const std::string& cseq) {
  std::vector<DmsdpMessage::Header> headers;
  headers.emplace_back(HEADER_SERVICE_ID, service_id);
  headers.emplace_back(HEADER_SERVICE_TYPE, DATA_SERVICE_TYPE);
  headers.emplace_back(HEADER_DATA_SESSION_ID, session_id);
  headers.emplace_back(HEADER_CSEQ, cseq);
  return DmsdpMessage::encode(STATUS_OK, headers);
}

bool is_speaker_request(const DmsdpMessage& message, const std::string& speaker_service_id) {
  if (message.is_response()) return false;
  const std::optional<std::string> value = message.header(HEADER_SERVICE_ID);
  return value.has_value() && *value == speaker_service_id;
}

std::optional<std::string> data_session_id(const DmsdpMessage& message) {
  const std::optional<std::string> value = message.header(HEADER_DATA_SESSION_ID);
  if (!value.has_value()) return std::nullopt;
  const std::string& text = *value;
  /* `-?[0-9]{1,19}`：允许负号，最多 19 位 */
  std::size_t index = 0;
  if (!text.empty() && text[0] == '-') index = 1;
  const std::size_t digits = text.size() - index;
  if (digits < 1 || digits > 19) return std::nullopt;
  for (std::size_t i = index; i < text.size(); ++i) {
    if (std::isdigit(static_cast<unsigned char>(text[i])) == 0) return std::nullopt;
  }
  return text;
}

std::optional<std::string> valid_cseq(const DmsdpMessage& message) {
  const std::optional<std::string> value = message.header(HEADER_CSEQ);
  if (!value.has_value()) return std::nullopt;
  if (value->empty() || value->size() > 9 || !all_digits(*value)) return std::nullopt;
  return value;
}

std::optional<std::string> trigger_method(const DmsdpMessage& message) {
  if (message.body_size() > 0) {
    const std::string text(message.body().begin(), message.body().end());
    std::size_t start = 0;
    while (start <= text.size()) {
      const std::size_t end = text.find('\n', start);
      const std::string line =
          text.substr(start, end == std::string::npos ? std::string::npos : end - start);
      const std::size_t colon = line.find(':');
      if (colon != std::string::npos) {
        std::string key = line.substr(0, colon);
        while (!key.empty() && (key.back() == '\r' || key.back() == ' ')) key.pop_back();
        if (key == TRIGGER_FIELD) {
          std::string value = line.substr(colon + 1);
          while (!value.empty() && (value.front() == ' ')) value.erase(value.begin());
          while (!value.empty() && (value.back() == '\r' || value.back() == ' ')) value.pop_back();
          return value;
        }
      }
      if (end == std::string::npos) break;
      start = end + 1;
    }
  }
  return message.header(TRIGGER_FIELD);
}

std::optional<std::string> audio_parameter(const DmsdpMessage& message) {
  return message.header(HEADER_AUDIO_PARAMETER);
}

/* ParaAudio 的缺省值与上限（上游同名常量） */
namespace {
constexpr int kDefaultSampleRate = 48000;
constexpr int kDefaultChannels = 2;
constexpr int kDefaultBits = 16;
constexpr std::size_t kMaxParameterChars = 200;

/** 必须是 1..6 位十进制且在范围内，否则视为没写（上游 number()）。 */
std::optional<int> number_field(const std::map<std::string, std::string>& values,
                                const std::string& name, int low, int high) {
  const auto it = values.find(name);
  if (it == values.end()) return std::nullopt;
  const std::string& text = it->second;
  if (text.empty() || text.size() > 6) return std::nullopt;
  int value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9') return std::nullopt;
    value = value * 10 + (c - '0');
  }
  if (value < low || value > high) return std::nullopt;
  return value;
}
} // namespace

ParaAudioFields parse_para_audio(const std::string& parameters) {
  std::map<std::string, std::string> values;
  std::size_t start = 0;
  while (start <= parameters.size()) {
    std::size_t end = parameters.find_first_of(";,", start);
    if (end == std::string::npos) end = parameters.size();
    const std::string part = parameters.substr(start, end - start);
    const std::size_t eq = part.find('=');
    if (eq != std::string::npos && eq > 0) {
      std::string key = part.substr(0, eq);
      std::string value = part.substr(eq + 1);
      auto trim = [](std::string& text) {
        while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.erase(text.begin());
        while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.pop_back();
      };
      trim(key);
      trim(value);
      for (char& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      if (!key.empty()) values[key] = value;
    }
    if (end == parameters.size()) break;
    start = end + 1;
  }

  ParaAudioFields fields;
  fields.sample_rate = number_field(values, "samplerate", 8000, 192000).value_or(kDefaultSampleRate);
  fields.channels = number_field(values, "channelnum", 1, 8).value_or(kDefaultChannels);
  fields.bits_per_sample = number_field(values, "format", 8, 32).value_or(kDefaultBits);
  fields.requested_codec = number_field(values, "codec", 0, 99);
  fields.parameters = parameters.size() > kMaxParameterChars ? parameters.substr(0, kMaxParameterChars)
                                                             : parameters;
  return fields;
}

AudioStreamInfo stream_info(const std::string& session_id, const std::string& parameters,
                            AudioTransport transport, AudioCodec codec) {
  const ParaAudioFields fields = parse_para_audio(parameters);
  AudioStreamInfo info;
  info.data_session_id = session_id;
  info.sample_rate = fields.sample_rate;
  info.channels = fields.channels;
  info.bits_per_sample = fields.bits_per_sample;
  info.requested_codec = fields.requested_codec;
  info.codec = codec;
  info.transport = transport;
  info.parameters = fields.parameters;
  return info;
}

} // namespace hicar7::dmsdp::audio
