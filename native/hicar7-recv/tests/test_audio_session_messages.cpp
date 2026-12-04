// SPDX-License-Identifier: GPL-3.0-only
// 音频数据会话消息层的测试：**字节精确**（头部名字/顺序/取值都是线上格式的一部分，
// 顺序错了手机不认），外加参数校验与触发字段提取。
#include "dmsdp/audio/audio_session_messages.h"

#include "check.h"
#include "common/bytes.h"
#include "dmsdp/dmsdp_message.h"

#include <optional>
#include <string>

using hicar7::common::Bytes;
using hicar7::dmsdp::DmsdpMessage;
using hicar7::dmsdp::audio::AudioCodec;
using hicar7::dmsdp::audio::AudioTransport;

namespace {

/** 把便于书写（LF）的期望文本转成线上字节（CRLF）。 */
Bytes crlf(const std::string& text) {
  Bytes out;
  out.reserve(text.size() + 16);
  for (const char c : text) {
    if (c == '\n') out.push_back('\r');
    out.push_back(static_cast<std::uint8_t>(c));
  }
  return out;
}

std::string as_text(const Bytes& bytes) { return std::string(bytes.begin(), bytes.end()); }

DmsdpMessage parse_text(const std::string& text) { return DmsdpMessage::parse(crlf(text)); }

} // namespace

HICAR7_TEST(audio_setup_tcp_pcm_is_byte_exact) {
  const Bytes message = hicar7::dmsdp::audio::setup_message("speaker1", "42", 1, 5000,
                                                            AudioTransport::TCP, AudioCodec::PCM);
  const std::string expected =
      "SETUP * DMSDP/1.0\n"
      "ServiceID: speaker1\n"
      "ServiceType: 3\n"
      "DataSessionID: 42\n"
      "CSeq: 1\n"
      "Simple: 1\n"
      "CryptoVer: 1\n"
      "CryptoAbility: 222\n"
      "CryptoAlg: aes128-ctr\n"
      "Fillp: 0\n"
      "TCP: 1\n"
      "Codec: 0\n"
      "Transport: RTP/AVP/UDP;unicast;client_port=5000--1\n"
      "\n";
  CHECK_TRUE(message == crlf(expected));
}

HICAR7_TEST(audio_setup_udp_omits_tcp_header) {
  const Bytes message = hicar7::dmsdp::audio::setup_message("speaker1", "-7", 9, 41000,
                                                            AudioTransport::UDP, AudioCodec::AAC);
  const std::string text = as_text(message);
  CHECK_TRUE(text.find("TCP:") == std::string::npos);          // UDP 不写 `TCP: 0`，而是不带
  CHECK_TRUE(text.find("Fillp: 0\r\n") != std::string::npos);
  CHECK_TRUE(text.find("Codec: 1\r\n") != std::string::npos);  // AAC
  CHECK_TRUE(text.find("DataSessionID: -7\r\n") != std::string::npos);
  CHECK_TRUE(text.find("client_port=41000--1\r\n") != std::string::npos);
  CHECK_TRUE(text.find("Transport: RTP/AVP/UDP;unicast;") != std::string::npos);  // 两种方式都写 UDP
}

HICAR7_TEST(audio_setup_fillp_sets_the_flag) {
  const Bytes message = hicar7::dmsdp::audio::setup_message("speaker1", "1", 2, 5000,
                                                            AudioTransport::FILLP, AudioCodec::PCM);
  const std::string text = as_text(message);
  CHECK_TRUE(text.find("Fillp: 1\r\n") != std::string::npos);
  CHECK_TRUE(text.find("TCP:") == std::string::npos);
}

HICAR7_TEST(audio_reply_is_byte_exact) {
  const Bytes message = hicar7::dmsdp::audio::reply_message("speaker1", "42", "7");
  const std::string expected =
      "DMSDP/1.0 200 OK\n"
      "ServiceID: speaker1\n"
      "ServiceType: 3\n"
      "DataSessionID: 42\n"
      "CSeq: 7\n"
      "\n";
  CHECK_TRUE(message == crlf(expected));
}

HICAR7_TEST(audio_codec_wire_values) {
  CHECK_EQ(hicar7::dmsdp::audio::codec_wire(AudioCodec::PCM), 0);
  CHECK_EQ(hicar7::dmsdp::audio::codec_wire(AudioCodec::AAC), 1);
  CHECK_EQ(std::string(hicar7::dmsdp::audio::codec_label(AudioCodec::PCM)), std::string("PCM"));
  CHECK_EQ(std::string(hicar7::dmsdp::audio::codec_label(AudioCodec::AAC)), std::string("AAC"));
}

HICAR7_TEST(audio_accepts_only_speaker_requests) {
  const DmsdpMessage speaker = parse_text(
      "SET_PARAMETER * DMSDP/1.0\nServiceID: speaker1\nServiceType: 3\nDataSessionID: 42\nCSeq: 7\n\n");
  CHECK_TRUE(hicar7::dmsdp::audio::is_speaker_request(speaker, "speaker1"));
  CHECK_TRUE(!hicar7::dmsdp::audio::is_speaker_request(speaker, "mic1"));

  const DmsdpMessage display = parse_text(
      "SET_PARAMETER * DMSDP/1.0\nServiceID: display1\nServiceType: 2\nCSeq: 8\n\n");
  CHECK_TRUE(!hicar7::dmsdp::audio::is_speaker_request(display, "speaker1"));

  /* 响应不是"请求"——归属由 CSeq 是否属于本机发出的 SETUP 决定（会话状态机那层管） */
  const DmsdpMessage response = parse_text("DMSDP/1.0 200 OK\nCSeq: 1\n\n");
  CHECK_TRUE(!hicar7::dmsdp::audio::is_speaker_request(response, "speaker1"));
}

HICAR7_TEST(audio_session_id_and_cseq_validation) {
  const DmsdpMessage good = parse_text("SET_PARAMETER * DMSDP/1.0\nDataSessionID: 42\nCSeq: 7\n\n");
  /* 先绑定到具名局部量再解引用：直接 `*f(...)` 会让宏对着已析构的临时对象取地址（-Wdangling-gsl） */
  const std::optional<std::string> session = hicar7::dmsdp::audio::data_session_id(good);
  const std::optional<std::string> cseq = hicar7::dmsdp::audio::valid_cseq(good);
  CHECK_TRUE(session.has_value());
  CHECK_TRUE(cseq.has_value());
  CHECK_EQ(*session, std::string("42"));
  CHECK_EQ(*cseq, std::string("7"));

  const DmsdpMessage negative = parse_text("SET_PARAMETER * DMSDP/1.0\nDataSessionID: -7\nCSeq: 1\n\n");
  const std::optional<std::string> negative_session =
      hicar7::dmsdp::audio::data_session_id(negative);
  CHECK_TRUE(negative_session.has_value());
  CHECK_EQ(*negative_session, std::string("-7"));

  const DmsdpMessage bad_session =
      parse_text("SET_PARAMETER * DMSDP/1.0\nDataSessionID: 4a2\nCSeq: 1\n\n");
  CHECK_TRUE(!hicar7::dmsdp::audio::data_session_id(bad_session).has_value());

  const DmsdpMessage too_long =
      parse_text("SET_PARAMETER * DMSDP/1.0\nDataSessionID: 12345678901234567890\nCSeq: 1\n\n");
  CHECK_TRUE(!hicar7::dmsdp::audio::data_session_id(too_long).has_value());

  const DmsdpMessage bad_cseq = parse_text("SET_PARAMETER * DMSDP/1.0\nCSeq: 1234567890\n\n");
  CHECK_TRUE(!hicar7::dmsdp::audio::valid_cseq(bad_cseq).has_value());   // 超过 9 位
  const DmsdpMessage alpha_cseq = parse_text("SET_PARAMETER * DMSDP/1.0\nCSeq: 1a\n\n");
  CHECK_TRUE(!hicar7::dmsdp::audio::valid_cseq(alpha_cseq).has_value());
  const DmsdpMessage no_cseq = parse_text("SET_PARAMETER * DMSDP/1.0\n\n");
  CHECK_TRUE(!hicar7::dmsdp::audio::valid_cseq(no_cseq).has_value());
}

HICAR7_TEST(audio_trigger_method_body_then_header) {
  const DmsdpMessage from_body =
      parse_text("SET_PARAMETER * DMSDP/1.0\nCSeq: 1\n\nmsdp_trigger_method: TEARDOWN\n");
  const std::optional<std::string> body_trigger = hicar7::dmsdp::audio::trigger_method(from_body);
  CHECK_TRUE(body_trigger.has_value());
  CHECK_EQ(*body_trigger, std::string("TEARDOWN"));

  const DmsdpMessage from_header =
      parse_text("SET_PARAMETER * DMSDP/1.0\nCSeq: 1\nmsdp_trigger_method: OPTIONS\n\n");
  const std::optional<std::string> header_trigger = hicar7::dmsdp::audio::trigger_method(from_header);
  CHECK_TRUE(header_trigger.has_value());
  CHECK_EQ(*header_trigger, std::string("OPTIONS"));

  const DmsdpMessage none = parse_text("SET_PARAMETER * DMSDP/1.0\nCSeq: 1\n\n");
  CHECK_TRUE(!hicar7::dmsdp::audio::trigger_method(none).has_value());

  const DmsdpMessage other = parse_text("SET_PARAMETER * DMSDP/1.0\nCSeq: 1\n\nother_field: CLOSE\n");
  CHECK_TRUE(!hicar7::dmsdp::audio::trigger_method(other).has_value());
}

HICAR7_TEST(audio_parameter_header_is_readable) {
  const DmsdpMessage message = parse_text(
      "SET_PARAMETER * DMSDP/1.0\nCSeq: 3\nAudioParameter: {\"SampleRate\":48000}\n\n");
  const std::optional<std::string> parameter = hicar7::dmsdp::audio::audio_parameter(message);
  CHECK_TRUE(parameter.has_value());
  CHECK_EQ(*parameter, std::string("{\"SampleRate\":48000}"));
  const DmsdpMessage none = parse_text("SET_PARAMETER * DMSDP/1.0\nCSeq: 3\n\n");
  CHECK_TRUE(!hicar7::dmsdp::audio::audio_parameter(none).has_value());
}
