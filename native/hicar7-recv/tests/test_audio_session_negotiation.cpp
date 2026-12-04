// SPDX-License-Identifier: GPL-3.0-only
// 会话层与参数层之间的接口：触发消息里的 `ParaAudio` 必须变成会话的"协商结果"，
// 平台据此才能建数据面（采样率/声道/位深/编码/传输）。
#include "dmsdp/audio/audio_session.h"

#include "check.h"
#include "common/bytes.h"
#include "dmsdp/audio/audio_session_messages.h"
#include "dmsdp/dmsdp_message.h"

#include <string>
#include <vector>

using hicar7::common::Bytes;
using hicar7::dmsdp::DmsdpMessage;
using hicar7::dmsdp::audio::AudioCodec;
using hicar7::dmsdp::audio::AudioSession;
using hicar7::dmsdp::audio::AudioSessionAction;
using hicar7::dmsdp::audio::AudioSessionConfig;
using hicar7::dmsdp::audio::AudioTransport;

namespace {

Bytes crlf(const std::string& text) {
  Bytes out;
  for (const char c : text) {
    if (c == '\n') out.push_back('\r');
    out.push_back(static_cast<std::uint8_t>(c));
  }
  return out;
}

DmsdpMessage parse_text(const std::string& text) { return DmsdpMessage::parse(crlf(text)); }

std::string kinds(const std::vector<AudioSessionAction>& actions) {
  std::string out;
  for (std::size_t i = 0; i < actions.size(); ++i) {
    if (i != 0) out += ",";
    switch (actions[i].kind) {
      case AudioSessionAction::Kind::StartListener: out += "StartListener"; break;
      case AudioSessionAction::Kind::StopListener: out += "StopListener"; break;
      case AudioSessionAction::Kind::SendText: out += "SendText"; break;
      case AudioSessionAction::Kind::DataPlaneReady: out += "DataPlaneReady"; break;
      case AudioSessionAction::Kind::Focus: out += "Focus"; break;
      case AudioSessionAction::Kind::Note: out += "Note"; break;
    }
  }
  return out;
}

} // namespace

HICAR7_TEST(audio_session_exposes_para_audio_as_negotiated_stream) {
  AudioSession session{AudioSessionConfig{}};
  const DmsdpMessage trigger = parse_text(
      "SET_PARAMETER * DMSDP/1.0\nServiceID: speaker1\nServiceType: 3\nDataSessionID: 42\nCSeq: 5\n"
      "ParaAudio: SampleRate=44100;Format=24;ChannelNum=1;Codec=1\n\n");
  const std::vector<AudioSessionAction> actions = session.on_message(trigger, 100);
  CHECK_EQ(kinds(actions), std::string("SendText,StartListener,Note"));

  CHECK_TRUE(session.negotiated().has_value());
  const hicar7::dmsdp::audio::AudioStreamInfo& info = *session.negotiated();
  CHECK_EQ(info.data_session_id, std::string("42"));
  CHECK_EQ(info.sample_rate, 44100);
  CHECK_EQ(info.channels, 1);
  CHECK_EQ(info.bits_per_sample, 24);
  CHECK_EQ(info.requested_codec.value_or(-1), 1);
  CHECK_TRUE(info.transport == AudioTransport::TCP);
  CHECK_TRUE(info.codec == AudioCodec::PCM);   // 车机要求的编码（本例是配置里的 PCM）
}

HICAR7_TEST(audio_session_without_para_audio_uses_defaults) {
  AudioSession session{AudioSessionConfig{}};
  const DmsdpMessage trigger = parse_text(
      "SET_PARAMETER * DMSDP/1.0\nServiceID: speaker1\nServiceType: 3\nDataSessionID: 42\nCSeq: 5\n\n");
  session.on_message(trigger, 100);
  CHECK_TRUE(session.negotiated().has_value());
  CHECK_EQ(session.negotiated()->sample_rate, 48000);
  CHECK_EQ(session.negotiated()->channels, 2);
  CHECK_EQ(session.negotiated()->bits_per_sample, 16);
  CHECK_TRUE(!session.negotiated()->requested_codec.has_value());
}
