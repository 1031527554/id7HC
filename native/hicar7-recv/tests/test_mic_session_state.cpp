// SPDX-License-Identifier: GPL-3.0-only
// 麦克风会话**状态机**的用例（第 155 轮写代码、本轮补上 ✓）。
// 每个迁移单独测：状态机只产出"要发的文本/两个动作标志/帧/事件"，不碰 I/O ✓。
// 时间戳断言用**解开帧读 RTP 头**的办法（与打包器用例同一套 ✓）。
#include "dmsdp/audio/mic_session_state.h"

#include "check.h"

#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

#include "common/aes_ctr.h"
#include "common/error.h"

using hicar7::common::AesCtr;
using hicar7::common::Bytes;
using hicar7::common::RandomSource;
using hicar7::dmsdp::DmsdpMessage;
using hicar7::dmsdp::audio::MicActions;
using hicar7::dmsdp::audio::MicCodec;
using hicar7::dmsdp::audio::MicEndReason;
using hicar7::dmsdp::audio::MicEvent;
using hicar7::dmsdp::audio::MicPacketizer;
using hicar7::dmsdp::audio::MicProfile;
using hicar7::dmsdp::audio::MicSessionState;

namespace {

struct CountingRandom : public RandomSource {
  std::uint8_t next = 0;
  void next_bytes(std::uint8_t* out, std::size_t count) override {
    for (std::size_t i = 0; i < count; ++i) out[i] = static_cast<std::uint8_t>(next++);
  }
};

Bytes key16() {
  Bytes key(16);
  for (std::size_t i = 0; i < key.size(); ++i) key[i] = static_cast<std::uint8_t>(i + 1);
  return key;
}

Bytes text_bytes(const std::string& text) {
  Bytes out;
  for (char c : text) out.push_back(static_cast<std::uint8_t>(c));
  return out;
}

/** 一条手机来的请求（默认按触发用）。 */
DmsdpMessage trigger(const std::string& session_id, const std::string& para,
                     const std::string& trigger_value, const std::string& simple = "1",
                     const std::string& cseq = "3") {
  std::vector<DmsdpMessage::Header> headers = {
      {"ServiceID", "mic1"},  {"ServiceType", "2"}, {"DataSessionID", session_id},
      {"Simple", simple},     {"CSeq", cseq},       {"ParaAudio", para}};
  return DmsdpMessage("SET_PARAMETER * DMSDP/1.0", headers,
                      text_bytes("msdp_trigger_method: " + trigger_value + "\r\n"));
}

DmsdpMessage setup_request(const std::string& session_id, const std::string& transport,
                           const std::string& cseq = "4") {
  std::vector<DmsdpMessage::Header> headers = {
      {"ServiceID", "mic1"}, {"ServiceType", "2"}, {"DataSessionID", session_id},
      {"CSeq", cseq},        {"Transport", transport}};
  return DmsdpMessage("SETUP * DMSDP/1.0", headers, Bytes());
}

/** 解开一帧、读 RTP 时间戳（偏移 4，BE32 ✓）。 */
std::uint32_t rtp_timestamp(const AesCtr& cipher, const Bytes& frame) {
  const Bytes plain = cipher.open(frame.data(), frame.size(), MicPacketizer::FRAME_HEADER,
                                  frame.size() - MicPacketizer::FRAME_HEADER);
  return (static_cast<std::uint32_t>(plain[4]) << 24) | (static_cast<std::uint32_t>(plain[5]) << 16) |
         (static_cast<std::uint32_t>(plain[6]) << 8) | static_cast<std::uint32_t>(plain[7]);
}

bool has_event(const std::vector<MicEvent>& events, MicEvent::Kind kind) {
  for (const MicEvent& event : events) {
    if (event.kind == kind) return true;
  }
  return false;
}

struct Rig {
  AesCtr cipher{key16()};
  CountingRandom random;
  int cseq = 1;
  MicSessionState session;

  explicit Rig(const std::optional<long long>& phone_us = std::nullopt)
      : session(MicProfile::pcm_16k_mono(), cipher, random, [this] { return cseq++; },
                [phone_us](long) { return phone_us; }) {}
};

} // namespace

HICAR7_TEST(mic_state_options_trigger_replies_and_starts_negotiation) {
  Rig rig;
  MicActions actions;
  const DmsdpMessage request = trigger("7", "SampleRate=16000;ChannelNum=1;Format=16", "OPTIONS");
  CHECK_TRUE(rig.session.accepts(request));           // 请求按 ServiceID 认领 ✓
  rig.session.on_message(request, 1000, &actions);

  CHECK_TRUE(rig.session.state() == MicSessionState::State::kNegotiating);
  CHECK_EQ(actions.texts.size(), std::size_t{2});     // 先 200，再能力协商 ✓
  const DmsdpMessage reply = DmsdpMessage::parse(actions.texts[0]);
  CHECK_EQ(reply.start_line(), std::string("DMSDP/1.0 200 OK"));
  CHECK_EQ(reply.header("ServiceID").value_or(""), std::string("mic1"));
  CHECK_EQ(reply.header("DataSessionID").value_or(""), std::string("7"));
  CHECK_EQ(reply.header("CSeq").value_or(""), std::string("3"));
  const DmsdpMessage options = DmsdpMessage::parse(actions.texts[1]);
  CHECK_EQ(options.start_line(), std::string("OPTIONS * DMSDP/1.0"));
  CHECK_EQ(options.headers().size(), std::size_t{11});
  CHECK_EQ(options.header("Codec").value_or(""), std::string("0"));   // 16k 单声道 ⇒ PCM ⇒ 0 ✓
  CHECK_TRUE(has_event(rig.session.events(), MicEvent::Kind::kRequested));

  /* 响应按"是不是本机发出的 OPTIONS 的 CSeq"认领 ✓ */
  DmsdpMessage response("DMSDP/1.0 200 OK", {{"CSeq", "1"}}, Bytes());
  CHECK_TRUE(rig.session.accepts(response));
  DmsdpMessage foreign("DMSDP/1.0 200 OK", {{"CSeq", "99"}}, Bytes());
  CHECK_TRUE(!rig.session.accepts(foreign));
}

HICAR7_TEST(mic_state_rejects_non_simple_and_bad_headers_without_reply) {
  {
    Rig rig;
    MicActions actions;
    rig.session.on_message(trigger("7", "SampleRate=16000", "OPTIONS", /*simple=*/"0"), 1, &actions);
    CHECK_TRUE(rig.session.state() == MicSessionState::State::kIdle);   // 不进入会话 ✓
    CHECK_EQ(actions.texts.size(), std::size_t{0});                    // **不回应** ✓
  }
  {
    Rig rig;
    MicActions actions;
    rig.session.on_message(trigger("7", "SampleRate=16000", "OPTIONS", "1", /*cseq=*/""), 1, &actions);
    CHECK_EQ(actions.texts.size(), std::size_t{0});
    CHECK_TRUE(rig.session.state() == MicSessionState::State::kIdle);
  }
  {
    Rig rig;
    MicActions actions;
    rig.session.on_message(trigger("not-a-number", "SampleRate=16000", "OPTIONS"), 1, &actions);
    CHECK_EQ(actions.texts.size(), std::size_t{0});
    CHECK_TRUE(rig.session.state() == MicSessionState::State::kIdle);
  }
}

HICAR7_TEST(mic_state_setup_then_listener_ready_replies_with_ports) {
  Rig rig;
  MicActions actions;
  rig.session.on_message(trigger("7", "SampleRate=16000;ChannelNum=1;Format=16", "OPTIONS"), 1,
                         &actions);
  actions.texts.clear();
  rig.session.on_message(setup_request("7", "RTP/AVP/UDP;unicast;client_port=5000--1"), 2, &actions);
  CHECK_TRUE(rig.session.state() == MicSessionState::State::kSettingUp);
  CHECK_TRUE(actions.open_listener);                     // 要求外部开监听 ✓
  CHECK_TRUE(has_event(rig.session.events(), MicEvent::Kind::kSetupReceived));

  actions = MicActions{};
  rig.session.listener_ready(6000, &actions);
  CHECK_TRUE(rig.session.state() == MicSessionState::State::kListening);
  CHECK_EQ(rig.session.server_port(), 6000);
  CHECK_EQ(actions.texts.size(), std::size_t{1});
  const DmsdpMessage reply = DmsdpMessage::parse(actions.texts[0]);
  CHECK_EQ(reply.header("Transport").value_or(""),
           std::string("RTP/AVP/UDP;unicast;client_port=5000--1;server_port=6000--1"));
  CHECK_TRUE(has_event(rig.session.events(), MicEvent::Kind::kSetupAnswered));
}

HICAR7_TEST(mic_state_streaming_aligns_timestamp_and_continues_after_parameter_change) {
  Rig rig(/*phone_us=*/1000000);            // 手机时钟 1 秒 ⇒ 90kHz 下为 90000 ✓
  MicActions actions;
  rig.session.on_message(trigger("7", "SampleRate=16000;ChannelNum=1;Format=16", "OPTIONS"), 1,
                         &actions);
  rig.session.on_message(setup_request("7", "client_port=5000--1"), 2, &actions);
  rig.session.listener_ready(6000, &actions);
  actions = MicActions{};
  rig.session.on_connected(1005, &actions);
  CHECK_TRUE(rig.session.state() == MicSessionState::State::kStreaming);
  CHECK_TRUE(has_event(rig.session.events(), MicEvent::Kind::kStarted));

  /* 20ms @16k 单声道 = 640 字节 = 320 帧 */
  const Bytes audio(640, 0x5A);
  actions = MicActions{};
  rig.session.send_audio(audio.data(), audio.size(), 0, audio.size(), &actions);
  CHECK_EQ(actions.frames.size(), std::size_t{1});
  CHECK_EQ(rtp_timestamp(rig.cipher, actions.frames[0]), std::uint32_t{90000});   // 起点=手机时钟 ✓

  /* 第二块：时间戳应按**采样数**推进 320 帧 ⇒ 90000 + 320×90000/16000 = 91800 ✓ */
  actions = MicActions{};
  rig.session.send_audio(audio.data(), audio.size(), 0, audio.size(), &actions);
  CHECK_EQ(rtp_timestamp(rig.cipher, actions.frames[0]), std::uint32_t{90000 + 1800});

  /* 手机改参数（16k→8k）：应从**当前时间戳**接着数 ✓ */
  std::vector<DmsdpMessage::Header> headers = {{"ServiceID", "mic1"}, {"DataSessionID", "7"},
                                               {"CSeq", "9"}, {"AudioParameter",
                                                               "SampleRate=8000;ChannelNum=1;Format=16"}};
  DmsdpMessage change("SET_PARAMETER * DMSDP/1.0", headers, Bytes());
  actions = MicActions{};
  rig.session.on_message(change, 1100, &actions);
  CHECK_TRUE(has_event(rig.session.events(), MicEvent::Kind::kParametersChanged));
  CHECK_EQ(actions.texts.size(), std::size_t{1});        // 回 200 ✓

  const Bytes small(160, 0x11);                          // 20ms @8k 单声道 = 160 字节 ✓
  actions = MicActions{};
  rig.session.send_audio(small.data(), small.size(), 0, small.size(), &actions);
  /* 变更时已送出 640 帧（两块）⇒ 当前时间戳 = 90000 + 640×90000/16000 = **93600** ✓，新参数从它接着数 ✓ */
  CHECK_EQ(rtp_timestamp(rig.cipher, actions.frames[0]), std::uint32_t{93600});
}

HICAR7_TEST(mic_state_teardown_gives_summary_and_replacement_ends_old_session) {
  Rig rig;
  MicActions actions;
  rig.session.on_message(trigger("7", "SampleRate=16000;ChannelNum=1;Format=16", "OPTIONS"), 1,
                         &actions);
  rig.session.on_message(setup_request("7", "client_port=5000--1"), 2, &actions);
  rig.session.listener_ready(6000, &actions);
  rig.session.on_connected(3, &actions);

  /* 未连上之前送声音：丢弃并计数 ✓（这里先测"连接后送一块"再拆） */
  const Bytes audio(640, 0x22);
  actions = MicActions{};
  rig.session.send_audio(audio.data(), audio.size(), 0, audio.size(), &actions);
  CHECK_EQ(actions.frames.size(), std::size_t{1});

  /* 手机拆除 ⇒ 回 200 + 结束 + 汇总 ✓ */
  actions = MicActions{};
  rig.session.on_message(trigger("7", "", "TEARDOWN", "1", "5"), 4, &actions);
  CHECK_TRUE(rig.session.state() == MicSessionState::State::kIdle);
  CHECK_TRUE(actions.close_transport);                    // 关连接 ✓
  CHECK_TRUE(rig.session.last_summary().has_value());
  const auto& summary = *rig.session.last_summary();
  CHECK_EQ(summary.data_session_id, std::string("7"));
  CHECK_EQ(summary.server_port, 6000);
  CHECK_TRUE(summary.connected);
  CHECK_EQ(summary.packets, std::uint64_t{1});
  CHECK_TRUE(summary.audio_millis >= 20);
  bool stopped_reason_ok = false;
  for (const MicEvent& event : rig.session.events()) {
    if (event.kind == MicEvent::Kind::kStopped && event.reason == MicEndReason::kPeerTeardown) {
      stopped_reason_ok = true;
    }
  }
  CHECK_TRUE(stopped_reason_ok);

  /* 新的会话替换旧的：先结束旧的（REPLACED）✓ */
  MicActions second;
  rig.session.clear_events();
  rig.session.on_message(trigger("7", "SampleRate=16000;ChannelNum=1;Format=16", "OPTIONS"), 5,
                         &second);
  rig.session.on_message(trigger("8", "SampleRate=16000;ChannelNum=1;Format=16", "OPTIONS"), 6,
                         &second);
  bool replaced = false;
  for (const MicEvent& event : rig.session.events()) {
    if (event.kind == MicEvent::Kind::kStopped && event.reason == MicEndReason::kReplaced) {
      replaced = true;
    }
  }
  CHECK_TRUE(replaced);
  CHECK_TRUE(rig.session.state() == MicSessionState::State::kNegotiating);   // 新会话在协商 ✓
  CHECK_EQ(rig.session.parameters()->data_session_id, std::string("8"));
}

HICAR7_TEST(mic_state_send_before_connect_drops_and_listener_without_setup_closes) {
  Rig rig;
  MicActions actions;
  rig.session.on_message(trigger("7", "SampleRate=16000;ChannelNum=1;Format=16", "OPTIONS"), 1,
                         &actions);
  /* 还没开监听就送声音 ⇒ 丢弃、不出帧 ✓ */
  const Bytes audio(640, 0x33);
  actions = MicActions{};
  rig.session.send_audio(audio.data(), audio.size(), 0, audio.size(), &actions);
  CHECK_EQ(actions.frames.size(), std::size_t{0});

  /* 没有在等 SETUP 时端口开好了 ⇒ 记诊断 + 要求关掉 ✓ */
  actions = MicActions{};
  rig.session.listener_ready(7000, &actions);
  CHECK_TRUE(actions.close_transport);
  CHECK_TRUE(rig.session.state() == MicSessionState::State::kNegotiating);   // 状态不变 ✓
}
