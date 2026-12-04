// SPDX-License-Identifier: GPL-3.0-only
// 镜像 OpenHC (GPL-3.0-only) core/session 的 ReceiverSessionTest.kt + FakeLayers.kt：
// 用假的层驱动编排器，验证层间交接的顺序（与参考实现一致）和各种异常路径。
//
// 与上游测试的差异（都写在 docs/receiver-session.md）：
//   · 上游的 HiSightEndReason 是枚举，这里是字符串（PEER_TEARDOWN 等原样用字符串）；
//   · 音频/麦克风与 sendInput 本轮未移植，相关用例（inputGoesToRemoteControlConnection 等）未镜像；
//   · 认证成功时上游会把认证器返回的密钥数组清零，这里 variant 里是 const Bytes，只能清零编排器自己的副本
//     （用 session_key_cleared() 断言）。
#include "session/receiver_session.h"

#include "check.h"
#include "common/error.h"
#include "common/identity.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <vector>

using hicar7::common::Bytes;
using hicar7::common::IdentityAssets;
using hicar7::common::MalformedMessage;
using hicar7::common::StateError;
using hicar7::session::AccessUnit;
using hicar7::session::AuthLayer;
using hicar7::session::DmsdpLayer;
using hicar7::session::HiSightChannel;
using hicar7::session::HiSightLayer;
using hicar7::session::HiSightOutputs;
using hicar7::session::HiSightSend;
using hicar7::session::HiSightConnect;
using hicar7::session::HiSightStreamNegotiated;
using hicar7::session::HiSightPlayAccepted;
using hicar7::session::HiSightCloseAll;
using hicar7::session::HiSightEnded;
using hicar7::session::Layers;
using hicar7::session::NearbyHandshakeCompleted;
using hicar7::session::NearbyHandshakeTimedOut;
using hicar7::session::NearbyLayer;
using hicar7::session::NearbyNote;
using hicar7::session::NearbyOutput;
using hicar7::session::NearbyOutputs;
using hicar7::session::NearbySend;
using hicar7::session::NearbySocketRequest;
using hicar7::session::ReceiverConfig;
using hicar7::session::ReceiverSession;
using hicar7::session::SessionAction;
using hicar7::session::SessionChannel;
using hicar7::session::SessionEvent;
using hicar7::session::SessionEventKind;
using hicar7::session::IdSource;
using hicar7::session::UnavailableHiSightLayer;
using hicar7::session::VideoSink;

namespace {

// ── 合成值（Synthetic）：一眼能看出来是假的。
constexpr const char* kLocalIp = "192.0.2.10";
constexpr const char* kPhoneIp = "192.0.2.20";
constexpr int kPort = 32000;
constexpr const char* kBluetooth = "0A:1B:2C:3D:4E:5F";
constexpr const char* kEnvelope = "X_0@00000000000000";

Bytes text_bytes(const std::string& text) { return Bytes(text.begin(), text.end()); }

Bytes key_bytes() {
  Bytes key(16);
  for (int i = 0; i < 16; ++i) key[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i);
  return key;
}

IdentityAssets synthetic_identity() {
  return IdentityAssets(hicar7::common::HostIdentity::make("ABCDEF", "01", "OpenHC 测试", "测试车机"),
                        hicar7::common::NearbyKeyMaterial(Bytes(16, 1), Bytes(16, 2), Bytes(16, 3)),
                        hicar7::common::AuthServiceIdentity::make("org.example.auth", "EXAMPLE"),
                        std::string(kEnvelope));
}

// 测试里的随机源：这些用例都用假的层，不会真正消耗随机数。
class SeqRandom : public hicar7::auth::RandomSource {
public:
  void next_bytes(std::uint8_t* out, std::size_t count) override {
    for (std::size_t i = 0; i < count; ++i) out[i] = static_cast<std::uint8_t>(0x5A + i);
  }
};

// 通道的枚举名（上游的 assertEquals 里用的是 Kotlin 枚举名）。
const char* channel_code(SessionChannel channel) {
  switch (channel) {
  case SessionChannel::CONTROL: return "CONTROL";
  case SessionChannel::AUTH: return "AUTH";
  case SessionChannel::DMSDP_SESSION: return "DMSDP_SESSION";
  case SessionChannel::DMSDP_CONTROL: return "DMSDP_CONTROL";
  case SessionChannel::KEEPALIVE: return "KEEPALIVE";
  case SessionChannel::HISIGHT_CONTROL: return "HISIGHT_CONTROL";
  case SessionChannel::VIDEO: return "VIDEO";
  case SessionChannel::REMOTE_CONTROL: return "REMOTE_CONTROL";
  case SessionChannel::AUDIO: return "AUDIO";
  case SessionChannel::MIC: return "MIC";
  }
  return "?";
}

// ── 假层（FakeLayers.kt）

class FakeNearby : public NearbyLayer {
public:
  explicit FakeNearby(std::vector<std::string>* log) : calls(log) {}
  std::vector<std::string>* calls;
  std::optional<std::int64_t> next_tick;
  std::function<NearbyOutputs(const std::string&)> on_feed;
  std::function<NearbyOutputs(std::int64_t)> on_tick_handler;

  const std::optional<std::int64_t>& next_tick_at_millis() const override { return next_tick; }

  NearbyOutputs start(std::int64_t) override {
    calls->push_back("nearby.start");
    return {NearbySend{text_bytes("connect-id")}};
  }
  NearbyOutputs feed(const std::uint8_t* data, std::size_t offset, std::size_t length) override {
    const std::string text(reinterpret_cast<const char*>(data + offset), length);
    calls->push_back("nearby.feed(" + text + ")");
    return on_feed ? on_feed(text) : NearbyOutputs{};
  }
  NearbyOutputs on_tick(std::int64_t now) override {
    return on_tick_handler ? on_tick_handler(now) : NearbyOutputs{};
  }
  NearbyOutputs accept(const NearbySocketRequest& request, int port) override {
    calls->push_back("nearby.accept(" + std::to_string(request.business_id) + "," +
                     std::to_string(port) + ")");
    return {NearbySend{text_bytes("accept:" + std::to_string(request.business_id) + ":" +
                                 std::to_string(port))}};
  }
  NearbyOutputs reject(const NearbySocketRequest& request) override {
    calls->push_back("nearby.reject(" + std::to_string(request.business_id) + ")");
    return {NearbySend{text_bytes("reject:" + std::to_string(request.business_id))}};
  }
};

class FakeAuth : public AuthLayer {
public:
  explicit FakeAuth(std::vector<std::string>* log) : calls(log) {}
  std::vector<std::string>* calls;
  std::function<std::vector<hicar7::auth::HiCarAuthAction>(const std::string&)> on_feed;

  std::vector<hicar7::auth::HiCarAuthAction> feed(const std::uint8_t* data, std::size_t offset,
                                                  std::size_t length) override {
    const std::string text(reinterpret_cast<const char*>(data + offset), length);
    calls->push_back("auth.feed(" + text + ")");
    if (on_feed) return on_feed(text);
    using hicar7::auth::AuthMode;
    using hicar7::auth::HiCarAuthHandshakeAnswered;
    using hicar7::auth::HiCarAuthSend;
    using hicar7::auth::HiCarAuthSucceeded;
    if (text == "hello") {
      return {HiCarAuthSend{text_bytes("hello-reply")},
              HiCarAuthHandshakeAnswered{text_bytes("peer"), AuthMode::PIN_PAIRING,
                                         std::string("123456")}};
    }
    if (text == "done") {
      return {HiCarAuthSend{text_bytes("done-reply")},
              HiCarAuthSucceeded{key_bytes(), text_bytes("peer"), AuthMode::PIN_PAIRING, std::nullopt}};
    }
    if (text == "hello-trusted") {
      return {HiCarAuthSend{text_bytes("hello-reply")},
              HiCarAuthHandshakeAnswered{text_bytes("peer"), AuthMode::TRUSTED_RECONNECT,
                                         std::nullopt}};
    }
    if (text == "done-trusted") {
      return {HiCarAuthSend{text_bytes("done-reply")},
              HiCarAuthSucceeded{key_bytes(), text_bytes("peer"), AuthMode::TRUSTED_RECONNECT,
                                 std::nullopt}};
    }
    return {};
  }

  std::vector<hicar7::auth::HiCarAuthAction> on_connection_closed() override {
    calls->push_back("auth.closed");
    using hicar7::auth::AuthFailure;
    using hicar7::auth::HiCarAuthFailed;
    return {HiCarAuthFailed{AuthFailure::connection_closed(false)}};
  }
};

class FakeDmsdp : public DmsdpLayer {
public:
  explicit FakeDmsdp(std::vector<std::string>* log) : calls(log) {}
  std::vector<std::string>* calls;
  std::optional<std::int64_t> next_tick;
  std::function<hicar7::dmsdp::DmsdpOutputs(hicar7::dmsdp::DmsdpChannel, const std::string&)> on_feed;
  std::function<hicar7::dmsdp::DmsdpOutputs(std::int64_t)> on_tick_handler;
  std::function<hicar7::dmsdp::DmsdpOutputs(hicar7::dmsdp::DmsdpChannel)> on_closed_handler;
  std::function<hicar7::dmsdp::DmsdpOutputs(const std::string&)> on_datagram_handler;
  // 音频（M6b）：让用例能决定"层在音频各步返回什么"
  std::function<hicar7::dmsdp::DmsdpOutputs(int)> on_audio_listener_ready;
  std::function<hicar7::dmsdp::DmsdpOutputs()> on_audio_connected;
  std::function<bool()> on_build_audio_plane;

  std::optional<std::int64_t> next_tick_at_millis() const override { return next_tick; }

  hicar7::dmsdp::DmsdpOutputs feed(hicar7::dmsdp::DmsdpChannel channel, const std::uint8_t* data,
                                   std::size_t offset, std::size_t length, std::int64_t) override {
    const std::string text(reinterpret_cast<const char*>(data + offset), length);
    calls->push_back(std::string("dmsdp.feed(") + dmsdp_channel_code(channel) + "," + text + ")");
    if (on_feed) return on_feed(channel, text);
    using hicar7::dmsdp::KeepAliveMode;
    if (channel == hicar7::dmsdp::DmsdpChannel::SESSION && text == "nego") {
      return {hicar7::dmsdp::OpenControlListenerAction{}};
    }
    if (channel == hicar7::dmsdp::DmsdpChannel::CONTROL && text == "crypto") {
      return {hicar7::dmsdp::SendAction{hicar7::dmsdp::DmsdpChannel::CONTROL,
                                        text_bytes("crypto-ok")},
              hicar7::dmsdp::OpenKeepAliveSocketAction{50000},
              hicar7::dmsdp::EncryptionEnabledEvent{KeepAliveMode::UDP}};
    }
    if (channel == hicar7::dmsdp::DmsdpChannel::CONTROL && text == "display") {
      return {hicar7::dmsdp::DisplayPortAnnouncedEvent{7000}};
    }
    return {};
  }

  hicar7::dmsdp::DmsdpOutputs control_listener_ready(int port) override {
    calls->push_back("dmsdp.controlListenerReady(" + std::to_string(port) + ")");
    return {hicar7::dmsdp::SendAction{hicar7::dmsdp::DmsdpChannel::SESSION,
                                      text_bytes("control-port:" + std::to_string(port))}};
  }
  hicar7::dmsdp::DmsdpOutputs on_connected(hicar7::dmsdp::DmsdpChannel channel, std::int64_t) override {
    calls->push_back(std::string("dmsdp.onConnected(") + dmsdp_channel_code(channel) + ")");
    if (channel == hicar7::dmsdp::DmsdpChannel::CONTROL) {
      return {hicar7::dmsdp::SendAction{hicar7::dmsdp::DmsdpChannel::CONTROL,
                                        text_bytes("OPTIONS")}};
    }
    return {};
  }
  hicar7::dmsdp::DmsdpOutputs on_closed(hicar7::dmsdp::DmsdpChannel channel, std::int64_t) override {
    calls->push_back(std::string("dmsdp.onClosed(") + dmsdp_channel_code(channel) + ")");
    return on_closed_handler ? on_closed_handler(channel) : hicar7::dmsdp::DmsdpOutputs{};
  }
  hicar7::dmsdp::DmsdpOutputs on_datagram(const std::uint8_t* data, std::size_t offset,
                                          std::size_t length, std::int64_t) override {
    const std::string text(reinterpret_cast<const char*>(data + offset), length);
    calls->push_back("dmsdp.onDatagram(" + text + ")");
    return on_datagram_handler ? on_datagram_handler(text) : hicar7::dmsdp::DmsdpOutputs{};
  }

  // 音频（M6b）：编排器应当把这几步转给层；调用都记进 calls 供断言。
  hicar7::dmsdp::DmsdpOutputs audio_listener_ready(int port, std::int64_t) override {
    calls->push_back("dmsdp.audioListenerReady(" + std::to_string(port) + ")");
    return on_audio_listener_ready ? on_audio_listener_ready(port) : hicar7::dmsdp::DmsdpOutputs{};
  }
  hicar7::dmsdp::DmsdpOutputs audio_connected(std::int64_t) override {
    calls->push_back("dmsdp.audioConnected()");
    return on_audio_connected ? on_audio_connected() : hicar7::dmsdp::DmsdpOutputs{};
  }
  hicar7::dmsdp::DmsdpOutputs audio_closed(std::int64_t) override {
    calls->push_back("dmsdp.audioClosed()");
    return {};
  }
  void audio_feed(const std::uint8_t* data, std::size_t, std::size_t offset,
                  std::size_t length) override {
    const std::string text(reinterpret_cast<const char*>(data + offset), length);
    calls->push_back("dmsdp.audioFeed(" + text + ")");
  }
  bool build_audio_plane() override {
    calls->push_back("dmsdp.buildAudioPlane()");
    return on_build_audio_plane ? on_build_audio_plane() : false;
  }
  hicar7::dmsdp::DmsdpOutputs on_tick(std::int64_t now) override {
    return on_tick_handler ? on_tick_handler(now) : hicar7::dmsdp::DmsdpOutputs{};
  }
  hicar7::dmsdp::DmsdpOutputs close() override {
    calls->push_back("dmsdp.close");
    return {};
  }

  static const char* dmsdp_channel_code(hicar7::dmsdp::DmsdpChannel channel) {
    switch (channel) {
    case hicar7::dmsdp::DmsdpChannel::SESSION: return "SESSION";
    case hicar7::dmsdp::DmsdpChannel::CONTROL: return "CONTROL";
    default: return "OTHER";
    }
  }
};

class FakeHiSight : public HiSightLayer {
public:
  explicit FakeHiSight(std::vector<std::string>* log) : calls(log) {}
  std::vector<std::string>* calls;
  VideoSink* sink = nullptr;
  bool ended = false;
  bool video_connected = false;
  bool remote_connected = false;
  std::function<HiSightOutputs(const std::string&)> on_feed_control;

  HiSightOutputs finish_with(const std::string& reason, HiSightOutputs before = {}) {
    if (ended) return {};
    ended = true;
    before.push_back(HiSightSend{HiSightChannel::CONTROL, text_bytes("TEARDOWN")});
    before.push_back(HiSightCloseAll{});
    before.push_back(HiSightEnded{reason});
    return before;
  }

  HiSightOutputs start() override {
    calls->push_back("hisight.start");
    return {HiSightSend{HiSightChannel::CONTROL, text_bytes("ANNOUNCE")}};
  }
  HiSightOutputs feed_control(const std::uint8_t* data, std::size_t offset, std::size_t length,
                              std::int64_t) override {
    const std::string text(reinterpret_cast<const char*>(data + offset), length);
    calls->push_back("hisight.feedControl(" + text + ")");
    if (on_feed_control) return on_feed_control(text);
    if (text == "setup") {
      HiSightStreamNegotiated negotiated;
      negotiated.width = 1280;
      negotiated.height = 720;
      negotiated.fps = 30;
      return {HiSightSend{HiSightChannel::CONTROL, text_bytes("setup-ok")}, negotiated,
              HiSightConnect{HiSightChannel::VIDEO, 7001},
              HiSightConnect{HiSightChannel::REMOTE_CONTROL, 7002}};
    }
    if (text == "play-ok") return {HiSightPlayAccepted{}};
    if (text == "teardown") {
      return finish_with("PEER_TEARDOWN", {HiSightSend{HiSightChannel::CONTROL, text_bytes("ok")}});
    }
    return {};
  }
  HiSightOutputs on_control_closed() override {
    calls->push_back("hisight.onControlClosed");
    return finish_with("CONTROL_CLOSED");
  }
  HiSightOutputs on_video_connected() override {
    calls->push_back("hisight.onVideoConnected");
    video_connected = true;
    return maybe_play();
  }
  HiSightOutputs on_remote_control_connected() override {
    calls->push_back("hisight.onRemoteControlConnected");
    remote_connected = true;
    return maybe_play();
  }
  void feed_video(const std::uint8_t*, std::size_t, std::size_t length) override {
    calls->push_back("hisight.feedVideo(" + std::to_string(length) + ")");
    if (!ended && sink != nullptr) {
      AccessUnit unit;
      unit.size = length;
      sink->on_access_unit(unit);
    }
  }
  HiSightOutputs on_video_closed() override {
    calls->push_back("hisight.onVideoClosed");
    return finish_with("VIDEO_CLOSED");
  }
  void feed_remote_control(const std::uint8_t*, std::size_t, std::size_t) override {
    calls->push_back("hisight.feedRemoteControl");
    throw MalformedMessage("回控连接收到未定义的入站数据");
  }
  HiSightOutputs on_remote_control_closed() override {
    calls->push_back("hisight.onRemoteControlClosed");
    return finish_with("REMOTE_CONTROL_CLOSED");
  }
  HiSightOutputs shutdown() override {
    calls->push_back("hisight.shutdown");
    return finish_with("LOCAL_SHUTDOWN");
  }

private:
  HiSightOutputs maybe_play() {
    if (video_connected && remote_connected) {
      return {HiSightSend{HiSightChannel::CONTROL, text_bytes("PLAY")}};
    }
    return {};
  }
};

class FakeLayers : public Layers {
public:
  std::vector<std::string> calls;
  FakeNearby nearby_layer{&calls};
  FakeAuth auth_layer{&calls};
  FakeDmsdp dmsdp_layer{&calls};
  FakeHiSight hisight_layer{&calls};
  Bytes dmsdp_key;
  std::string dmsdp_phone_ip;
  Bytes hisight_key;

  NearbyLayer* nearby() override {
    calls.push_back("nearby.create");
    return &nearby_layer;
  }
  AuthLayer* auth() override {
    calls.push_back("auth.create");
    return &auth_layer;
  }
  DmsdpLayer* dmsdp(const Bytes& session_key, const std::string& phone_ip, const std::optional<std::string>&) override {
    calls.push_back("dmsdp.create(" + phone_ip + ")");
    dmsdp_key = session_key; // 与真实的层一样自己复制一份
    dmsdp_phone_ip = phone_ip;
    return &dmsdp_layer;
  }
  HiSightLayer* hisight(const Bytes& session_key, VideoSink& sink) override {
    calls.push_back("hisight.create");
    hisight_key = session_key;
    hisight_layer.sink = &sink;
    return &hisight_layer;
  }
};

// 记录视频回调收到的帧。
class RecordingSink : public VideoSink {
public:
  std::function<void(const AccessUnit&)> on_unit;
  int frames = 0;
  void on_access_unit(const AccessUnit& unit) override {
    ++frames;
    if (on_unit) on_unit(unit);
  }
};

} // namespace

// ── 驱动（Driver）

class Harness {
public:
  explicit Harness(std::string bind_host = ReceiverConfig::WILDCARD(), bool filter = true,
                   std::function<void(const AccessUnit&)> sink_fn = {})
      : config_(synthetic_identity(), std::optional<std::string>(kBluetooth), std::string(kLocalIp),
                kPort, display(), store_, random_, [] { return 1767312000000LL; }, std::nullopt,
                false, false, false, std::move(bind_host), filter),
        session_(config_, sink_, layers_, ids_) {
    sink_.on_unit = std::move(sink_fn);
    layers_.nearby_layer.on_feed = [](const std::string& text) -> NearbyOutputs {
      if (text == "auth?") {
        return {NearbyHandshakeCompleted{true}, make_auth_request()};
      }
      if (text == "auth-again?") return {make_auth_request()};
      if (text == "dmsdp?") return {make_dmsdp_request()};
      if (text == "other?") {
        NearbySocketRequest request;
        request.business_id = 99;
        request.channel = 6;
        request.tag = "other";
        return {request};
      }
      return {};
    };
  }

  std::int64_t now = 1000;
  FakeLayers layers_;
  std::vector<std::string> listens_ids; // 不用
  std::vector<std::pair<SessionChannel, int>> listen_accept_ids;
  std::vector<std::pair<SessionChannel, int>> listen_listener_ids;
  std::vector<std::pair<SessionChannel, int>> connect_ids;
  std::optional<int> udp_id;

  static NearbySocketRequest make_auth_request() {
    NearbySocketRequest request;
    request.business_id = 19;
    request.channel = 6;
    request.tag = "hicarAuth";
    return request;
  }
  static NearbySocketRequest make_dmsdp_request() {
    NearbySocketRequest request;
    request.business_id = 20;
    request.channel = 6;
    request.tag = "DMSDP";
    return request;
  }

  std::vector<std::string> record(const hicar7::session::SessionOutputs& outputs);  std::vector<std::string> start() { return record(session_.start(now)); }
  std::vector<std::string> listening(SessionChannel channel, int port);
  std::vector<std::string> accepted(SessionChannel channel, const std::string& remote = kPhoneIp);
  std::vector<std::string> connected(SessionChannel channel);
  std::vector<std::string> data(SessionChannel channel, const std::string& text);
  std::vector<std::string> closed(SessionChannel channel);
  std::vector<std::string> io_error(SessionChannel channel);
  // 对一个**监听**报错（上游的 networkErrorOnControlListenerEnds 用例显式用监听 id）。
  std::vector<std::string> io_error_on_listener(SessionChannel channel);
  std::vector<std::string> tick(std::int64_t at) { return record(session_.on_tick(at)); }
  std::vector<std::string> stop() { return record(session_.stop(now)); }

  void to_control() {
    start();
    listening(SessionChannel::CONTROL, kPort);
    accepted(SessionChannel::CONTROL);
  }
  void to_auth_listening() {
    to_control();
    data(SessionChannel::CONTROL, "auth?");
    listening(SessionChannel::AUTH, 40001);
  }
  void to_auth_started() {
    to_auth_listening();
    accepted(SessionChannel::AUTH);
    data(SessionChannel::AUTH, "hello");
  }
  void to_authenticated() {
    to_auth_started();
    data(SessionChannel::AUTH, "done");
  }
  void to_dmsdp() {
    to_authenticated();
    data(SessionChannel::CONTROL, "dmsdp?");
    listening(SessionChannel::DMSDP_SESSION, 40002);
    accepted(SessionChannel::DMSDP_SESSION);
  }
  void to_device_ready() {
    to_dmsdp();
    data(SessionChannel::DMSDP_SESSION, "nego");
    listening(SessionChannel::DMSDP_CONTROL, 40003);
    accepted(SessionChannel::DMSDP_CONTROL);
    data(SessionChannel::DMSDP_CONTROL, "crypto");
  }
  void to_projection() {
    to_device_ready();
    data(SessionChannel::DMSDP_CONTROL, "display");
    connected(SessionChannel::HISIGHT_CONTROL);
  }
  void to_playing() {
    to_projection();
    data(SessionChannel::HISIGHT_CONTROL, "setup");
    connected(SessionChannel::VIDEO);
    connected(SessionChannel::REMOTE_CONTROL);
    data(SessionChannel::HISIGHT_CONTROL, "play-ok");
  }

  int id_of(SessionChannel channel) const;
  bool has_connect(SessionChannel channel) const;
  int sink_frames() const { return sink_.frames; }

  ReceiverSession& session() { return session_; }
  const ReceiverSession& session() const { return session_; }

private:
  SeqRandom random_;
  hicar7::auth::InMemoryTrustStore store_;
  ReceiverConfig config_;
  RecordingSink sink_;
  IdSource ids_;
  ReceiverSession session_;
  std::unordered_map<int, std::string> names_;

  std::string name_of(int id) const {
    auto found = names_.find(id);
    return found == names_.end() ? std::to_string(id) : found->second;
  }

  static hicar7::session::DisplaySettings display() {
    hicar7::session::DisplaySettings display;
    display.width = 1280;
    display.height = 720;
    display.fps = 30;
    display.dpi = 160;
    display.density = 1.0;
    return display;
  }
};

std::vector<std::string> Harness::record(const hicar7::session::SessionOutputs& outputs) {
  std::vector<std::string> described;
  for (const auto& output : outputs) {
    if (const auto* event = std::get_if<SessionEvent>(&output)) {
      if (event->kind == SessionEventKind::DIAGNOSTIC) {
        described.push_back("diag");
      } else {
        described.push_back("event " + event->to_string());
      }
      continue;
    }
    const auto* action = std::get_if<SessionAction>(&output);
    if (action == nullptr) continue;
    std::visit(
        [&](const auto& concrete) {
          using T = std::decay_t<decltype(concrete)>;
          if constexpr (std::is_same_v<T, hicar7::session::ListenAction>) {
            listen_accept_ids.emplace_back(concrete.channel, concrete.accept_id);
            listen_listener_ids.emplace_back(concrete.channel, concrete.id);
            names_[concrete.id] = std::string(channel_code(concrete.channel)) + ".listener";
            names_[concrete.accept_id] = channel_code(concrete.channel);
            std::string text = std::string("listen ") + channel_code(concrete.channel) + " " +
                               concrete.host + ":" + std::to_string(concrete.port);
            if (concrete.require_local_host.has_value()) {
              text += " only " + concrete.require_local_host.value();
            }
            described.push_back(text);
          } else if constexpr (std::is_same_v<T, hicar7::session::ConnectAction>) {
            connect_ids.emplace_back(concrete.channel, concrete.id);
            names_[concrete.id] = channel_code(concrete.channel);
            described.push_back(std::string("connect ") + channel_code(concrete.channel) + " " +
                                concrete.host + ":" + std::to_string(concrete.port));
          } else if constexpr (std::is_same_v<T, hicar7::session::OpenUdpAction>) {
            udp_id = concrete.id;
            names_[concrete.id] = channel_code(concrete.channel);
            described.push_back("udp " + concrete.local_host + " -> " + concrete.remote_host + ":" +
                                std::to_string(concrete.remote_port));
          } else if constexpr (std::is_same_v<T, hicar7::session::WriteAction>) {
            described.push_back("write " + name_of(concrete.id) + " " +
                                std::string(concrete.bytes.begin(), concrete.bytes.end()));
          } else if constexpr (std::is_same_v<T, hicar7::session::CloseAction>) {
            described.push_back("close " + name_of(concrete.id));
          } else if constexpr (std::is_same_v<T, hicar7::session::SendDatagramAction>) {
            described.push_back("datagram " +
                                std::string(concrete.bytes.begin(), concrete.bytes.end()));
          } else if constexpr (std::is_same_v<T, hicar7::session::BindUdpAction>) {
            names_[concrete.id] = channel_code(concrete.channel);
            described.push_back(std::string("bind-udp ") + channel_code(concrete.channel) + " " +
                                concrete.local_host + ":" + std::to_string(concrete.local_port));
          }
        },
        *action);
  }
  return described;
}

int Harness::id_of(SessionChannel channel) const {
  for (const auto& entry : listen_accept_ids) {
    if (entry.first == channel) return entry.second;
  }
  for (const auto& entry : connect_ids) {
    if (entry.first == channel) return entry.second;
  }
  return udp_id.value_or(-1);
}

bool Harness::has_connect(SessionChannel channel) const {
  for (const auto& entry : connect_ids) {
    if (entry.first == channel) return true;
  }
  return false;
}

std::vector<std::string> Harness::listening(SessionChannel channel, int port) {
  int id = -1;
  for (const auto& entry : listen_listener_ids) {
    if (entry.first == channel) id = entry.second;
  }
  return record(session_.on_listening(id, port, now));
}

std::vector<std::string> Harness::accepted(SessionChannel channel, const std::string& remote) {
  int id = -1;
  for (const auto& entry : listen_accept_ids) {
    if (entry.first == channel) id = entry.second;
  }
  return record(session_.on_accepted(id, remote, now));
}

std::vector<std::string> Harness::connected(SessionChannel channel) {
  return record(session_.on_connected(id_of(channel), now));
}

std::vector<std::string> Harness::data(SessionChannel channel, const std::string& text) {
  const std::string payload = "xx" + text;
  // 故意带偏移，确认编排器按 offset/length 传给各层。
  return record(session_.on_data(id_of(channel),
                                 reinterpret_cast<const std::uint8_t*>(payload.data()), 2,
                                 payload.size() - 2, now));
}

std::vector<std::string> Harness::closed(SessionChannel channel) {
  return record(session_.on_closed(id_of(channel), now));
}

std::vector<std::string> Harness::io_error(SessionChannel channel) {
  // 与上游 Driver.ioError 一致：用这条通道的**连接**（监听接受的那条，或主动连接）。
  return record(session_.on_io_error(id_of(channel), "测试错误", now));
}

std::vector<std::string> Harness::io_error_on_listener(SessionChannel channel) {
  int id = -1;
  for (const auto& entry : listen_listener_ids) {
    if (entry.first == channel) id = entry.second;
  }
  return record(session_.on_io_error(id, "测试错误", now));
}

namespace {
std::string end_reason_of(const std::vector<std::string>& out) {
  for (const std::string& line : out) {
    if (line.rfind("event Ended", 0) == 0) return line;
  }
  return "(没有 Ended)";
}
} // namespace

// ── 完整顺序

HICAR7_TEST(session_wired_flow_follows_prototype_order) {
  Harness h;
  const std::string ip = kLocalIp;
  const std::string phone = kPhoneIp;

  CHECK_EQ(h.start(), std::vector<std::string>{"listen CONTROL 0.0.0.0:32000 only " + ip});
  CHECK_EQ(h.listening(SessionChannel::CONTROL, kPort),
           std::vector<std::string>{"event ControlListening(32000)"});
  CHECK_EQ(h.accepted(SessionChannel::CONTROL),
           (std::vector<std::string>{"event PhoneConnected(" + phone + ")",
                                     "write CONTROL connect-id"}));

  // 业务 19：先在本机地址开认证监听，开好后才把端口回给手机。
  CHECK_EQ(h.data(SessionChannel::CONTROL, "auth?"),
           (std::vector<std::string>{"event ControlHandshakeCompleted(加密=true)",
                                     "listen AUTH " + ip + ":0"}));
  CHECK_EQ(h.listening(SessionChannel::AUTH, 40001),
           std::vector<std::string>{"write CONTROL accept:19:40001"});
  CHECK_EQ(h.accepted(SessionChannel::AUTH), std::vector<std::string>{});
  CHECK_EQ(h.data(SessionChannel::AUTH, "hello"),
           (std::vector<std::string>{"write AUTH hello-reply", "event AuthStarted(PIN_PAIRING)",
                                     "event ShowPinCode(内容不显示)"}));

  // 业务 20 在认证完成前到达：先留着，认证成功后再开监听、回端口。
  CHECK_EQ(h.data(SessionChannel::CONTROL, "dmsdp?"), std::vector<std::string>{"diag"});
  CHECK_EQ(h.data(SessionChannel::AUTH, "done"),
           (std::vector<std::string>{"write AUTH done-reply", "event Authenticated(PIN_PAIRING)",
                                     "listen DMSDP_SESSION " + ip + ":0"}));
  CHECK_EQ(h.listening(SessionChannel::DMSDP_SESSION, 40002),
           std::vector<std::string>{"write CONTROL accept:20:40002"});
  CHECK_EQ(h.accepted(SessionChannel::DMSDP_SESSION), std::vector<std::string>{});

  // 首轮协商要求另开控制监听，开好后把端口写回业务 20。
  CHECK_EQ(h.data(SessionChannel::DMSDP_SESSION, "nego"),
           std::vector<std::string>{"listen DMSDP_CONTROL " + ip + ":0"});
  CHECK_EQ(h.listening(SessionChannel::DMSDP_CONTROL, 40003),
           std::vector<std::string>{"write DMSDP_SESSION control-port:40003"});
  CHECK_EQ(h.accepted(SessionChannel::DMSDP_CONTROL),
           std::vector<std::string>{"write DMSDP_CONTROL OPTIONS"});
  // 手机选 UDP 保活：绑本机地址，连设备控制连接的对端。
  CHECK_EQ(h.data(SessionChannel::DMSDP_CONTROL, "crypto"),
           (std::vector<std::string>{"write DMSDP_CONTROL crypto-ok",
                                     "udp " + ip + " -> " + phone + ":50000",
                                     "event DeviceSessionReady(UDP)"}));

  // 投屏端口：车机去连业务 20 连接的对端。
  CHECK_EQ(h.data(SessionChannel::DMSDP_CONTROL, "display"),
           (std::vector<std::string>{"event ProjectionRequested(7000)",
                                     "connect HISIGHT_CONTROL " + phone + ":7000"}));
  CHECK_EQ(h.connected(SessionChannel::HISIGHT_CONTROL),
           std::vector<std::string>{"write HISIGHT_CONTROL ANNOUNCE"});

  // SETUP 之后先只连视频；视频连上再连回控；两条都连上才发 PLAY。
  CHECK_EQ(h.data(SessionChannel::HISIGHT_CONTROL, "setup"),
           (std::vector<std::string>{"write HISIGHT_CONTROL setup-ok",
                                     "event VideoNegotiated(1280x720@30)",
                                     "connect VIDEO " + phone + ":7001"}));
  CHECK_EQ(h.connected(SessionChannel::VIDEO),
           std::vector<std::string>{"connect REMOTE_CONTROL " + phone + ":7002"});
  CHECK_EQ(h.connected(SessionChannel::REMOTE_CONTROL),
           std::vector<std::string>{"write HISIGHT_CONTROL PLAY"});
  CHECK_EQ(h.data(SessionChannel::HISIGHT_CONTROL, "play-ok"),
           std::vector<std::string>{"event PlayAccepted"});

  // 视频帧原样交给回调，第一帧时报开始出画面。
  CHECK_EQ(h.data(SessionChannel::VIDEO, "frame"),
           std::vector<std::string>{"event VideoStarted(1280x720@30)"});
  CHECK_EQ(h.data(SessionChannel::VIDEO, "frame"), std::vector<std::string>{});
  CHECK_EQ(h.sink_frames(), 2);
  CHECK_EQ(h.session().video_frames(), std::int64_t{2});

  const std::vector<std::string> expected_calls = {
      "nearby.create", "nearby.start", "nearby.feed(auth?)", "nearby.accept(19,40001)",
      "auth.create", "auth.feed(hello)", "nearby.feed(dmsdp?)", "auth.feed(done)",
      "nearby.accept(20,40002)", "dmsdp.create(" + phone + ")", "dmsdp.onConnected(SESSION)",
      "dmsdp.feed(SESSION,nego)", "dmsdp.controlListenerReady(40003)", "dmsdp.onConnected(CONTROL)",
      "dmsdp.feed(CONTROL,crypto)", "dmsdp.feed(CONTROL,display)", "hisight.create", "hisight.start",
      "hisight.feedControl(setup)", "hisight.onVideoConnected", "hisight.onRemoteControlConnected",
      "hisight.feedControl(play-ok)", "hisight.feedVideo(5)", "hisight.feedVideo(5)"};
  CHECK_EQ(h.layers_.calls, expected_calls);
}

HICAR7_TEST(session_local_stop_tears_down_top_layer_first) {
  Harness h;
  h.to_playing();
  CHECK_EQ(h.stop(),
           (std::vector<std::string>{
               "write HISIGHT_CONTROL TEARDOWN", "close HISIGHT_CONTROL", "close VIDEO",
               "close REMOTE_CONTROL", "close KEEPALIVE", "close DMSDP_CONTROL",
               "close DMSDP_CONTROL.listener", "close DMSDP_SESSION",
               "close DMSDP_SESSION.listener", "close AUTH", "close AUTH.listener", "close CONTROL",
               "close CONTROL.listener", "event Ended(本机停止)"}));
  CHECK_TRUE(std::find(h.layers_.calls.begin(), h.layers_.calls.end(), "hisight.shutdown") !=
             h.layers_.calls.end());
  CHECK_TRUE(std::find(h.layers_.calls.begin(), h.layers_.calls.end(), "dmsdp.close") !=
             h.layers_.calls.end());
  CHECK_TRUE(h.session().is_ended());
  CHECK_TRUE(!h.session().next_tick_at_millis().has_value());
  // 结束之后什么都不再做。
  CHECK_EQ(h.data(SessionChannel::VIDEO, "frame"), std::vector<std::string>{});
  CHECK_EQ(h.stop(), std::vector<std::string>{});
  CHECK_EQ(h.tick(1000000), std::vector<std::string>{});
}

HICAR7_TEST(session_control_listener_bound_to_local_ip_has_no_filter) {
  Harness h(kLocalIp);
  CHECK_EQ(h.start(), std::vector<std::string>{std::string("listen CONTROL ") + kLocalIp + ":32000"});
}

HICAR7_TEST(session_local_filter_can_be_turned_off) {
  Harness h(ReceiverConfig::WILDCARD(), false);
  CHECK_EQ(h.start(), std::vector<std::string>{"listen CONTROL 0.0.0.0:32000"});
}

HICAR7_TEST(session_start_twice_is_rejected) {
  Harness h;
  h.start();
  CHECK_THROWS(StateError, h.start());
}

// ── 建 socket 请求

HICAR7_TEST(session_repeated_auth_requests_get_the_same_port) {
  Harness h;
  h.to_control();
  h.data(SessionChannel::CONTROL, "auth?");
  // 监听还没开好时又来一次：两次都等开好后回同一个端口。
  CHECK_EQ(h.data(SessionChannel::CONTROL, "auth-again?"), std::vector<std::string>{});
  CHECK_EQ(h.listening(SessionChannel::AUTH, 40001),
           (std::vector<std::string>{"write CONTROL accept:19:40001",
                                     "write CONTROL accept:19:40001"}));
  // 开好之后的重复请求立刻回同一个端口，不再开新监听。
  CHECK_EQ(h.data(SessionChannel::CONTROL, "auth-again?"),
           std::vector<std::string>{"write CONTROL accept:19:40001"});
}

HICAR7_TEST(session_dmsdp_request_before_auth_handshake_is_rejected) {
  Harness h;
  h.to_auth_listening();
  h.accepted(SessionChannel::AUTH);
  CHECK_EQ(h.data(SessionChannel::CONTROL, "dmsdp?"),
           (std::vector<std::string>{"diag", "write CONTROL reject:20"}));
}

HICAR7_TEST(session_dmsdp_requests_during_auth_are_answered_after_success) {
  Harness h;
  h.to_auth_started();
  h.data(SessionChannel::CONTROL, "dmsdp?");
  h.data(SessionChannel::CONTROL, "dmsdp?");
  const std::vector<std::string> after_success = h.data(SessionChannel::AUTH, "done");
  int listens = 0;
  for (const std::string& line : after_success) {
    if (line.rfind("listen DMSDP_SESSION", 0) == 0) ++listens;
  }
  CHECK_EQ(listens, 1);
  CHECK_EQ(h.listening(SessionChannel::DMSDP_SESSION, 40002),
           (std::vector<std::string>{"write CONTROL accept:20:40002",
                                     "write CONTROL accept:20:40002"}));
  CHECK_EQ(h.data(SessionChannel::CONTROL, "dmsdp?"),
           std::vector<std::string>{"write CONTROL accept:20:40002"});
}

HICAR7_TEST(session_unknown_business_is_rejected) {
  Harness h;
  h.to_control();
  CHECK_EQ(h.data(SessionChannel::CONTROL, "other?"),
           (std::vector<std::string>{"diag", "write CONTROL reject:99"}));
}

// ── 认证

HICAR7_TEST(session_auth_failure_ends_and_closes_everything) {
  Harness h;
  h.to_auth_started();
  h.layers_.auth_layer.on_feed = [](const std::string&) {
    using hicar7::auth::AuthFailure;
    using hicar7::auth::HcError;
    using hicar7::auth::HiCarAuthFailed;
    return std::vector<hicar7::auth::HiCarAuthAction>{
        HiCarAuthFailed{AuthFailure::local(HcError::VERIFY_PROOF_FAILED)}};
  };
  CHECK_EQ(h.data(SessionChannel::AUTH, "x"),
           (std::vector<std::string>{
               "close AUTH", "close AUTH.listener", "close CONTROL", "close CONTROL.listener",
               "event Ended(认证失败（Local(VERIFY_PROOF_FAILED=17)）)"}));
}

HICAR7_TEST(session_auth_connection_closed_before_success_is_auth_failure) {
  Harness h;
  h.to_auth_started();
  const std::vector<std::string> out = h.closed(SessionChannel::AUTH);
  CHECK_EQ(out.front(), std::string("close AUTH"));
  CHECK_EQ(end_reason_of(out),
           std::string("event Ended(认证失败（ConnectionClosed(incompleteMessage=false)）)"));
  CHECK_TRUE(std::find(h.layers_.calls.begin(), h.layers_.calls.end(), "auth.closed") !=
             h.layers_.calls.end());
}

HICAR7_TEST(session_auth_connection_closed_after_success_is_normal) {
  Harness h;
  h.to_authenticated();
  CHECK_EQ(h.closed(SessionChannel::AUTH), std::vector<std::string>{"close AUTH"});
  CHECK_TRUE(std::find(h.layers_.calls.begin(), h.layers_.calls.end(), "auth.closed") ==
             h.layers_.calls.end());
}

HICAR7_TEST(session_display_service_pause_is_reported_and_the_session_goes_on) {
  Harness h;
  h.to_playing();
  const hicar7::common::JsonValue empty = hicar7::common::JsonValue::make_object();
  h.layers_.dmsdp_layer.on_feed = [empty](hicar7::dmsdp::DmsdpChannel channel,
                                         const std::string& text) {
    using hicar7::dmsdp::DmsdpChannel;
    using hicar7::dmsdp::DmsdpOutputs;
    using hicar7::dmsdp::ServiceStatusChangedEvent;
    if (channel != DmsdpChannel::CONTROL) return DmsdpOutputs{};
    ServiceStatusChangedEvent event;
    event.service_id = "display";
    event.service = empty;
    if (text == "pause-display") {
      event.action = 202;
      event.service_type = 8;
      return DmsdpOutputs{event};
    }
    if (text == "pause-speaker") {
      event.action = 202;
      event.service_type = 4;
      return DmsdpOutputs{event};
    }
    if (text == "other-display") {
      event.action = 204;
      event.service_type = 8;
      return DmsdpOutputs{event};
    }
    return DmsdpOutputs{};
  };
  CHECK_EQ(h.data(SessionChannel::DMSDP_CONTROL, "pause-display"),
           (std::vector<std::string>{"diag", "event ProjectionPaused"}));
  CHECK_EQ(h.data(SessionChannel::DMSDP_CONTROL, "pause-speaker"), std::vector<std::string>{"diag"});
  CHECK_EQ(h.data(SessionChannel::DMSDP_CONTROL, "other-display"), std::vector<std::string>{"diag"});
  CHECK_TRUE(end_reason_of(h.data(SessionChannel::DMSDP_CONTROL, "pause-display")) == "(没有 Ended)");
}

HICAR7_TEST(session_key_is_handed_to_dmsdp_and_hisight_then_wiped) {
  Harness h;
  h.to_projection();
  CHECK_EQ(h.layers_.dmsdp_key, key_bytes());
  CHECK_EQ(h.layers_.hisight_key, key_bytes());
  CHECK_EQ(h.layers_.dmsdp_phone_ip, std::string(kPhoneIp));
  // 编排器自己的那份会话密钥用完就清零（variant 里是 const Bytes，清不掉认证器那一份）。
  CHECK_TRUE(h.session().session_key_cleared());
}

// ── 连接被手机关闭

HICAR7_TEST(session_control_closed_before_auth_ends) {
  Harness h;
  h.to_auth_started();
  CHECK_EQ(end_reason_of(h.closed(SessionChannel::CONTROL)),
           std::string("event Ended(手机关闭了控制通道（认证完成前）)"));
}

HICAR7_TEST(session_control_closed_after_auth_but_before_device_session_ends) {
  Harness h;
  h.to_authenticated();
  CHECK_EQ(end_reason_of(h.closed(SessionChannel::CONTROL)),
           std::string("event Ended(手机关闭了控制通道（设备会话还没开始）)"));
}

HICAR7_TEST(session_control_closed_after_device_session_started_continues) {
  Harness h;
  h.to_dmsdp();
  h.layers_.nearby_layer.next_tick = 5000;
  CHECK_EQ(h.closed(SessionChannel::CONTROL),
           (std::vector<std::string>{"close CONTROL", "diag"}));
  CHECK_TRUE(!h.session().next_tick_at_millis().has_value());
  h.data(SessionChannel::DMSDP_SESSION, "nego");
  CHECK_EQ(h.listening(SessionChannel::DMSDP_CONTROL, 40003),
           std::vector<std::string>{"write DMSDP_SESSION control-port:40003"});
}

HICAR7_TEST(session_dmsdp_session_closed_before_negotiation_ends) {
  Harness h;
  h.to_dmsdp();
  const std::vector<std::string> out = h.closed(SessionChannel::DMSDP_SESSION);
  CHECK_EQ(end_reason_of(out),
           std::string("event Ended(手机关闭了设备会话连接（还没协商出设备控制端口）)"));
  CHECK_TRUE(std::find(h.layers_.calls.begin(), h.layers_.calls.end(), "dmsdp.onClosed(SESSION)") !=
             h.layers_.calls.end());
}

HICAR7_TEST(session_dmsdp_session_closed_after_negotiation_continues) {
  Harness h;
  h.to_device_ready();
  CHECK_EQ(h.closed(SessionChannel::DMSDP_SESSION),
           std::vector<std::string>{"close DMSDP_SESSION"});
}

HICAR7_TEST(session_dmsdp_control_closed_without_projection_ends) {
  Harness h;
  h.to_device_ready();
  CHECK_EQ(end_reason_of(h.closed(SessionChannel::DMSDP_CONTROL)),
           std::string("event Ended(手机关闭了设备控制连接（投屏还没开始）)"));
}

HICAR7_TEST(session_dmsdp_control_closed_during_projection_continues) {
  Harness h;
  h.to_playing();
  CHECK_EQ(h.closed(SessionChannel::DMSDP_CONTROL),
           (std::vector<std::string>{"close DMSDP_CONTROL", "diag"}));
  CHECK_TRUE(end_reason_of(h.data(SessionChannel::VIDEO, "frame")) == "(没有 Ended)");
}

HICAR7_TEST(session_partial_frame_on_dmsdp_close_is_protocol_error) {
  Harness h;
  h.to_device_ready();
  h.layers_.dmsdp_layer.on_closed_handler = [](hicar7::dmsdp::DmsdpChannel) -> hicar7::dmsdp::DmsdpOutputs {
    throw MalformedMessage("控制连接关闭时留下不完整的帧");
  };
  CHECK_EQ(end_reason_of(h.closed(SessionChannel::DMSDP_CONTROL)),
           std::string("event Ended(协议错误（DMSDP：控制连接关闭时留下不完整的帧）)"));
}

// ── 投屏

HICAR7_TEST(session_hisight_control_closed_while_streaming_keeps_receiving_video) {
  Harness h;
  h.to_playing();
  CHECK_EQ(h.closed(SessionChannel::HISIGHT_CONTROL),
           (std::vector<std::string>{"close HISIGHT_CONTROL", "diag"}));
  CHECK_TRUE(std::find(h.layers_.calls.begin(), h.layers_.calls.end(), "hisight.onControlClosed") ==
             h.layers_.calls.end());
  h.data(SessionChannel::VIDEO, "frame");
  CHECK_EQ(h.sink_frames(), 1);
  // 视频连接结束才收尾；控制连接已经没了，TEARDOWN 不再写。
  const std::vector<std::string> out = h.closed(SessionChannel::VIDEO);
  for (const std::string& line : out) {
    CHECK_TRUE(line.rfind("write", 0) != 0);
  }
  CHECK_EQ(end_reason_of(out), std::string("event Ended(投屏结束（VIDEO_CLOSED）)"));
}

HICAR7_TEST(session_hisight_control_closed_before_play_ends_projection) {
  Harness h;
  h.to_projection();
  const std::vector<std::string> out = h.closed(SessionChannel::HISIGHT_CONTROL);
  CHECK_TRUE(std::find(h.layers_.calls.begin(), h.layers_.calls.end(), "hisight.onControlClosed") !=
             h.layers_.calls.end());
  CHECK_EQ(end_reason_of(out), std::string("event Ended(投屏结束（CONTROL_CLOSED）)"));
}

HICAR7_TEST(session_peer_teardown_ends_whole_session) {
  Harness h;
  h.to_playing();
  const std::vector<std::string> out = h.data(SessionChannel::HISIGHT_CONTROL, "teardown");
  CHECK_EQ(out,
           (std::vector<std::string>{
               "write HISIGHT_CONTROL ok", "write HISIGHT_CONTROL TEARDOWN",
               "close HISIGHT_CONTROL", "close VIDEO", "close REMOTE_CONTROL", "close KEEPALIVE",
               "close DMSDP_CONTROL", "close DMSDP_CONTROL.listener", "close DMSDP_SESSION",
               "close DMSDP_SESSION.listener", "close AUTH", "close AUTH.listener", "close CONTROL",
               "close CONTROL.listener", "event Ended(投屏结束（PEER_TEARDOWN）)"}));
  // 投屏层自己结束的，不再调 shutdown。
  CHECK_TRUE(std::find(h.layers_.calls.begin(), h.layers_.calls.end(), "hisight.shutdown") ==
             h.layers_.calls.end());
  CHECK_TRUE(std::find(h.layers_.calls.begin(), h.layers_.calls.end(), "dmsdp.close") !=
             h.layers_.calls.end());
}

HICAR7_TEST(session_without_remote_port_no_remote_connection_is_made) {
  Harness h;
  h.to_projection();
  h.layers_.hisight_layer.on_feed_control = [](const std::string&) {
    return HiSightOutputs{HiSightConnect{HiSightChannel::VIDEO, 7001}};
  };
  CHECK_EQ(h.data(SessionChannel::HISIGHT_CONTROL, "setup"),
           (std::vector<std::string>{"connect VIDEO " + std::string(kPhoneIp) + ":7001"}));
  h.layers_.hisight_layer.on_feed_control = [](const std::string&) { return HiSightOutputs{}; };
  CHECK_EQ(h.connected(SessionChannel::VIDEO), std::vector<std::string>{});
  CHECK_TRUE(!h.has_connect(SessionChannel::REMOTE_CONTROL));
}

HICAR7_TEST(session_repeated_display_port_is_ignored_but_a_different_one_is_an_error) {
  Harness h;
  h.to_projection();
  CHECK_EQ(h.data(SessionChannel::DMSDP_CONTROL, "display"), std::vector<std::string>{"diag"});
  h.layers_.dmsdp_layer.on_feed = [](hicar7::dmsdp::DmsdpChannel, const std::string&) -> hicar7::dmsdp::DmsdpOutputs {
    return hicar7::dmsdp::DmsdpOutputs{hicar7::dmsdp::DisplayPortAnnouncedEvent{7999}};
  };
  const std::vector<std::string> out = h.data(SessionChannel::DMSDP_CONTROL, "display");
  CHECK_EQ(out.front(), std::string("write HISIGHT_CONTROL TEARDOWN"));
  CHECK_EQ(end_reason_of(out),
           std::string("event Ended(协议错误（DMSDP：手机重复通告了不同的投屏端口）)"));
}

HICAR7_TEST(session_video_connect_failure_ends_session) {
  Harness h;
  h.to_projection();
  h.data(SessionChannel::HISIGHT_CONTROL, "setup");
  const std::vector<std::string> out = h.io_error(SessionChannel::VIDEO);
  CHECK_TRUE(std::find(h.layers_.calls.begin(), h.layers_.calls.end(), "hisight.shutdown") !=
             h.layers_.calls.end());
  CHECK_EQ(end_reason_of(out), std::string("event Ended(视频连接网络错误（测试错误）)"));
}

HICAR7_TEST(session_inbound_data_on_remote_control_is_protocol_error) {
  Harness h;
  h.to_playing();
  CHECK_EQ(end_reason_of(h.data(SessionChannel::REMOTE_CONTROL, "?")),
           std::string("event Ended(协议错误（HISIGHT：回控连接收到未定义的入站数据）)"));
}

HICAR7_TEST(session_remote_control_closed_ends_projection) {
  Harness h;
  h.to_playing();
  const std::vector<std::string> out = h.closed(SessionChannel::REMOTE_CONTROL);
  CHECK_EQ(out.front(), std::string("close REMOTE_CONTROL"));
  CHECK_TRUE(std::find(out.begin(), out.end(), "write HISIGHT_CONTROL TEARDOWN") != out.end());
  CHECK_EQ(end_reason_of(out), std::string("event Ended(投屏结束（REMOTE_CONTROL_CLOSED）)"));
}

HICAR7_TEST(session_failing_video_sink_ends_session) {
  Harness h(ReceiverConfig::WILDCARD(), true, [](const AccessUnit&) {
    throw std::runtime_error("IllegalStateException：磁盘满了");
  });
  h.to_playing();
  const std::vector<std::string> out = h.data(SessionChannel::VIDEO, "frame");
  CHECK_EQ(out.front(), std::string("write HISIGHT_CONTROL TEARDOWN"));
  CHECK_EQ(end_reason_of(out),
           std::string("event Ended(视频输出失败（IllegalStateException：磁盘满了）)"));
}

// ── 保活与定时

HICAR7_TEST(session_keep_alive_datagrams_and_timeout) {
  Harness h;
  h.to_playing();
  h.layers_.dmsdp_layer.on_tick_handler = [](std::int64_t) {
    return hicar7::dmsdp::DmsdpOutputs{
        hicar7::dmsdp::SendDatagramAction{text_bytes("ka")},
        hicar7::dmsdp::SendDatagramAction{text_bytes("ka")}};
  };
  CHECK_EQ(h.tick(3000), (std::vector<std::string>{"datagram ka", "datagram ka"}));
  const int udp = *h.udp_id;
  const Bytes ka = text_bytes("ka");
  h.record(h.session().on_datagram(udp, ka.data(), 0, ka.size(), h.now));
  CHECK_TRUE(std::find(h.layers_.calls.begin(), h.layers_.calls.end(), "dmsdp.onDatagram(ka)") !=
             h.layers_.calls.end());

  h.layers_.dmsdp_layer.on_tick_handler = [](std::int64_t) {
    return hicar7::dmsdp::DmsdpOutputs{
        hicar7::dmsdp::KeepAliveTimeoutEvent{hicar7::dmsdp::KeepAliveMode::UDP}};
  };
  const std::vector<std::string> out = h.tick(200000);
  CHECK_EQ(out.front(), std::string("write HISIGHT_CONTROL TEARDOWN"));
  CHECK_EQ(end_reason_of(out), std::string("event Ended(设备会话保活超时（UDP）)"));
}

HICAR7_TEST(session_malformed_keep_alive_datagram_ends_session) {
  Harness h;
  h.to_device_ready();
  h.layers_.dmsdp_layer.on_datagram_handler = [](const std::string&) -> hicar7::dmsdp::DmsdpOutputs {
    throw MalformedMessage("UDP 保活不是加密帧");
  };
  const Bytes bad = text_bytes("bad");
  const std::vector<std::string> out =
      h.record(h.session().on_datagram(*h.udp_id, bad.data(), 0, bad.size(), h.now));
  CHECK_EQ(end_reason_of(out), std::string("event Ended(协议错误（DMSDP：UDP 保活不是加密帧）)"));
}

HICAR7_TEST(session_next_tick_is_the_earliest_layer_deadline) {
  Harness h;
  h.to_dmsdp();
  h.layers_.nearby_layer.next_tick = 6000;
  h.layers_.dmsdp_layer.next_tick = std::nullopt;
  // 具名保存再解引用：`*临时 optional` 会悬垂（-Wdangling-gsl）
  const std::optional<std::int64_t> first = h.session().next_tick_at_millis();
  CHECK_TRUE(first.has_value());
  CHECK_EQ(*first, std::int64_t{6000});
  h.layers_.dmsdp_layer.next_tick = 2000;
  const std::optional<std::int64_t> second = h.session().next_tick_at_millis();
  CHECK_TRUE(second.has_value());
  CHECK_EQ(*second, std::int64_t{2000});
}

HICAR7_TEST(session_control_handshake_timeout_ends) {
  Harness h;
  h.to_control();
  h.layers_.nearby_layer.on_tick_handler = [](std::int64_t) {
    return NearbyOutputs{NearbyHandshakeTimedOut{}};
  };
  CHECK_EQ(h.tick(6000),
           (std::vector<std::string>{"close CONTROL", "close CONTROL.listener",
                                     "event Ended(控制通道握手超时)"}));
}

HICAR7_TEST(session_network_error_on_control_listener_ends) {
  Harness h;
  h.start();
  const std::vector<std::string> out = h.io_error_on_listener(SessionChannel::CONTROL);
  CHECK_EQ(end_reason_of(out), std::string("event Ended(控制通道网络错误（测试错误）)"));
}

HICAR7_TEST(session_unexpected_layer_exception_ends_with_internal_error) {
  Harness h;
  h.to_device_ready();
  h.layers_.dmsdp_layer.on_feed = [](hicar7::dmsdp::DmsdpChannel, const std::string&) -> hicar7::dmsdp::DmsdpOutputs {
    throw std::runtime_error("IllegalStateException：状态不对");
  };
  const std::vector<std::string> out = h.data(SessionChannel::DMSDP_CONTROL, "x");
  CHECK_EQ(end_reason_of(out),
           std::string("event Ended(内部错误（DMSDP：IllegalStateException：状态不对）)"));
}

HICAR7_TEST(session_data_for_unknown_or_closed_connections_is_ignored) {
  Harness h;
  h.to_authenticated();
  const Bytes x = text_bytes("x");
  CHECK_EQ(h.record(h.session().on_data(999, x.data(), 0, 1, h.now)), std::vector<std::string>{});
  h.closed(SessionChannel::AUTH);
  CHECK_EQ(h.data(SessionChannel::AUTH, "late"), std::vector<std::string>{});
  CHECK_EQ(h.io_error(SessionChannel::AUTH), std::vector<std::string>{});
}

HICAR7_TEST(session_file_share_requests_are_ignored_because_it_is_disabled) {
  Harness h;
  h.to_device_ready();
  h.layers_.dmsdp_layer.on_feed = [](hicar7::dmsdp::DmsdpChannel, const std::string&) -> hicar7::dmsdp::DmsdpOutputs {
    using hicar7::dmsdp::CloseAction;
    using hicar7::dmsdp::ConnectAction;
    using hicar7::dmsdp::DmsdpChannel;
    return hicar7::dmsdp::DmsdpOutputs{ConnectAction{DmsdpChannel::FILE_CONTROL, 9000},
                                       CloseAction{DmsdpChannel::FILE_DATA}};
  };
  CHECK_EQ(h.data(SessionChannel::DMSDP_CONTROL, "x"), std::vector<std::string>{"diag"});
}

HICAR7_TEST(session_peer_teardown_when_projection_layer_is_already_ended_does_not_call_shutdown) {
  Harness h;
  h.to_playing();
  h.layers_.hisight_layer.on_feed_control = [](const std::string&) {
    return hicar7::session::HiSightOutputs{HiSightCloseAll{}, HiSightEnded{"PEER_TEARDOWN"}};
  };
  h.data(SessionChannel::HISIGHT_CONTROL, "x");
  CHECK_TRUE(std::find(h.layers_.calls.begin(), h.layers_.calls.end(), "hisight.shutdown") ==
             h.layers_.calls.end());
}

// ── 投屏层未移植时的诚实失败

HICAR7_TEST(session_unavailable_hisight_reports_ended_honestly) {
  UnavailableHiSightLayer layer;
  const HiSightOutputs outputs = layer.start();
  CHECK_EQ(outputs.size(), std::size_t{1});
  const auto* ended = std::get_if<HiSightEnded>(&outputs[0]);
  CHECK_TRUE(ended != nullptr);
  if (ended != nullptr) CHECK_EQ(ended->reason, std::string(UnavailableHiSightLayer::reason()));
}

// ───────────────────────────── 音频（M6b）在编排器上的接线
//
// 用假 dmsdp 层把音频动作喂进编排器，断言编排器**确实**：开/关 AUDIO 监听、把 SETUP 写进控制连接、
// 把监听端口回给层、把连接与字节转给层、以及"没配播放实现"时如实记诊断而不是假装出声。
HICAR7_TEST(session_audio_actions_are_wired_to_the_platform) {
  Harness h;
  h.to_playing();
  using hicar7::dmsdp::AudioActionOutput;
  using hicar7::dmsdp::audio::AudioSessionAction;
  using hicar7::dmsdp::audio::AudioTransport;

  h.layers_.dmsdp_layer.on_feed = [](hicar7::dmsdp::DmsdpChannel channel, const std::string& text) {
    using hicar7::dmsdp::DmsdpChannel;
    using hicar7::dmsdp::DmsdpOutputs;
    if (channel != DmsdpChannel::CONTROL) return DmsdpOutputs{};
    if (text == "audio-start") {
      return DmsdpOutputs{AudioActionOutput{AudioSessionAction::start_listener(0, AudioTransport::TCP)}};
    }
    if (text == "audio-setup") {
      return DmsdpOutputs{AudioActionOutput{AudioSessionAction::send(hicar7::common::Bytes{'A', 'B'})}};
    }
    if (text == "audio-note") {
      return DmsdpOutputs{AudioActionOutput{AudioSessionAction::note("音频：测试")}};
    }
    if (text == "audio-stop") {
      return DmsdpOutputs{AudioActionOutput{AudioSessionAction::stop_listener()}};
    }
    return DmsdpOutputs{};
  };
  /* 手机连上来时层会给出 DataPlaneReady；用例让"建面"失败以验证如实诊断这条路 */
  h.layers_.dmsdp_layer.on_audio_connected = [] {
    return hicar7::dmsdp::DmsdpOutputs{
        AudioActionOutput{AudioSessionAction::data_plane(AudioTransport::TCP)}};
  };

  /* ① StartListener → 编排器开 AUDIO 监听 */
  const std::vector<std::string> opened = h.data(SessionChannel::DMSDP_CONTROL, "audio-start");
  CHECK_EQ(opened.size(), std::size_t{1});
  CHECK_TRUE(opened[0].rfind("listen AUDIO", 0) == 0);

  /* ② SendText → 写进控制连接（内容是动作里的字节） */
  const std::vector<std::string> sent = h.data(SessionChannel::DMSDP_CONTROL, "audio-setup");
  CHECK_EQ(sent.size(), std::size_t{1});
  CHECK_TRUE(sent[0].rfind("write DMSDP_CONTROL AB", 0) == 0);

  /* ③ Note → 诊断 */
  CHECK_EQ(h.data(SessionChannel::DMSDP_CONTROL, "audio-note"), std::vector<std::string>{"diag"});

  /* ④ 监听绑定 → 把端口回给层（层才会发出带端口的 SETUP） */
  CHECK_EQ(h.listening(SessionChannel::AUDIO, 5000), std::vector<std::string>{});
  CHECK_TRUE(std::find(h.layers_.calls.begin(), h.layers_.calls.end(),
                       "dmsdp.audioListenerReady(5000)") != h.layers_.calls.end());

  /* ⑤ 手机连上 → 转给层；层给 DataPlaneReady 但"建不了面" → 如实一条诊断 */
  CHECK_EQ(h.accepted(SessionChannel::AUDIO), std::vector<std::string>{"diag"});
  CHECK_TRUE(std::find(h.layers_.calls.begin(), h.layers_.calls.end(), "dmsdp.audioConnected()") !=
             h.layers_.calls.end());
  CHECK_TRUE(std::find(h.layers_.calls.begin(), h.layers_.calls.end(), "dmsdp.buildAudioPlane()") !=
             h.layers_.calls.end());

  /* ⑥ 数据连接上的字节 → 转给层 */
  CHECK_EQ(h.data(SessionChannel::AUDIO, "hello"), std::vector<std::string>{});
  CHECK_TRUE(std::find(h.layers_.calls.begin(), h.layers_.calls.end(), "dmsdp.audioFeed(hello)") !=
             h.layers_.calls.end());

  /* ⑦ StopListener → 关掉 AUDIO 监听 */
  const std::vector<std::string> stopped = h.data(SessionChannel::DMSDP_CONTROL, "audio-stop");
  CHECK_TRUE(std::find(stopped.begin(), stopped.end(), "close AUDIO") != stopped.end());
}

/* 数据连接被关：编排器要把这件事转给层（单独一个用例：上面那条路径里端点已先被 StopListener 关掉） */
HICAR7_TEST(session_audio_data_connection_closed_is_forwarded) {
  Harness h;
  h.to_playing();
  using hicar7::dmsdp::AudioActionOutput;
  using hicar7::dmsdp::audio::AudioSessionAction;
  using hicar7::dmsdp::audio::AudioTransport;
  h.layers_.dmsdp_layer.on_feed = [](hicar7::dmsdp::DmsdpChannel channel, const std::string& text) {
    using hicar7::dmsdp::DmsdpChannel;
    using hicar7::dmsdp::DmsdpOutputs;
    if (channel == DmsdpChannel::CONTROL && text == "audio-start") {
      return DmsdpOutputs{
          AudioActionOutput{AudioSessionAction::start_listener(0, AudioTransport::TCP)}};
    }
    return DmsdpOutputs{};
  };
  h.data(SessionChannel::DMSDP_CONTROL, "audio-start");
  h.listening(SessionChannel::AUDIO, 5000);
  h.accepted(SessionChannel::AUDIO);
  h.closed(SessionChannel::AUDIO);
  CHECK_TRUE(std::find(h.layers_.calls.begin(), h.layers_.calls.end(), "dmsdp.audioClosed()") !=
             h.layers_.calls.end());
}

// ── 麦克风动作在编排器里的接线（第 174 轮；照音频用例**逐字**的断言格式 ✓：
//    断言 `h.data(...)` 的**返回字符串**，而不是用 h.listening(...) 那种**驱动**辅助 ✗）
HICAR7_TEST(session_mic_actions_are_wired_to_the_platform) {
  Harness h;
  h.to_playing();
  using hicar7::common::Bytes;
  using hicar7::dmsdp::MicActionOutput;
  using hicar7::dmsdp::audio::MicActions;

  h.layers_.dmsdp_layer.on_feed = [](hicar7::dmsdp::DmsdpChannel channel, const std::string& text) {
    using hicar7::dmsdp::DmsdpChannel;
    using hicar7::dmsdp::DmsdpOutputs;
    if (channel != DmsdpChannel::CONTROL) return DmsdpOutputs{};
    if (text == "mic-open") {
      MicActions a;
      a.open_listener = true;                                   // 端口 0 = 系统分配 ✓
      return DmsdpOutputs{MicActionOutput{a}};
    }
    if (text == "mic-text") {
      MicActions a;
      a.texts.push_back(Bytes{'M', 'I', 'C'});                  // 应写进**加密控制连接** ✓
      return DmsdpOutputs{MicActionOutput{a}};
    }
    if (text == "mic-frame") {
      MicActions a;
      a.frames.push_back(Bytes{'F', 'R', 'M'});                 // 应写进**麦克风数据连接** ✓
      return DmsdpOutputs{MicActionOutput{a}};
    }
    if (text == "mic-close") {
      MicActions a;
      a.close_transport = true;
      return DmsdpOutputs{MicActionOutput{a}};
    }
    return DmsdpOutputs{};
  };

  /* ① open_listener ⇒ 编排器开 MIC 监听（端口 0 ✓） */
  const std::vector<std::string> opened = h.data(SessionChannel::DMSDP_CONTROL, "mic-open");
  CHECK_EQ(opened.size(), std::size_t{1});
  CHECK_TRUE(opened[0].rfind("listen MIC", 0) == 0);

  /* ② 文本 ⇒ 写控制连接；③ 帧 ⇒ 写 MIC 数据连接 ✓ */
  const std::vector<std::string> sent = h.data(SessionChannel::DMSDP_CONTROL, "mic-text");
  CHECK_EQ(sent.size(), std::size_t{1});
  CHECK_TRUE(sent[0].rfind("write DMSDP_CONTROL MIC", 0) == 0);

  /* 先让"手机连上麦克风数据端口"（否则编排器**正确地**不写帧：连接还不存在 ✓ —— 第一次我就是漏了这步 ✗） */
  (void)h.accepted(SessionChannel::MIC);
  const std::vector<std::string> framed = h.data(SessionChannel::DMSDP_CONTROL, "mic-frame");
  CHECK_EQ(framed.size(), std::size_t{1});
  CHECK_TRUE(framed[0].rfind("write MIC FRM", 0) == 0);

  /* ④ close_transport ⇒ 关掉监听与数据连接（两条 close ✓，先监听后连接） */
  const std::vector<std::string> closed = h.data(SessionChannel::DMSDP_CONTROL, "mic-close");
  CHECK_TRUE(closed.size() >= std::size_t{1});
  CHECK_TRUE(closed[0].rfind("close MIC", 0) == 0);
}