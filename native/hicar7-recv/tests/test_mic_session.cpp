// SPDX-License-Identifier: GPL-3.0-only
// 麦克风会话**纯函数部分**的用例（第 153 轮移植、本轮补上 ✓）。
// 判据取自上游 MicSession.kt 的语义：缺省值、`P--1`、比特率规则、**头部顺序**、Transport 串逐字节。
#include "dmsdp/audio/mic_session.h"

#include "check.h"

#include <optional>
#include <string>
#include <utility>
#include <vector>

using hicar7::common::Bytes;
using hicar7::dmsdp::DmsdpMessage;
using hicar7::dmsdp::audio::MicCodec;
using hicar7::dmsdp::audio::MicParameters;
using hicar7::dmsdp::audio::mic_client_ports;
using hicar7::dmsdp::audio::mic_options_message;
using hicar7::dmsdp::audio::mic_parse_parameters;
using hicar7::dmsdp::audio::mic_reply_message;
using hicar7::dmsdp::audio::mic_setup_reply_message;
using hicar7::dmsdp::audio::mic_trigger_method;

namespace {

DmsdpMessage make_request(const std::string& body_text,
                          std::vector<DmsdpMessage::Header> headers = {}) {
  Bytes body;
  for (char c : body_text) body.push_back(static_cast<std::uint8_t>(c));
  return DmsdpMessage("SET_PARAMETER * DMSDP/1.0", std::move(headers), body);
}

std::string as_text(const Bytes& bytes) {
  return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

} // namespace

HICAR7_TEST(mic_trigger_method_reads_body_then_header) {
  /* 正文里那一行：名字大小写不敏感 ✓ */
  const DmsdpMessage body_case = make_request("其他: x\r\nMSDP_TRIGGER_METHOD: OPTIONS\r\n");
  const std::optional<std::string> from_body = mic_trigger_method(body_case);
  CHECK_TRUE(from_body.has_value());
  CHECK_EQ(*from_body, std::string("OPTIONS"));

  /* 正文没有 ⇒ 看同名头部 ✓ */
  const DmsdpMessage header_case = make_request("", {{"msdp_trigger_method", "TEARDOWN"}});
  const std::optional<std::string> from_header = mic_trigger_method(header_case);
  CHECK_TRUE(from_header.has_value());
  CHECK_EQ(*from_header, std::string("TEARDOWN"));

  /* 都没有 ⇒ 空 ✓（调用方据此判"没有触发字段"） */
  CHECK_TRUE(!mic_trigger_method(make_request("别的: 1\r\n")).has_value());
}

HICAR7_TEST(mic_client_ports_handles_negative_rtcp_and_single_number) {
  const auto negative = mic_client_ports(std::string("RTP/AVP/UDP;unicast;client_port=5000--1"));
  CHECK_TRUE(negative.has_value());
  CHECK_EQ(negative->first, 5000);
  CHECK_EQ(negative->second, -1);            // `P--1` ⇒ Q = -1 ✓

  const auto pair = mic_client_ports(std::string("RTP/AVP/UDP;unicast;client_port=5000-5001"));
  CHECK_TRUE(pair.has_value());
  CHECK_EQ(pair->first, 5000);
  CHECK_EQ(pair->second, 5001);

  const auto single = mic_client_ports(std::string("client_port=6000"));
  CHECK_TRUE(single.has_value());
  CHECK_EQ(single->first, 6000);
  CHECK_EQ(single->second, -1);              // 只写一个数 ⇒ Q 按 -1 ✓

  const auto upper = mic_client_ports(std::string("CLIENT_PORT=7000"));
  CHECK_TRUE(upper.has_value());
  CHECK_EQ(upper->first, 7000);              // 名字大小写不敏感 ✓

  /* 非法值一律 nullopt（不猜 ✗） */
  CHECK_TRUE(!mic_client_ports(std::string("client_port=0")).has_value());
  CHECK_TRUE(!mic_client_ports(std::string("client_port=70000")).has_value());
  CHECK_TRUE(!mic_client_ports(std::string("client_port=abc")).has_value());
  CHECK_TRUE(!mic_client_ports(std::string("RTP/AVP/UDP;unicast")).has_value());
  CHECK_TRUE(!mic_client_ports(std::nullopt).has_value());
}

HICAR7_TEST(mic_parse_parameters_defaults_and_bitrate_rule) {
  /* 空文本 ⇒ 缺省 48000/2/16 ✓；此时 48000×2×16 = 1536000 > 520000 ⇒ 手机用 **AAC** ✓ */
  DmsdpMessage empty = make_request("");
  const auto defaults = mic_parse_parameters("7", "");
  CHECK_TRUE(defaults.has_value());
  CHECK_EQ(defaults->sample_rate, 48000);
  CHECK_EQ(defaults->channels, 2);
  CHECK_EQ(defaults->bits_per_sample, 16);
  CHECK_TRUE(defaults->codec == MicCodec::AAC);

  /* 16kHz 单声道 ⇒ 16000×1×16 = 256000 ≤ 520000 ⇒ **PCM** ✓ */
  const auto small = mic_parse_parameters("7", "SampleRate=16000;ChannelNum=1;Format=16");
  CHECK_TRUE(small.has_value());
  CHECK_TRUE(small->codec == MicCodec::PCM);
  CHECK_EQ(small->chunk_bytes(), 640);       // 20ms 一块 = 16000/50×2 ✓

  /* 显式编码号优先：codec=0 ⇒ AAC，即使比特率很小 ✓ */
  const auto explicit_aac = mic_parse_parameters("7", "samplerate=16000;channelnum=1;format=16;codec=0");
  CHECK_TRUE(explicit_aac.has_value());
  CHECK_TRUE(explicit_aac->codec == MicCodec::AAC);

  /* 大小写不敏感 + 逗号分隔 ✓ */
  const auto mixed = mic_parse_parameters("9", "SAMPLERATE=8000,CHANNELNUM=2,FORMAT=16,CODEC=1");
  CHECK_TRUE(mixed.has_value());
  CHECK_EQ(mixed->sample_rate, 8000);
  CHECK_EQ(mixed->channels, 2);
  CHECK_TRUE(mixed->codec == MicCodec::PCM);
}

HICAR7_TEST(mic_parse_parameters_rejects_what_it_cannot_serve) {
  CHECK_TRUE(!mic_parse_parameters("7", "Codec=7").has_value());        // 不认识的编码号不猜 ✓
  CHECK_TRUE(!mic_parse_parameters("7", "SampleRate=7000").has_value());   // 低于 8000 ✓
  CHECK_TRUE(!mic_parse_parameters("7", "SampleRate=48001").has_value());  // 高于 48000 ✓
  CHECK_TRUE(!mic_parse_parameters("7", "ChannelNum=3").has_value());      // 超过双声道 ✓
  CHECK_TRUE(!mic_parse_parameters("7", "Format=24").has_value());         // 只送 16 位 ✓
  CHECK_TRUE(!mic_parse_parameters("7", "SampleRate=1234567").has_value()); // 名字有但值非法 ⇒ 不猜 ✓
  CHECK_TRUE(!mic_parse_parameters("7", "Codec=abc").has_value());

  /* 原文截到 200 字符 ✓ */
  const std::string long_text = "SampleRate=16000;ChannelNum=1;Format=16;x=" + std::string(300, 'y');
  const auto parsed = mic_parse_parameters("7", long_text);
  CHECK_TRUE(parsed.has_value());
  CHECK_EQ(parsed->parameters.size(), std::size_t{200});
}

HICAR7_TEST(mic_messages_have_the_exact_header_order) {
  /* 200：ServiceID、ServiceType、DataSessionID、CSeq ✓ */
  const Bytes reply = mic_reply_message("7", "3");
  const DmsdpMessage parsed_reply = DmsdpMessage::parse(reply);
  CHECK_EQ(parsed_reply.start_line(), std::string("DMSDP/1.0 200 OK"));
  CHECK_EQ(parsed_reply.headers().size(), std::size_t{4});
  CHECK_EQ(parsed_reply.headers()[0].first, std::string("ServiceID"));
  CHECK_EQ(parsed_reply.headers()[0].second, std::string("mic1"));
  CHECK_EQ(parsed_reply.headers()[1].first, std::string("ServiceType"));
  CHECK_EQ(parsed_reply.headers()[1].second, std::string("2"));
  CHECK_EQ(parsed_reply.headers()[2].first, std::string("DataSessionID"));
  CHECK_EQ(parsed_reply.headers()[2].second, std::string("7"));
  CHECK_EQ(parsed_reply.headers()[3].first, std::string("CSeq"));
  CHECK_EQ(parsed_reply.headers()[3].second, std::string("3"));

  /* 能力协商：11 个头部、顺序固定、Codec 是**压缩标志**（AAC⇒1、PCM⇒0）✓ */
  const DmsdpMessage options = DmsdpMessage::parse(mic_options_message("7", 5, MicCodec::AAC));
  CHECK_EQ(options.start_line(), std::string("OPTIONS * DMSDP/1.0"));
  CHECK_EQ(options.headers().size(), std::size_t{11});
  const char* names[11] = {"ServiceID", "ServiceType", "DataSessionID", "CSeq", "CryptoVer",
                           "CryptoAbility", "CryptoAlg", "Fillp", "TCP", "Codec", "Simple"};
  bool order_ok = true;
  for (int i = 0; i < 11; ++i) {
    if (options.headers()[static_cast<std::size_t>(i)].first != names[i]) order_ok = false;
  }
  CHECK_TRUE(order_ok);
  CHECK_EQ(options.headers()[4].second, std::string("1"));       // CryptoVer
  CHECK_EQ(options.headers()[5].second, std::string("222"));     // CryptoAbility
  CHECK_EQ(options.headers()[6].second, std::string("aes128-ctr"));
  CHECK_EQ(options.headers()[7].second, std::string("0"));       // Fillp=0
  CHECK_EQ(options.headers()[8].second, std::string("1"));       // TCP=1（手机来连车机 ✓）
  CHECK_EQ(options.headers()[9].second, std::string("1"));       // AAC ⇒ 压缩标志 1 ✓
  CHECK_EQ(options.headers()[10].second, std::string("1"));      // Simple=1
  const DmsdpMessage options_pcm = DmsdpMessage::parse(mic_options_message("7", 5, MicCodec::PCM));
  CHECK_EQ(options_pcm.headers()[9].second, std::string("0"));   // PCM ⇒ 0 ✓
}

HICAR7_TEST(mic_setup_reply_carries_client_port_and_server_port) {
  const std::string text = as_text(mic_setup_reply_message("7", "3", 5000, -1, 6000));
  /* Transport 逐字节：client_port 原样带回、server_port 是 `S--1` ✓ */
  CHECK_TRUE(text.find("Transport: RTP/AVP/UDP;unicast;client_port=5000--1;server_port=6000--1\r\n") !=
             std::string::npos);
  /* 行尾是 CRLF、头部之后有空行 ✓ */
  CHECK_TRUE(text.find("\r\n\r\n") != std::string::npos);
  const DmsdpMessage parsed = DmsdpMessage::parse(mic_setup_reply_message("7", "3", 5000, -1, 6000));
  CHECK_EQ(parsed.headers().size(), std::size_t{5});
  CHECK_EQ(parsed.headers()[4].first, std::string("Transport"));
  CHECK_EQ(parsed.header("Transport").value_or(""),
           std::string("RTP/AVP/UDP;unicast;client_port=5000--1;server_port=6000--1"));
}
