// SPDX-License-Identifier: GPL-3.0-only
// 音频数据会话状态机的测试：**只断言动作序列**（状态机不做 I/O），
// 外加 SETUP 的字节精确、建立/连接/收字节、拒绝、拆除、以及"应答了却不连"→改 UDP。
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
using hicar7::dmsdp::audio::AudioDataPlane;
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

/** 动作序列的简写：`SendText,StartListener,Note`。 */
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

const AudioSessionAction* first_of(const std::vector<AudioSessionAction>& actions,
                                   AudioSessionAction::Kind kind) {
  for (const AudioSessionAction& action : actions) {
    if (action.kind == kind) return &action;
  }
  return nullptr;
}

struct FakePlane : public AudioDataPlane {
  int feeds = 0;
  std::size_t last_length = 0;
  int finishes = 0;
  void feed(const std::uint8_t*, std::size_t, std::size_t, std::size_t length) override {
    feeds += 1;
    last_length = length;
  }
  void finish() override { finishes += 1; }
};

/** 手机请求一条音频数据会话（带会话号与音频参数）。 */
DmsdpMessage audio_trigger(const std::string& session_id, int cseq = 7) {
  return parse_text("SET_PARAMETER * DMSDP/1.0\nServiceID: speaker1\nServiceType: 3\nDataSessionID: " +
                    session_id + "\nCSeq: " + std::to_string(cseq) +
                    "\nAudioParameter: {\"SampleRate\":48000}\n\n");
}

} // namespace

HICAR7_TEST(audio_session_trigger_starts_stream_and_sends_byte_exact_setup) {
  AudioSession session{AudioSessionConfig{}};
  const std::vector<AudioSessionAction> actions = session.on_message(audio_trigger("42"), 100);
  CHECK_EQ(kinds(actions), std::string("SendText,StartListener,Note,Note"));
  CHECK_TRUE(session.active());
  CHECK_EQ(*session.data_session_id(), std::string("42"));

  /* 200 应答的会话号取自触发消息，CSeq 用手机的 */
  const AudioSessionAction* reply = first_of(actions, AudioSessionAction::Kind::SendText);
  CHECK_TRUE(reply != nullptr);
  CHECK_TRUE(reply->text == hicar7::dmsdp::audio::reply_message("speaker1", "42", "7"));

  const AudioSessionAction* listener = first_of(actions, AudioSessionAction::Kind::StartListener);
  CHECK_EQ(listener->port, 0);                       // 0 = 平台自选端口
  CHECK_TRUE(listener->transport == AudioTransport::TCP);

  const std::vector<AudioSessionAction> setup_actions = session.on_listener_ready(5000, 110);
  CHECK_EQ(kinds(setup_actions), std::string("SendText,Note"));
  const AudioSessionAction* setup = first_of(setup_actions, AudioSessionAction::Kind::SendText);
  CHECK_TRUE(setup->text == hicar7::dmsdp::audio::setup_message("speaker1", "42", 1, 5000,
                                                                AudioTransport::TCP, AudioCodec::PCM));
  CHECK_TRUE(!(session.established()));

  /* 再来一次触发：已有进行中的会话 → 只回 200（另外记一条"已有会话"与一条"音频参数"） */
  const std::vector<AudioSessionAction> again = session.on_message(audio_trigger("42"), 120);
  CHECK_EQ(kinds(again), std::string("SendText,Note,Note"));
}

HICAR7_TEST(audio_session_options_only_replies_and_stays_idle) {
  AudioSession session{AudioSessionConfig{}};
  const DmsdpMessage options =
      parse_text("SET_PARAMETER * DMSDP/1.0\nServiceID: speaker1\nServiceType: 3\nCSeq: 3\n\n"
                 "msdp_trigger_method: OPTIONS\n");
  const std::vector<AudioSessionAction> actions = session.on_message(options, 100);
  CHECK_EQ(kinds(actions), std::string("SendText,Note"));
  CHECK_TRUE(!(session.active()));
  CHECK_EQ(session.summary().setups_sent, std::int64_t{0});
}

HICAR7_TEST(audio_session_answer_then_connect_creates_data_plane_and_counts_bytes) {
  AudioSession session{AudioSessionConfig{}};
  session.on_message(audio_trigger("42"), 100);
  session.on_listener_ready(5000, 110);

  const std::vector<AudioSessionAction> answered =
      session.on_message(parse_text("DMSDP/1.0 200 OK\nCSeq: 1\n\n"), 200);
  CHECK_EQ(kinds(answered), std::string("Note"));
  CHECK_TRUE(session.established());
  CHECK_TRUE(!session.connected());

  const std::vector<AudioSessionAction> connected = session.on_connected(300);
  CHECK_EQ(kinds(connected), std::string("DataPlaneReady,Note"));
  CHECK_TRUE(session.connected());

  FakePlane plane;
  session.set_data_plane(std::make_unique<FakePlane>());
  // 用假平面记录（上面注入的空平面已被替换，这里再取一次指针避免悬垂）
  FakePlane* real = static_cast<FakePlane*>(session.data_plane());
  const Bytes payload = {1, 2, 3, 4, 5};
  session.feed(payload.data(), payload.size(), 0, payload.size());
  CHECK_EQ(session.bytes_received(), std::int64_t{5});
  CHECK_EQ(real->feeds, 1);
  CHECK_EQ(real->last_length, std::size_t{5});
  CHECK_EQ(session.summary().data_bytes, std::int64_t{5});
  (void)plane;
}

HICAR7_TEST(audio_session_refused_setup_is_counted_and_not_established) {
  AudioSession session{AudioSessionConfig{}};
  session.on_message(audio_trigger("42"), 100);
  session.on_listener_ready(5000, 110);
  const std::vector<AudioSessionAction> refused =
      session.on_message(parse_text("DMSDP/1.0 400 Bad Request\nCSeq: 1\n\n"), 200);
  CHECK_EQ(kinds(refused), std::string("Note"));
  CHECK_TRUE(!session.established());
  CHECK_EQ(session.summary().setups_refused, std::int64_t{1});
  CHECK_EQ(session.summary().setup_answers, std::int64_t{1});
}

HICAR7_TEST(audio_session_teardown_ends_the_stream) {
  AudioSession session{AudioSessionConfig{}};
  session.on_message(audio_trigger("42"), 100);
  session.on_listener_ready(5000, 110);
  session.on_message(parse_text("DMSDP/1.0 200 OK\nCSeq: 1\n\n"), 200);
  session.on_connected(300);

  const DmsdpMessage teardown =
      parse_text("SET_PARAMETER * DMSDP/1.0\nServiceID: speaker1\nServiceType: 3\nDataSessionID: 42\n"
                 "CSeq: 9\n\nmsdp_trigger_method: TEARDOWN\n");
  const std::vector<AudioSessionAction> actions = session.on_message(teardown, 400);
  CHECK_EQ(kinds(actions), std::string("SendText,StopListener,Note"));
  CHECK_TRUE(!(session.active()));
  CHECK_EQ(session.summary().teardowns, std::int64_t{1});
}

HICAR7_TEST(audio_session_counts_accepted_but_no_connect_and_falls_back_to_udp) {
  AudioSessionConfig config;
  config.accepted_no_connect_millis = 1000;
  config.accepted_no_connect_sessions = 2;
  AudioSession session{config};
  session.on_message(audio_trigger("42"), 100);
  session.on_listener_ready(5000, 110);
  session.on_message(parse_text("DMSDP/1.0 200 OK\nCSeq: 1\n\n"), 200);

  /* 应答在 t=200；阈值 1000ms：t=900 还没到，t=1500 算第一次，t=2600 算第二次 */
  const std::vector<AudioSessionAction> first = session.tick(900);
  CHECK_EQ(kinds(first), std::string(""));
  const std::vector<AudioSessionAction> second = session.tick(1500);
  CHECK_EQ(kinds(second), std::string("Note"));
  CHECK_EQ(session.summary().accepted_no_connect, std::int64_t{1});
  CHECK_TRUE(!session.udp_fallback());

  const std::vector<AudioSessionAction> third = session.tick(2600);   // 第二次
  /* 计数 Note + end_stream 的 StopListener/Note + 改用 UDP 的说明 Note */
  CHECK_EQ(kinds(third), std::string("Note,StopListener,Note,Note"));
  CHECK_TRUE(session.udp_fallback());
  CHECK_TRUE(!(session.active()));

  /* 下一次触发应当直接开 UDP */
  const std::vector<AudioSessionAction> retry = session.on_message(audio_trigger("43"), 5000);
  const AudioSessionAction* listener = first_of(retry, AudioSessionAction::Kind::StartListener);
  CHECK_TRUE(listener != nullptr);
  CHECK_TRUE(listener->transport == AudioTransport::UDP);
}

HICAR7_TEST(audio_session_old_phone_version_uses_udp_from_the_start) {
  AudioSessionConfig config;
  config.tcp_min_hicar_major = 15;
  AudioSession session{config};
  session.on_peer_version("14.2.0");
  const std::vector<AudioSessionAction> actions = session.on_message(audio_trigger("42"), 100);
  const AudioSessionAction* listener = first_of(actions, AudioSessionAction::Kind::StartListener);
  CHECK_TRUE(listener != nullptr);
  CHECK_TRUE(listener->transport == AudioTransport::UDP);
}

HICAR7_TEST(audio_session_accepts_only_its_own_cseq_and_recovers_from_listener_failure) {
  AudioSession session{AudioSessionConfig{}};
  CHECK_TRUE(session.accepts(audio_trigger("42")));
  CHECK_TRUE(!(session.accepts(parse_text("SET_PARAMETER * DMSDP/1.0\nServiceID: display1\nCSeq: 1\n\n"))));

  session.on_message(audio_trigger("42"), 100);
  session.on_listener_ready(5000, 110);
  /* 只有本机发出的 CSeq 才算本会话的应答 */
  CHECK_TRUE(session.accepts(parse_text("DMSDP/1.0 200 OK\nCSeq: 1\n\n")));
  CHECK_TRUE(!(session.accepts(parse_text("DMSDP/1.0 200 OK\nCSeq: 2\n\n"))));
  const std::vector<AudioSessionAction> stray =
      session.on_message(parse_text("DMSDP/1.0 200 OK\nCSeq: 2\n\n"), 200);
  CHECK_EQ(kinds(stray), std::string("Note"));

  /* 端口开不出来：回到 idle，可以重来 */
  const std::vector<AudioSessionAction> failed = session.on_listener_failed("busy");
  CHECK_EQ(kinds(failed), std::string("Note"));
  CHECK_TRUE(!(session.active()));
}
