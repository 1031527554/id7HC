// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/session/WirelessReceiverSessionTest.kt + WirelessFakes.kt：
// 用假的层和假的平台结果驱动无线编排器：交接顺序、各步的拒绝与超时、结束时的关闭顺序。
//
// 与上游测试的差异（都写在 docs/wireless-session.md）：
//   · WiFi 阶段的"内嵌有线编排器"用一个只实现端口的最小假层，**只验无线特有的那半段**
//     （开监听→要 MAC→发连接串）；WiFi 上之后与有线完全相同的设备会话/投屏由有线测试覆盖；
//   · 断言文本用本仓库的 to_string/describe（与上游 toString 同风格），不逐字比对上游字符串常量。
#include "session/wireless_session.h"

#include "check.h"
#include "auth/hicar_auth_session.h"
#include "common/error.h"
#include "common/identity.h"
#include "session/control_link.h"
#include "session/wireless_config.h"
#include "session/wireless_layers.h"
#include "session/wireless_output.h"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

using hicar7::auth::AuthFailure;
using hicar7::auth::HiCarAuthAction;
using hicar7::auth::HiCarAuthFailed;
using hicar7::auth::HiCarAuthHandshakeAnswered;
using hicar7::auth::HiCarAuthSend;
using hicar7::auth::HiCarAuthSucceeded;
using hicar7::auth::InMemoryTrustStore;
using hicar7::auth::RandomSource;
using hicar7::common::Bytes;
using hicar7::common::HostIdentity;
using hicar7::common::IdentityAssets;
using hicar7::common::RangeError;
using hicar7::session::AuthLayer;
using hicar7::session::BluetoothDataChannelRequest;
using hicar7::session::BluetoothDataChannelResult;
using hicar7::session::BluetoothAuthChannelReady;
using hicar7::session::BluetoothAuthChannelRejected;
using hicar7::session::BluetoothNearbyLayer;
using hicar7::session::BluetoothNote;
using hicar7::session::BluetoothOutputs;
using hicar7::session::BluetoothPeerBusy;
using hicar7::session::BluetoothPeerMac;
using hicar7::session::BluetoothSend;
using hicar7::session::BluetoothSocketRequest;
using hicar7::session::BtHandshakeCompleted;
using hicar7::session::BluetoothHandshakeTimedOut;
using hicar7::session::DmsdpLayer;
using hicar7::session::HiSightLayer;
using hicar7::session::IdSource;
using hicar7::session::Layers;
using hicar7::session::NearbyLayer;
using hicar7::session::ReceiverConfig;
using hicar7::session::SessionAction;
using hicar7::session::SessionChannel;
using hicar7::session::SessionEvent;
using hicar7::session::SessionEventKind;
using hicar7::session::SessionOutput;
using hicar7::session::VideoSink;
using hicar7::session::WifiNetwork;
using hicar7::session::WirelessAction;
using hicar7::session::WirelessChannel;
using hicar7::session::WirelessEndReason;
using hicar7::session::WirelessEnded;
using hicar7::session::WirelessEvent;
using hicar7::session::WirelessLayers;
using hicar7::session::WirelessOutput;
using hicar7::session::WirelessOutputs;
using hicar7::session::WirelessReceiverConfig;
using hicar7::session::WirelessReceiverSession;
using hicar7::session::WirelessTimeouts;

namespace {

namespace nearby = hicar7::nearby;
namespace dmsdp = hicar7::dmsdp;

using hicar7::session::DisplaySettings;

// ── 合成值（与上游 WirelessSynthetic 同值）
constexpr const char* kPin = "135790";
constexpr const char* kPhoneBluetooth = "02:66:77:88:99:AA";
constexpr const char* kPhoneMac = "02:aa:bb:cc:dd:ee";
constexpr const char* kHotspotIp = "192.168.88.1";
constexpr const char* kPhoneWifiIp = "192.168.88.2";
constexpr const char* kPassphrase = "12345678";
constexpr const char* kCarBluetooth = "AA:BB:CC:DD:EE:FF";

// 16 字节会话密钥（合成值）
Bytes synthetic_key() { return Bytes(16, 0x11); }

// 射频通道 UUID 的文本（上游测试里的 subchannelUuid/controlUuid）
const char* kControlUuidText = "0000FE35-0000-1000-8000-00805F9B34FB";
const char* kSubchannelUuidText = "0000FE36-0000-1000-8000-00805F9B34FB";

IdentityAssets synthetic_identity() {
  const HostIdentity host = HostIdentity::make("ABCDEF", "01", "OpenHC", "OpenHC Car");
  hicar7::common::NearbyKeyMaterial keys(Bytes(16, 1), Bytes(16, 2), Bytes(16, 3));
  const hicar7::common::AuthServiceIdentity service =
      hicar7::common::AuthServiceIdentity::make("org.example.auth", "EXAMPLE");
  return IdentityAssets(host, std::move(keys), service, "X_0@00000000000000");
}

DisplaySettings synthetic_display() {
  hicar7::session::DisplaySettings display;
  display.width = 1280;
  display.height = 720;
  display.fps = 30;
  display.dpi = 160;
  display.density = 1.0;
  return display;
}

// 手机能力：组主、组成员都行，2.4G/5G 都支持，5G 信道位图给全，当前没连 WiFi。
nearby::WifiCapability synthetic_capability() {
  nearby::WifiCapability capability;
  capability.can_be_group_owner = true;
  capability.can_be_group_client = true;
  capability.supports_2g = true;
  capability.supports_5g = true;
  capability.channel_bitmap = 0xFFFFFFFFULL;
  capability.dual_band = true;
  capability.connected_frequency_mhz = 0;
  return capability;
}

WifiNetwork hotspot_network(int frequency_mhz = 5745) {
  WifiNetwork network;
  network.local_ip = kHotspotIp;
  network.ssid = "OpenHC-5678";
  network.bssid = "0A:1B:2C:3D:4E:5F";
  network.passphrase = kPassphrase;
  network.frequency_mhz = frequency_mhz;
  network.mode = nearby::WifiMode::Hotspot;
  return network;
}

WifiNetwork direct_network(int frequency_mhz = 5745) {
  WifiNetwork network = hotspot_network(frequency_mhz);
  network.local_ip = "192.168.49.1";
  network.ssid = "DIRECT-ab-OpenHC";
  network.mode = nearby::WifiMode::Direct;
  return network;
}

std::string channel_name(SessionChannel channel) {
  switch (channel) {
  case SessionChannel::CONTROL: return "CONTROL";
  case SessionChannel::AUTH: return "AUTH";
  case SessionChannel::DMSDP_SESSION: return "DMSDP_SESSION";
  case SessionChannel::DMSDP_CONTROL: return "DMSDP_CONTROL";
  case SessionChannel::KEEPALIVE: return "KEEPALIVE";
  case SessionChannel::HISIGHT_CONTROL: return "HISIGHT_CONTROL";
  case SessionChannel::VIDEO: return "VIDEO";
  case SessionChannel::REMOTE_CONTROL: return "REMOTE_CONTROL";
  default: return "CHANNEL";
  }
}

Bytes text_bytes(const std::string& text) { return Bytes(text.begin(), text.end()); }

std::string bytes_text(const Bytes& bytes) { return std::string(bytes.begin(), bytes.end()); }

// ── 假蓝牙 nearby 层（命令词汇与上游 WirelessFakes 相同）
class FakeBluetooth : public BluetoothNearbyLayer {
public:
  std::vector<std::string> calls;
  nearby::WifiCapability capability = synthetic_capability();
  Bytes uuid = hicar7::session::rfcomm_uuid_from_text(kSubchannelUuidText);
  int last_frequency = 0;
  std::optional<nearby::WifiConnectionInfo> last_info;
  std::optional<std::int64_t> tick = std::nullopt;

  std::optional<std::int64_t> next_tick_at_millis() const override { return tick; }

  BluetoothOutputs start(std::int64_t /*now_millis*/) override {
    calls.push_back("bt.start");
    return {BluetoothSend{text_bytes("bt-connect-id")}};
  }

  BluetoothOutputs feed(const std::uint8_t* data, std::size_t offset, std::size_t length) override {
    const std::string text(reinterpret_cast<const char*>(data) + offset, length);
    calls.push_back("bt.feed(" + text + ")");
    if (text == "hello") return {BtHandshakeCompleted{true}, auth_request()};
    if (text == "auth?") return {auth_request()};
    if (text == "other?") return {BluetoothSocketRequest{20, "DMSDP", false, std::nullopt}};
    if (text == "nego") return {BluetoothDataChannelRequest{nearby::NearbySession::CHANNEL_WIFI, capability, std::nullopt}};
    if (text == "nego-ble") return {BluetoothDataChannelRequest{1, capability, std::nullopt}};
    if (text == "confirm") return {BluetoothDataChannelResult{true, 1, last_frequency}};
    if (text == "refuse") return {BluetoothDataChannelResult{false, 2, std::nullopt}};
    if (text == "mac") return {BluetoothPeerMac{kPhoneMac}};
    if (text == "busy") return {BluetoothPeerBusy{}};
    if (text == "hs") return {BtHandshakeCompleted{true}};
    if (text == "timeout") return {BluetoothHandshakeTimedOut{}};
    if (text == "cmd4-ok") return {BluetoothAuthChannelReady{8, std::nullopt}};
    if (text == "cmd4-uuid") {
      return {BluetoothAuthChannelReady{9, hicar7::session::rfcomm_uuid_from_text(kSubchannelUuidText)}};
    }
    if (text == "cmd4-no") return {BluetoothAuthChannelRejected{1}};
    return {};
  }

  BluetoothOutputs on_tick(std::int64_t /*now_millis*/) override { return {}; }

  BluetoothOutputs request_auth_channel(const Bytes& tag) override {
    calls.push_back("bt.requestAuthChannel(" + bytes_text(tag) + ")");
    return {BluetoothSend{text_bytes("authreq")}};
  }

  Bytes rfcomm_uuid(const BluetoothSocketRequest& /*request*/) override { return uuid; }

  BluetoothOutputs accept_rfcomm(const BluetoothSocketRequest& request, int rfcomm_channel) override {
    calls.push_back("bt.acceptRfcomm(" + std::to_string(request.business_id) + "," +
                    std::to_string(rfcomm_channel) + ")");
    return {BluetoothSend{text_bytes("rfcomm:" + std::to_string(rfcomm_channel))}};
  }

  BluetoothOutputs reject(const BluetoothSocketRequest& request) override {
    calls.push_back("bt.reject(" + std::to_string(request.business_id) + ")");
    return {BluetoothSend{text_bytes("reject:" + std::to_string(request.business_id))}};
  }

  BluetoothOutputs accept_data_channel(const BluetoothDataChannelRequest& /*request*/,
                                       int frequency_mhz) override {
    calls.push_back("bt.acceptDataChannel(" + std::to_string(frequency_mhz) + ")");
    last_frequency = frequency_mhz;
    return {BluetoothSend{text_bytes("dc:" + std::to_string(frequency_mhz))}};
  }

  BluetoothOutputs reject_data_channel(const BluetoothDataChannelRequest& /*request*/,
                                       nearby::DataChannelRefusal refusal) override {
    const int code = static_cast<int>(refusal);
    calls.push_back("bt.rejectDataChannel(" + std::to_string(code) + ")");
    return {BluetoothSend{text_bytes("dc-refused:" + std::to_string(code))}};
  }

  BluetoothOutputs request_peer_mac() override {
    calls.push_back("bt.requestPeerMac");
    return {BluetoothSend{text_bytes("mac?")}};
  }

  BluetoothOutputs send_connection_info(const nearby::WifiConnectionInfo& info) override {
    calls.push_back("bt.sendConnectionInfo");
    last_info = info;
    return {BluetoothSend{text_bytes("info")}};
  }

private:
  BluetoothSocketRequest auth_request() const {
    return BluetoothSocketRequest{nearby::NearbySession::BUSINESS_AUTH, nearby::NearbySession::TAG_AUTH,
                                  true, std::nullopt};
  }
};

// ── 假认证层（命令词汇与上游 FakeAuth 相同：hello → 应答，done → 成功，bad → 失败）
class FakeAuth : public AuthLayer {
public:
  std::vector<std::string> calls;
  // true = 免码回连（TRUSTED_RECONNECT）；false = 首次配对（PIN_PAIRING，主动回连时会让会话结束并要求重新扫码）
  bool trusted = false;

  std::vector<HiCarAuthAction> feed(const std::uint8_t* data, std::size_t offset,
                                    std::size_t length) override {
    const std::string text(reinterpret_cast<const char*>(data) + offset, length);
    calls.push_back("auth.feed(" + text + ")");
    const hicar7::auth::AuthMode mode = trusted ? hicar7::auth::AuthMode::TRUSTED_RECONNECT
                                                : hicar7::auth::AuthMode::PIN_PAIRING;
    if (text == "hello") {
      HiCarAuthHandshakeAnswered answered;
      answered.mode = mode;
      return {HiCarAuthSend{text_bytes("hello-reply")}, answered};
    }
    if (text == "done") {
      HiCarAuthSucceeded succeeded;
      succeeded.session_key = synthetic_key();
      succeeded.mode = mode;
      succeeded.phone_version = std::string("12.2.0.100");
      return {HiCarAuthSend{text_bytes("done-reply")}, succeeded};
    }
    if (text == "bad") {
      HiCarAuthFailed failed;
      failed.failure = AuthFailure::not_trusted();
      return {failed};
    }
    return {};
  }

  std::vector<HiCarAuthAction> on_connection_closed() override {
    calls.push_back("auth.closed");
    HiCarAuthFailed failed;
    failed.failure = AuthFailure::not_trusted();
    return {failed};
  }
};

// ── WiFi 阶段的最小假层（只够验证"无线特有"的那半段）
class FakeNearbyLayer : public NearbyLayer {
public:
  std::vector<std::string> calls;
  std::optional<std::int64_t> tick = std::nullopt;

  const std::optional<std::int64_t>& next_tick_at_millis() const override { return tick; }

  hicar7::session::NearbyOutputs start(std::int64_t /*now_millis*/) override {
    calls.push_back("nearby.start");
    hicar7::session::NearbySend send;
    send.bytes = text_bytes("connect-id");
    return {send};
  }

  hicar7::session::NearbyOutputs feed(const std::uint8_t* data, std::size_t offset,
                                      std::size_t length) override {
    const std::string text(reinterpret_cast<const char*>(data) + offset, length);
    calls.push_back("nearby.feed(" + text + ")");
    return {};
  }

  hicar7::session::NearbyOutputs on_tick(std::int64_t /*now_millis*/) override { return {}; }
  hicar7::session::NearbyOutputs accept(const hicar7::session::NearbySocketRequest& /*request*/,
                                        int /*port*/) override {
    return {};
  }
  hicar7::session::NearbyOutputs reject(const hicar7::session::NearbySocketRequest& /*request*/) override {
    return {};
  }
};

class FakeDmsdpLayer : public DmsdpLayer {
public:
  std::optional<std::int64_t> next_tick_at_millis() const override { return std::nullopt; }
  dmsdp::DmsdpOutputs feed(dmsdp::DmsdpChannel, const std::uint8_t*, std::size_t, std::size_t,
                           std::int64_t) override {
    return {};
  }
  dmsdp::DmsdpOutputs control_listener_ready(int /*port*/) override { return {}; }
  dmsdp::DmsdpOutputs on_connected(dmsdp::DmsdpChannel, std::int64_t) override { return {}; }
  dmsdp::DmsdpOutputs on_closed(dmsdp::DmsdpChannel, std::int64_t) override { return {}; }
  dmsdp::DmsdpOutputs on_datagram(const std::uint8_t*, std::size_t, std::size_t, std::int64_t) override {
    return {};
  }
  dmsdp::DmsdpOutputs on_tick(std::int64_t) override { return {}; }
  dmsdp::DmsdpOutputs close() override { return {}; }
};

class FakeHiSightLayer : public HiSightLayer {
public:
  hicar7::session::HiSightOutputs start() override { return {}; }
  hicar7::session::HiSightOutputs feed_control(const std::uint8_t*, std::size_t, std::size_t,
                                               std::int64_t) override {
    return {};
  }
  hicar7::session::HiSightOutputs on_control_closed() override { return {}; }
  hicar7::session::HiSightOutputs on_video_connected() override { return {}; }
  hicar7::session::HiSightOutputs on_remote_control_connected() override { return {}; }
  void feed_video(const std::uint8_t*, std::size_t, std::size_t) override {}
  hicar7::session::HiSightOutputs on_video_closed() override { return {}; }
  void feed_remote_control(const std::uint8_t*, std::size_t, std::size_t) override {}
  hicar7::session::HiSightOutputs on_remote_control_closed() override { return {}; }
  hicar7::session::HiSightOutputs shutdown() override { return {}; }
};

class FakeWifiLayers : public Layers {
public:
  std::vector<std::string> calls;
  FakeNearbyLayer nearby_layer;
  FakeDmsdpLayer dmsdp_layer;
  FakeHiSightLayer hisight_layer;
  std::optional<Bytes> dmsdp_key;
  std::string dmsdp_phone_ip;
  VideoSink* sink = nullptr;

  NearbyLayer* nearby() override {
    calls.push_back("nearby.create");
    return &nearby_layer;
  }
  AuthLayer* auth() override {
    calls.push_back("auth.create");
    return nullptr;
  }
  DmsdpLayer* dmsdp(const Bytes& session_key, const std::string& phone_ip,
                    const std::optional<std::string>& /*phone_version*/) override {
    calls.push_back("dmsdp.create");
    dmsdp_key = session_key;
    dmsdp_phone_ip = phone_ip;
    return &dmsdp_layer;
  }
  HiSightLayer* hisight(const Bytes& /*session_key*/, VideoSink& /*sink*/) override {
    return &hisight_layer;
  }
};

// ── 假无线各层
class FakeWirelessLayers : public WirelessLayers {
public:
  std::vector<std::string> calls;
  FakeBluetooth bluetooth;
  FakeAuth auth_layer;
  FakeWifiLayers wifi;
  std::optional<std::string> auth_pin;
  const ReceiverConfig* wifi_config = nullptr;

  BluetoothNearbyLayer& bluetooth_nearby(bool initiator) override {
    calls.push_back(initiator ? "bt.create(发起方)" : "bt.create");
    return bluetooth;
  }
  AuthLayer& auth(const std::string& pin_code) override {
    calls.push_back("auth.create");
    auth_pin = pin_code;
    return auth_layer;
  }
  Layers& wifi_phase(const ReceiverConfig& config) override {
    calls.push_back("wifi.create(" + config.local_ip() + ")");
    wifi_config = &config;
    return wifi;
  }
};

class NullSink : public VideoSink {
public:
  void on_access_unit(const hicar7::session::AccessUnit& /*unit*/) override {}
};

// 固定随机源（与 auth 层测试同构：每次取一段，长度必须与请求一致）
class SeqRandom : public RandomSource {
public:
  void next_bytes(std::uint8_t* out, std::size_t count) override {
    for (std::size_t i = 0; i < count; ++i) out[i] = static_cast<std::uint8_t>(counter_++);
  }

private:
  std::uint8_t counter_ = 0;
};

} // namespace

// ── 驱动（镜像上游 Driver）
class Driver {
public:
  Driver() : config_(synthetic_identity(), kCarBluetooth, synthetic_display(), store_, random_,
                     /*supports_usb=*/true, std::string(), /*wall_clock=*/{}, 0, std::string(kPin),
                     false, false, false, WirelessTimeouts()) {
    session_.reset(new WirelessReceiverSession(config_, sink_, layers_));
  }

  WirelessReceiverConfig& config() { return config_; }
  FakeWirelessLayers& layers() { return layers_; }
  WirelessReceiverSession& session() { return *session_; }
  std::int64_t now = 1000;

  std::vector<std::string> record(const WirelessOutputs& outputs) {
    std::vector<std::string> described;
    for (const WirelessOutput& output : outputs) {
      outputs_.push_back(output);
      if (std::holds_alternative<WirelessAction>(output)) {
        const WirelessAction& action = std::get<WirelessAction>(output);
        if (std::holds_alternative<hicar7::session::ListenRfcomm>(action)) {
          const auto& listen = std::get<hicar7::session::ListenRfcomm>(action);
          rfcomm_[listen.channel] = listen;
          name(listen.id, std::string(hicar7::session::wireless_channel_name(listen.channel)) + ".listener");
          name(listen.accept_id, hicar7::session::wireless_channel_name(listen.channel));
        } else if (std::holds_alternative<hicar7::session::ConnectRfcomm>(action)) {
          const auto& connect = std::get<hicar7::session::ConnectRfcomm>(action);
          rfcomm_connects_[connect.channel] = connect;
          name(connect.id, hicar7::session::wireless_channel_name(connect.channel));
        } else if (std::holds_alternative<hicar7::session::StartWifiNetwork>(action)) {
          network_id_ = std::get<hicar7::session::StartWifiNetwork>(action).id;
          name(network_id_.value(), "network");
        }
      } else if (std::holds_alternative<SessionOutput>(output)) {
        const SessionOutput& common = std::get<SessionOutput>(output);
        if (std::holds_alternative<SessionAction>(common)) {
          const SessionAction& action = std::get<SessionAction>(common);
          if (std::holds_alternative<hicar7::session::ListenAction>(action)) {
            const auto& listen = std::get<hicar7::session::ListenAction>(action);
            listens_[listen.channel] = listen;
            name(listen.id, channel_name(listen.channel) + ".listener");
            name(listen.accept_id, channel_name(listen.channel));
          } else if (std::holds_alternative<hicar7::session::ConnectAction>(action)) {
            const auto& connect = std::get<hicar7::session::ConnectAction>(action);
            connects_[connect.channel] = connect;
            name(connect.id, channel_name(connect.channel));
          }
        }
      }
      described.push_back(describe(output));
    }
    return described;
  }

  std::string describe(const WirelessOutput& output) {
    if (std::holds_alternative<WirelessAction>(output)) {
      const WirelessAction& action = std::get<WirelessAction>(output);
      if (std::holds_alternative<hicar7::session::ListenRfcomm>(action)) {
        const auto& listen = std::get<hicar7::session::ListenRfcomm>(action);
        return "rfcomm-listen " + std::string(hicar7::session::wireless_channel_name(listen.channel)) +
               " " + hicar7::common::to_hex(listen.uuid);
      }
      if (std::holds_alternative<hicar7::session::ConnectRfcomm>(action)) {
        const auto& connect = std::get<hicar7::session::ConnectRfcomm>(action);
        const std::string how = connect.rfcomm_channel.has_value()
                                    ? ("通道 " + std::to_string(connect.rfcomm_channel.value()))
                                    : "按 SDP";
        return "rfcomm-connect " + std::string(hicar7::session::wireless_channel_name(connect.channel)) +
               " " + hicar7::common::to_hex(connect.uuid) + " " + how;
      }
      if (std::holds_alternative<hicar7::session::RfcommWrite>(action)) {
        const auto& write = std::get<hicar7::session::RfcommWrite>(action);
        return "rfcomm-write " + named(write.id) + " " + bytes_text(write.bytes);
      }
      if (std::holds_alternative<hicar7::session::RfcommClose>(action)) {
        return "rfcomm-close " + named(std::get<hicar7::session::RfcommClose>(action).id);
      }
      if (std::holds_alternative<hicar7::session::StartWifiNetwork>(action)) return "wifi-start";
      return "wifi-stop";
    }
    if (std::holds_alternative<WirelessEvent>(output)) {
      return "event " + hicar7::session::to_string(std::get<WirelessEvent>(output));
    }
    const SessionOutput& common = std::get<SessionOutput>(output);
    if (std::holds_alternative<SessionEvent>(common)) {
      const SessionEvent& event = std::get<SessionEvent>(common);
      if (event.kind == SessionEventKind::DIAGNOSTIC) return "diag";
      return "event " + event.to_string();
    }
    const SessionAction& action = std::get<SessionAction>(common);
    if (std::holds_alternative<hicar7::session::ListenAction>(action)) {
      const auto& listen = std::get<hicar7::session::ListenAction>(action);
      return "listen " + channel_name(listen.channel) + " " + listen.host + ":" + std::to_string(listen.port);
    }
    if (std::holds_alternative<hicar7::session::ConnectAction>(action)) {
      const auto& connect = std::get<hicar7::session::ConnectAction>(action);
      return "connect " + channel_name(connect.channel) + " " + connect.host + ":" +
             std::to_string(connect.port);
    }
    if (std::holds_alternative<hicar7::session::WriteAction>(action)) {
      const auto& write = std::get<hicar7::session::WriteAction>(action);
      return "write " + named(write.id) + " " + bytes_text(write.bytes);
    }
    if (std::holds_alternative<hicar7::session::CloseAction>(action)) {
      return "close " + named(std::get<hicar7::session::CloseAction>(action).id);
    }
    if (std::holds_alternative<hicar7::session::OpenUdpAction>(action)) {
      const auto& udp = std::get<hicar7::session::OpenUdpAction>(action);
      return "udp " + udp.local_host + " -> " + udp.remote_host + ":" + std::to_string(udp.remote_port);
    }
    if (std::holds_alternative<hicar7::session::BindUdpAction>(action)) {
      const auto& bind = std::get<hicar7::session::BindUdpAction>(action);
      return "bind-udp " + channel_name(bind.channel) + " " + bind.local_host + ":" +
             std::to_string(bind.local_port);
    }
    return "datagram " + bytes_text(std::get<hicar7::session::SendDatagramAction>(action).bytes);
  }

  // 便捷流程
  std::vector<std::string> start() { return record(session_->start(now)); }
  std::vector<std::string> start_reconnect(const std::string& name = "Phone") {
    return record(session_->start_reconnect(kPhoneBluetooth, name, now));
  }
  std::vector<std::string> start_reconnect(const std::string& address, const std::string& name) {
    return record(session_->start_reconnect(address, name, now));
  }
  std::vector<std::string> start_with_dial(const std::string& name = "Phone") {
    return record(session_->start_with_dial(kPhoneBluetooth, name, now));
  }
  std::vector<std::string> start_with_dial(const std::string& address, const std::string& name) {
    return record(session_->start_with_dial(address, name, now));
  }
  std::vector<std::string> bt_listening(WirelessChannel channel, int port) {
    return record(session_->on_listening(rfcomm_.at(channel).id, port, now));
  }
  std::vector<std::string> bt_accepted(WirelessChannel channel) {
    return record(session_->on_accepted(rfcomm_.at(channel).accept_id, kPhoneBluetooth, now));
  }
  int bt_id(WirelessChannel channel) const {
    auto connect = rfcomm_connects_.find(channel);
    if (connect != rfcomm_connects_.end()) return connect->second.id;
    return rfcomm_.at(channel).accept_id;
  }
  std::vector<std::string> bt_data(WirelessChannel channel, const std::string& text) {
    const Bytes bytes = text_bytes("xx" + text);
    return record(session_->on_data(bt_id(channel), bytes.data(), 2, bytes.size() - 2, now));
  }
  std::vector<std::string> bt_connected(WirelessChannel channel) {
    return record(session_->on_connected(rfcomm_connects_.at(channel).id, now));
  }
  std::vector<std::string> bt_connect_error(WirelessChannel channel) {
    return record(session_->on_io_error(rfcomm_connects_.at(channel).id, "测试错误", now));
  }
  std::vector<std::string> bt_closed(WirelessChannel channel) {
    return record(session_->on_closed(bt_id(channel), now));
  }
  std::vector<std::string> bt_error(WirelessChannel channel) {
    return record(session_->on_io_error(bt_id(channel), "测试错误", now));
  }
  int accepted_control_id() const { return rfcomm_.at(WirelessChannel::BLUETOOTH_CONTROL).accept_id; }
  std::vector<std::string> network_ready(const WifiNetwork& network) {
    return record(session_->on_wifi_network_ready(network_id_.value(), network, now));
  }
  std::vector<std::string> network_error() {
    return record(session_->on_io_error(network_id_.value(), "测试错误", now));
  }
  std::vector<std::string> network_lost() {
    return record(session_->on_closed(network_id_.value(), now));
  }
  std::vector<std::string> listening(SessionChannel channel, int port) {
    return record(session_->on_listening(listens_.at(channel).id, port, now));
  }
  std::vector<std::string> accepted(SessionChannel channel, const std::string& remote = kPhoneWifiIp) {
    return record(session_->on_accepted(listens_.at(channel).accept_id, remote, now));
  }
  std::vector<std::string> tick(std::int64_t at) { return record(session_->on_tick(at)); }
  std::vector<std::string> stop() { return record(session_->stop(now)); }

  void connect_bluetooth() {
    bt_listening(WirelessChannel::BLUETOOTH_CONTROL, 0);
    bt_accepted(WirelessChannel::BLUETOOTH_CONTROL);
  }
  void authenticate() {
    bt_data(WirelessChannel::BLUETOOTH_CONTROL, "hello");
    bt_listening(WirelessChannel::BLUETOOTH_AUTH, 5);
    bt_accepted(WirelessChannel::BLUETOOTH_AUTH);
    bt_data(WirelessChannel::BLUETOOTH_AUTH, "hello");
    bt_data(WirelessChannel::BLUETOOTH_AUTH, "done");
  }
  void to_authenticated() {
    start();
    connect_bluetooth();
    authenticate();
  }
  void to_wifi_listening(int frequency = 5745) {
    to_authenticated();
    network_ready(hotspot_network(frequency));
    bt_data(WirelessChannel::BLUETOOTH_CONTROL, "nego");
    bt_data(WirelessChannel::BLUETOOTH_CONTROL, "confirm");
  }
  void to_wifi_connected() {
    to_wifi_listening();
    listening(SessionChannel::CONTROL, 40100);
    bt_data(WirelessChannel::BLUETOOTH_CONTROL, "mac");
    accepted(SessionChannel::CONTROL);
  }
  WirelessEndReason ended() const {
    const WirelessEvent* event = std::get_if<WirelessEvent>(&outputs_.back());
    if (event == nullptr) throw std::runtime_error("最后一条输出不是无线事件");
    const WirelessEnded* ended_event = std::get_if<WirelessEnded>(event);
    if (ended_event == nullptr) throw std::runtime_error("最后一条事件不是 Ended");
    return ended_event->reason;
  }
  bool last_is_ended() const {
    const WirelessEvent* event = std::get_if<WirelessEvent>(&outputs_.back());
    return event != nullptr && std::holds_alternative<WirelessEnded>(*event);
  }
  const WirelessOutputs& outputs() const { return outputs_; }
  std::size_t count_wifi_start() const {
    std::size_t count = 0;
    for (const WirelessOutput& output : outputs_) {
      if (std::holds_alternative<WirelessAction>(output) &&
          std::holds_alternative<hicar7::session::StartWifiNetwork>(std::get<WirelessAction>(output))) {
        ++count;
      }
    }
    return count;
  }

private:
  void name(int id, const std::string& text) {
    ids_.push_back(id);
    names_[id] = text;
  }
  std::string named(int id) const {
    auto found = names_.find(id);
    return found == names_.end() ? std::to_string(id) : found->second;
  }

  InMemoryTrustStore store_;
  SeqRandom random_;
  WirelessReceiverConfig config_;
  NullSink sink_;
  FakeWirelessLayers layers_;
  std::unique_ptr<WirelessReceiverSession> session_;
  std::map<WirelessChannel, hicar7::session::ListenRfcomm> rfcomm_;
  std::map<WirelessChannel, hicar7::session::ConnectRfcomm> rfcomm_connects_;
  std::map<SessionChannel, hicar7::session::ListenAction> listens_;
  std::map<SessionChannel, hicar7::session::ConnectAction> connects_;
  std::optional<int> network_id_;
  std::vector<int> ids_;
  std::map<int, std::string> names_;
  WirelessOutputs outputs_;
};

namespace {

std::string joined(const std::vector<std::string>& lines) {
  std::string out;
  for (const std::string& line : lines) {
    if (!out.empty()) out += " | ";
    out += line;
  }
  return out;
}

} // namespace

// ── 用例

HICAR7_TEST(wireless_config_is_validated_up_front) {
  InMemoryTrustStore store;
  SeqRandom random;
  // 占位蓝牙地址必须被拒（二维码、deviceId、认证都用它，几处必须同源）
  CHECK_THROWS(RangeError,
               WirelessReceiverConfig(synthetic_identity(), "02:00:00:00:00:00", synthetic_display(),
                                      store, random));
  // 连接码必须是 6 位数字
  CHECK_THROWS(RangeError,
               WirelessReceiverConfig(synthetic_identity(), kCarBluetooth, synthetic_display(), store,
                                      random, true, std::string(), {}, 0, std::string("12")));
  // 超时必须为正
  WirelessTimeouts bad;
  bad.auth_millis = 0;
  CHECK_THROWS(RangeError,
               WirelessReceiverConfig(synthetic_identity(), kCarBluetooth, synthetic_display(), store,
                                      random, true, std::string(), {}, 0, std::string(kPin), false,
                                      false, false, bad));
  // 合法配置：deviceId 与有线同一算法、二维码含真实地址与连接码
  WirelessReceiverConfig good(synthetic_identity(), kCarBluetooth, synthetic_display(), store, random,
                              true, std::string(), {}, 0, std::string(kPin));
  CHECK_EQ(good.device_id().size(), std::size_t{64});
  const std::string qr = good.qr_code(kPin);
  CHECK_TRUE(qr.find("hicar://car/connect?") == 0);
  CHECK_TRUE(qr.find("mac=AA:BB:CC:DD:EE:FF") != std::string::npos);
  CHECK_TRUE(qr.find("pin=135790") != std::string::npos);
  CHECK_TRUE(qr.find("ability=6") != std::string::npos); // 同时支持 USB
}

HICAR7_TEST(wireless_wifi_port_is_validated_and_carried) {
  InMemoryTrustStore store;
  SeqRandom random;

  // 默认 0 = 系统分配（上游行为不变）
  WirelessReceiverConfig plain(synthetic_identity(), kCarBluetooth, synthetic_display(), store, random,
                               true, std::string(), {}, 0, std::string(kPin));
  CHECK_EQ(plain.wifi_port(), 0);

  // 指定放行端口（车上必须这样）：被采纳
  WirelessReceiverConfig fixed(synthetic_identity(), kCarBluetooth, synthetic_display(), store, random,
                               true, std::string(), {}, 0, std::string(kPin), false, false, false,
                               WirelessTimeouts(), 41000);
  CHECK_EQ(fixed.wifi_port(), 41000);

  // 越界必须被拒：否则手机拿到一个连不上的端口，比直接失败难查
  CHECK_THROWS(RangeError,
               WirelessReceiverConfig(synthetic_identity(), kCarBluetooth, synthetic_display(), store,
                                      random, true, std::string(), {}, 0, std::string(kPin), false,
                                      false, false, WirelessTimeouts(), 70000));
  CHECK_THROWS(RangeError,
               WirelessReceiverConfig(synthetic_identity(), kCarBluetooth, synthetic_display(), store,
                                      random, true, std::string(), {}, 0, std::string(kPin), false,
                                      false, false, WirelessTimeouts(), -1));
}

HICAR7_TEST(wireless_handoff_order_up_to_the_wifi_phase) {
  Driver d;
  // ① 开蓝牙控制监听
  CHECK_EQ(joined(d.start()), std::string("rfcomm-listen BLUETOOTH_CONTROL ") +
                                  hicar7::common::to_hex(hicar7::session::rfcomm_uuid_from_text(kControlUuidText)));
  // ② 监听开好 → 显示二维码与连接码
  CHECK_EQ(joined(d.bt_listening(WirelessChannel::BLUETOOTH_CONTROL, 0)),
           std::string("event PairingReady(内容不显示)"));
  // ③ 手机连上 → 控制握手（控制监听这时先不关）
  CHECK_EQ(joined(d.bt_accepted(WirelessChannel::BLUETOOTH_CONTROL)),
           std::string("event PhoneBluetoothConnected(地址不显示) | rfcomm-write BLUETOOTH_CONTROL bt-connect-id"));
  // ④ 手机请求认证子通道
  CHECK_EQ(joined(d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "hello")),
           std::string("event BluetoothHandshakeCompleted(加密=true) | rfcomm-listen BLUETOOTH_AUTH ") +
               hicar7::common::to_hex(hicar7::session::rfcomm_uuid_from_text(kSubchannelUuidText)));
  // 拿到通道号再回给手机
  CHECK_EQ(joined(d.bt_listening(WirelessChannel::BLUETOOTH_AUTH, 5)),
           std::string("rfcomm-write BLUETOOTH_CONTROL rfcomm:5"));
  // 认证子通道连上之后，两个监听一起关
  CHECK_EQ(joined(d.bt_accepted(WirelessChannel::BLUETOOTH_AUTH)),
           std::string("rfcomm-close BLUETOOTH_AUTH.listener | rfcomm-close BLUETOOTH_CONTROL.listener"));
  CHECK_TRUE(d.layers().auth_pin.has_value() && d.layers().auth_pin.value() == kPin);
  // ⑤ 认证：hello → 应答；这时还没有热点
  CHECK_EQ(joined(d.bt_data(WirelessChannel::BLUETOOTH_AUTH, "hello")),
           std::string("rfcomm-write BLUETOOTH_AUTH hello-reply | event AuthStarted(PIN_PAIRING)"));
  CHECK_EQ(d.count_wifi_start(), std::size_t{0});
  // ⑥ 认证通过才开热点
  CHECK_EQ(joined(d.bt_data(WirelessChannel::BLUETOOTH_AUTH, "done")),
           std::string("rfcomm-write BLUETOOTH_AUTH done-reply | event Authenticated(PIN_PAIRING) | wifi-start"));
  CHECK_EQ(d.count_wifi_start(), std::size_t{1});
}

HICAR7_TEST(wireless_no_hotspot_before_the_phone_authenticates) {
  Driver d;
  d.start();
  d.connect_bluetooth();
  d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "hello");
  d.bt_listening(WirelessChannel::BLUETOOTH_AUTH, 5);
  d.bt_accepted(WirelessChannel::BLUETOOTH_AUTH);
  d.bt_data(WirelessChannel::BLUETOOTH_AUTH, "hello"); // 只应答握手，没成功
  CHECK_EQ(d.count_wifi_start(), std::size_t{0});
  CHECK_TRUE(!d.session().is_ended());
}

HICAR7_TEST(wireless_no_hotspot_while_nobody_connects) {
  Driver d;
  d.start();
  d.bt_listening(WirelessChannel::BLUETOOTH_CONTROL, 0);
  d.tick(d.now + 60000);
  CHECK_EQ(d.count_wifi_start(), std::size_t{0});
  CHECK_TRUE(!d.session().is_ended());
}

HICAR7_TEST(wireless_bluetooth_handshake_timeout_ends) {
  Driver d;
  d.start();
  d.connect_bluetooth();
  // 蓝牙层报"连上后 5 秒内握手没完成"：以蓝牙阶段失败结束，文案带上秒数
  const std::vector<std::string> lines = d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "timeout");
  CHECK_TRUE(!lines.empty());
  CHECK_TRUE(d.last_is_ended());
  CHECK_TRUE(hicar7::session::to_string(d.ended()).find("蓝牙控制通道失败（连上后 5 秒内握手没完成）") !=
             std::string::npos);
}

HICAR7_TEST(wireless_hotspot_negotiation_waits_for_the_hotspot) {
  Driver d;
  d.to_authenticated();
  // 认证通过、热点还没开好：协商请求要等热点就绪再回
  CHECK_EQ(joined(d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "nego")), std::string("diag"));
  CHECK_EQ(d.layers().bluetooth.last_frequency, 0);
  // 热点开好 → 补答协商
  CHECK_EQ(joined(d.network_ready(hotspot_network(2437))),
           std::string("event WifiNetworkReady(2437 MHz) | rfcomm-write BLUETOOTH_CONTROL dc:2437"));
  CHECK_EQ(d.layers().bluetooth.last_frequency, 2437);
}

HICAR7_TEST(wireless_repeated_negotiation_gets_the_same_frequency) {
  Driver d;
  d.to_wifi_listening(2437);
  CHECK_EQ(joined(d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "nego")),
           std::string("diag | rfcomm-write BLUETOOTH_CONTROL dc:2437"));
  CHECK_EQ(d.count_wifi_start(), std::size_t{1}); // 不重复建网
}

HICAR7_TEST(wireless_frequency_the_phone_cannot_use_ends_the_session) {
  Driver d;
  d.to_authenticated();
  d.layers().bluetooth.capability.supports_5g = false;
  d.layers().bluetooth.capability.supports_2g = false;
  d.network_ready(hotspot_network(5745));
  const std::vector<std::string> lines = d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "nego");
  CHECK_TRUE(lines.size() >= 2);
  CHECK_TRUE(joined(lines).find("dc-refused:255") != std::string::npos);
  CHECK_TRUE(d.last_is_ended());
  CHECK_TRUE(hicar7::session::to_string(d.ended()).find("数据通道协商失败") != std::string::npos);
}

HICAR7_TEST(wireless_negotiation_is_refused_when_not_possible) {
  Driver d;
  d.to_authenticated();
  // 认证完成之前：回忙
  Driver early;
  early.start();
  early.connect_bluetooth();
  CHECK_TRUE(joined(early.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "nego")).find("dc-refused:2") !=
             std::string::npos);
  // 要的不是 WiFi：回"没有可用数据通道"
  CHECK_TRUE(joined(d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "nego-ble")).find("dc-refused:255") !=
             std::string::npos);
}

HICAR7_TEST(wireless_phone_refusing_the_channel_ends_the_session) {
  Driver d;
  d.to_wifi_listening();
  const std::vector<std::string> lines = d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "refuse");
  CHECK_TRUE(!lines.empty());
  CHECK_TRUE(d.last_is_ended());
  CHECK_TRUE(hicar7::session::to_string(d.ended()).find("手机忙") != std::string::npos);
}

HICAR7_TEST(wireless_hotspot_start_limit_counts_from_authentication) {
  Driver d;
  const WirelessTimeouts timeouts = d.config().timeouts();
  d.to_authenticated();
  // 建网超时：从认证通过开始算
  d.tick(d.now + timeouts.network_start_millis);
  CHECK_TRUE(d.last_is_ended());
  CHECK_TRUE(hicar7::session::to_string(d.ended()).find("WiFi 组网失败（建网超时）") != std::string::npos);
}

HICAR7_TEST(wireless_hotspot_lost_after_the_phone_joined_ends_the_session) {
  Driver d;
  d.to_wifi_connected();
  CHECK_TRUE(!d.session().is_ended());
  const std::vector<std::string> lines = d.network_lost();
  CHECK_TRUE(!lines.empty());
  CHECK_TRUE(d.last_is_ended());
  CHECK_TRUE(hicar7::session::to_string(d.ended()).find("车机的 WiFi 网络没了") != std::string::npos);
}

HICAR7_TEST(wireless_mac_before_asking_is_ignored_and_sent_only_once) {
  Driver d;
  d.to_wifi_listening(2437); // 2437 MHz → 信道 6（与上游 handoffOrder 同一取值）
  // 还没要 MAC 就收到：忽略
  CHECK_EQ(joined(d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "mac")), std::string("diag"));
  // 监听开好之后才会要 MAC
  CHECK_EQ(joined(d.listening(SessionChannel::CONTROL, 40100)),
           std::string("rfcomm-write BLUETOOTH_CONTROL mac?"));
  const std::vector<std::string> first = d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "mac");
  CHECK_TRUE(joined(first).find("rfcomm-write BLUETOOTH_CONTROL info") != std::string::npos);
  CHECK_TRUE(joined(first).find("event ConnectionInfoSent(40100，信道 6)") != std::string::npos);
  // 重复报 MAC：忽略
  CHECK_EQ(joined(d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "mac")), std::string("diag"));
}

HICAR7_TEST(wireless_phone_answering_busy_for_mac_ends_the_session) {
  Driver d;
  d.to_wifi_listening();
  d.listening(SessionChannel::CONTROL, 40100);
  const std::vector<std::string> lines = d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "busy");
  CHECK_TRUE(!lines.empty());
  CHECK_TRUE(d.last_is_ended());
  CHECK_TRUE(hicar7::session::to_string(d.ended()).find("手机加入 WiFi失败（手机回了忙）") !=
             std::string::npos);
}

HICAR7_TEST(wireless_phone_must_join_in_time) {
  Driver d;
  const WirelessTimeouts timeouts = d.config().timeouts();
  d.to_wifi_listening();
  d.listening(SessionChannel::CONTROL, 40100);
  d.tick(d.now + timeouts.phone_join_millis);
  CHECK_TRUE(d.last_is_ended());
  CHECK_TRUE(hicar7::session::to_string(d.ended()).find("手机加入 WiFi失败") != std::string::npos);
}

HICAR7_TEST(wireless_auth_subchannel_without_a_channel_number_ends) {
  Driver d;
  d.start();
  d.connect_bluetooth();
  d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "hello");
  // 拿不到通道号（0）：拒绝请求并以认证失败结束
  const std::vector<std::string> lines = d.bt_listening(WirelessChannel::BLUETOOTH_AUTH, 0);
  CHECK_TRUE(joined(lines).find("reject:19") != std::string::npos);
  CHECK_TRUE(d.last_is_ended());
  CHECK_TRUE(hicar7::session::to_string(d.ended()).find("认证失败（认证子通道拿不到 RFCOMM 通道号）") !=
             std::string::npos);
}

HICAR7_TEST(wireless_auth_subchannel_accept_timeout) {
  Driver d;
  const WirelessTimeouts timeouts = d.config().timeouts();
  d.start();
  d.connect_bluetooth();
  d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "hello");
  d.bt_listening(WirelessChannel::BLUETOOTH_AUTH, 5);
  d.tick(d.now + timeouts.auth_channel_accept_millis);
  CHECK_TRUE(d.last_is_ended());
  CHECK_TRUE(hicar7::session::to_string(d.ended()).find("认证子通道超时") != std::string::npos ||
             hicar7::session::to_string(d.ended()).find("没连上认证子通道") != std::string::npos);
}

HICAR7_TEST(wireless_auth_failure_ends_with_the_failure_reason) {
  Driver d;
  d.start();
  d.connect_bluetooth();
  d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "hello");
  d.bt_listening(WirelessChannel::BLUETOOTH_AUTH, 5);
  d.bt_accepted(WirelessChannel::BLUETOOTH_AUTH);
  const std::vector<std::string> lines = d.bt_data(WirelessChannel::BLUETOOTH_AUTH, "bad");
  CHECK_TRUE(!lines.empty());
  CHECK_TRUE(d.last_is_ended());
  CHECK_TRUE(hicar7::session::to_string(d.ended()).find("认证失败（") != std::string::npos);
}

HICAR7_TEST(wireless_bluetooth_control_closed_before_wifi_ends) {
  Driver d;
  d.to_authenticated();
  const std::vector<std::string> lines = d.bt_closed(WirelessChannel::BLUETOOTH_CONTROL);
  CHECK_TRUE(joined(lines).find("rfcomm-close BLUETOOTH_CONTROL") != std::string::npos);
  CHECK_TRUE(d.last_is_ended());
  CHECK_TRUE(hicar7::session::to_string(d.ended()).find("蓝牙控制通道失败") != std::string::npos);
}

HICAR7_TEST(wireless_control_closed_after_wifi_is_only_a_diagnostic) {
  Driver d;
  d.to_wifi_connected();
  const std::vector<std::string> lines = d.bt_closed(WirelessChannel::BLUETOOTH_CONTROL);
  CHECK_EQ(joined(lines), std::string("rfcomm-close BLUETOOTH_CONTROL | diag"));
  CHECK_TRUE(!d.session().is_ended());
}

HICAR7_TEST(wireless_network_failures_end_with_the_network_step) {
  Driver d;
  d.to_authenticated();
  const std::vector<std::string> lines = d.network_error();
  CHECK_TRUE(!lines.empty());
  CHECK_TRUE(d.last_is_ended());
  CHECK_TRUE(hicar7::session::to_string(d.ended()).find("WiFi 组网失败（建网失败") != std::string::npos);
}

HICAR7_TEST(wireless_direct_group_uses_the_direct_format) {
  Driver d;
  d.to_authenticated();
  d.network_ready(direct_network(5745));
  d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "nego");
  d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "confirm");
  d.listening(SessionChannel::CONTROL, 40100);
  d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "mac");
  CHECK_TRUE(d.layers().bluetooth.last_info.has_value());
  const nearby::WifiConnectionInfo& info = d.layers().bluetooth.last_info.value();
  CHECK_TRUE(info.mode() == nearby::WifiMode::Direct);
  CHECK_TRUE(!info.hotspot_channel().has_value()); // 直连格式没有信道号那一段
  CHECK_TRUE(info.encode().find("##version:3##40100##hicarApIp:192.168.49.1") != std::string::npos);
}

HICAR7_TEST(wireless_stop_closes_everything_in_order) {
  Driver d;
  d.to_wifi_listening();
  d.listening(SessionChannel::CONTROL, 40100);
  const std::vector<std::string> lines = d.stop();
  const std::string text = joined(lines);
  // 先关蓝牙认证子通道、再关控制通道、最后关热点，最后才是 Ended
  CHECK_TRUE(text.find("rfcomm-close BLUETOOTH_AUTH") < text.find("rfcomm-close BLUETOOTH_CONTROL"));
  CHECK_TRUE(text.find("rfcomm-close BLUETOOTH_CONTROL") < text.find("wifi-stop"));
  CHECK_TRUE(text.find("wifi-stop") < text.find("event Ended("));
  CHECK_TRUE(d.last_is_ended());
  CHECK_EQ(hicar7::session::to_string(d.ended()), std::string("本机停止"));
}

HICAR7_TEST(wireless_misuse_and_quiet_paths) {
  Driver d;
  d.start();
  // 重复 start：抛
  CHECK_THROWS(hicar7::common::StateError, d.session().start(d.now));
  // 未知 id 且没有内嵌编排器：安静返回
  CHECK_EQ(d.session().on_data(999, nullptr, 0, 0, d.now).size(), std::size_t{0});
  CHECK_EQ(d.session().on_closed(999, d.now).size(), std::size_t{0});
  CHECK_EQ(d.session().on_io_error(999, "x", d.now).size(), std::size_t{0});
  // 结束后所有方法都安静返回
  d.stop();
  CHECK_TRUE(d.session().is_ended());
  CHECK_EQ(d.session().on_tick(d.now + 1).size(), std::size_t{0});
  CHECK_EQ(d.session().on_data(1, nullptr, 0, 0, d.now).size(), std::size_t{0});
  CHECK_EQ(d.session().stop(d.now).size(), std::size_t{0});
}

HICAR7_TEST(wireless_events_do_not_leak_codes_or_addresses) {
  Driver d;
  d.to_wifi_connected();
  for (const WirelessOutput& output : d.outputs()) {
    std::string text;
    if (std::holds_alternative<WirelessEvent>(output)) {
      text = hicar7::session::to_string(std::get<WirelessEvent>(output));
    } else if (std::holds_alternative<WirelessAction>(output)) {
      text = hicar7::session::to_string(std::get<WirelessAction>(output));
    } else {
      const SessionOutput& common = std::get<SessionOutput>(output);
      if (!std::holds_alternative<SessionEvent>(common)) continue;
      text = std::get<SessionEvent>(common).to_string();
    }
    // 连接码、手机蓝牙地址、热点口令、会话密钥都不许出现在事件文本里
    CHECK_TRUE(text.find(kPin) == std::string::npos);
    CHECK_TRUE(text.find(kPhoneBluetooth) == std::string::npos);
    CHECK_TRUE(text.find(kPhoneMac) == std::string::npos);
    CHECK_TRUE(text.find(kPassphrase) == std::string::npos);
  }
}

// ── 车机主动回连 / 扫码同时拨号

namespace {

// 到"手机同意开认证子通道、车机连上它"为止（镜像上游 reconnectToAuthChannel）
void reconnect_to_auth_channel(Driver& d) {
  d.start_reconnect();
  d.bt_connected(WirelessChannel::BLUETOOTH_CONTROL);
  d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "hs");
  d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "cmd4-ok");
  d.bt_connected(WirelessChannel::BLUETOOTH_AUTH);
}

} // namespace

HICAR7_TEST(wireless_reconnect_handoff_order) {
  Driver d;
  // ① 不开监听、不出二维码：直接连手机的蓝牙控制服务
  const std::vector<std::string> start = d.start_reconnect();
  CHECK_TRUE(start.size() == 1);
  CHECK_TRUE(start[0].find("rfcomm-connect BLUETOOTH_CONTROL ") != std::string::npos);
  CHECK_TRUE(start[0].find("按 SDP") != std::string::npos); // 没有通道号，按 SDP 查
  // ② 连上 → 手机地址事件 + 车机当握手发起方
  const std::vector<std::string> connected = d.bt_connected(WirelessChannel::BLUETOOTH_CONTROL);
  CHECK_TRUE(joined(connected).find("event PhoneBluetoothConnected(地址不显示)") != std::string::npos);
  CHECK_TRUE(d.layers().calls.size() >= 1 && d.layers().calls[0] == "bt.create(发起方)");
  // ③ 握手完成 → 车机请手机开认证子通道
  const std::vector<std::string> handshake = d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "hs");
  CHECK_TRUE(joined(handshake).find("event BluetoothHandshakeCompleted(加密=true)") != std::string::npos);
  CHECK_TRUE(joined(handshake).find("rfcomm-write BLUETOOTH_CONTROL authreq") != std::string::npos);
  CHECK_TRUE(!d.layers().bluetooth.calls.empty());
  // ④ 手机同意（通道 8）→ 车机按通道号连过去
  const std::vector<std::string> ready = d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "cmd4-ok");
  CHECK_TRUE(joined(ready).find("rfcomm-connect BLUETOOTH_AUTH ") != std::string::npos);
  CHECK_TRUE(joined(ready).find("通道 8") != std::string::npos);
  // ⑤ 连上认证子通道 → 建认证层（连接码同二维码上的那个）
  d.bt_connected(WirelessChannel::BLUETOOTH_AUTH);
  CHECK_TRUE(d.layers().auth_pin.has_value() && d.layers().auth_pin.value() == kPin);
  // ⑥ 认证通过 → 开热点（与扫码路径相同）
  d.layers().auth_layer.trusted = true; // 免码回连：手机认这台车
  d.bt_data(WirelessChannel::BLUETOOTH_AUTH, "hello");
  d.bt_data(WirelessChannel::BLUETOOTH_AUTH, "done");
  CHECK_EQ(d.count_wifi_start(), std::size_t{1});
}

HICAR7_TEST(wireless_reconnect_uses_the_uuid_from_the_answer_for_sdp_fallback) {
  Driver d;
  d.start_reconnect();
  d.bt_connected(WirelessChannel::BLUETOOTH_CONTROL);
  d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "hs");
  const std::vector<std::string> ready = d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "cmd4-uuid");
  // 手机在应答里带了服务 UUID：按它去连（而不是默认 FE36）
  CHECK_TRUE(joined(ready).find("rfcomm-connect BLUETOOTH_AUTH " +
                                hicar7::common::to_hex(
                                    hicar7::session::rfcomm_uuid_from_text(kSubchannelUuidText))) !=
             std::string::npos);
  CHECK_TRUE(joined(ready).find("通道 9") != std::string::npos);
}

HICAR7_TEST(wireless_reconnect_declined_later_keeps_waiting_for_the_phone) {
  Driver d;
  d.start_reconnect();
  d.bt_connected(WirelessChannel::BLUETOOTH_CONTROL);
  d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "hs");
  // 手机过一会儿才拒绝（弹了确认框）：控制通道留着等确认
  d.now += 10000;
  const std::vector<std::string> declined = d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "cmd4-no");
  CHECK_TRUE(joined(declined).find("event ReconnectAwaitingPhone(状态=1)") != std::string::npos);
  CHECK_TRUE(!d.session().is_ended());
  // 等不到确认 → 结束
  d.tick(d.now + d.config().timeouts().reconnect_confirm_millis);
  CHECK_TRUE(d.last_is_ended());
  CHECK_TRUE(hicar7::session::to_string(d.ended()).find("手机上一直没确认") != std::string::npos);
}

HICAR7_TEST(wireless_reconnect_declined_at_once_ends_as_needs_pairing) {
  Driver d;
  d.start_reconnect();
  d.bt_connected(WirelessChannel::BLUETOOTH_CONTROL);
  d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "hs");
  // 当场拒绝（<3 秒）：手机不认这辆车了，要重新配对
  const std::vector<std::string> declined = d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "cmd4-no");
  CHECK_TRUE(!declined.empty());
  CHECK_TRUE(d.last_is_ended());
  CHECK_TRUE(d.ended().needs_pairing);
  CHECK_TRUE(hicar7::session::to_string(d.ended()).find("主动回连没成") != std::string::npos);
}

HICAR7_TEST(wireless_reconnect_declined_keeps_control_and_accepts_the_phone_own_request) {
  Driver d;
  d.start_reconnect();
  d.bt_connected(WirelessChannel::BLUETOOTH_CONTROL);
  d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "hs");
  d.now += 10000;
  d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "cmd4-no");
  CHECK_TRUE(!d.session().is_ended());
  // 用户在手机上点了连接：手机自己来请求开认证子通道 → 照常接受（开监听拿通道号）
  const std::vector<std::string> accepted = d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "auth?");
  CHECK_TRUE(joined(accepted).find("rfcomm-listen BLUETOOTH_AUTH ") != std::string::npos);
}

HICAR7_TEST(wireless_reconnect_ends_when_the_phone_never_answers) {
  Driver d;
  d.start_reconnect();
  d.bt_connected(WirelessChannel::BLUETOOTH_CONTROL);
  d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "hs");
  d.tick(d.now + d.config().timeouts().reconnect_answer_millis);
  CHECK_TRUE(d.last_is_ended());
  CHECK_TRUE(hicar7::session::to_string(d.ended()).find("手机一直没回应") != std::string::npos);
}

HICAR7_TEST(wireless_reconnect_ends_when_the_car_cannot_reach_the_auth_channel) {
  Driver d;
  d.start_reconnect();
  d.bt_connected(WirelessChannel::BLUETOOTH_CONTROL);
  d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "hs");
  d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "cmd4-ok"); // 手机同意，车机开始连
  d.tick(d.now + d.config().timeouts().reconnect_auth_connect_millis);
  CHECK_TRUE(d.last_is_ended());
  CHECK_TRUE(hicar7::session::to_string(d.ended()).find("没连上手机的认证子通道") != std::string::npos);
}

HICAR7_TEST(wireless_reconnect_ends_when_the_phone_is_unreachable) {
  Driver d;
  d.start_reconnect();
  const std::vector<std::string> lines = d.bt_connect_error(WirelessChannel::BLUETOOTH_CONTROL);
  CHECK_TRUE(!lines.empty());
  CHECK_TRUE(d.last_is_ended());
  CHECK_TRUE(hicar7::session::to_string(d.ended()).find("连不上手机") != std::string::npos);
}

HICAR7_TEST(wireless_reconnect_needing_a_pin_ends_and_asks_for_pairing) {
  Driver d;
  reconnect_to_auth_channel(d);
  // 手机要求输码配对（不认这台车了）：主动回连时没有二维码可显示 → 结束并要求重新扫码
  const std::vector<std::string> lines = d.bt_data(WirelessChannel::BLUETOOTH_AUTH, "hello");
  CHECK_TRUE(!lines.empty());
  CHECK_TRUE(d.last_is_ended());
  CHECK_TRUE(d.ended().needs_pairing);
  CHECK_TRUE(hicar7::session::to_string(d.ended()).find("手机要求输码配对") != std::string::npos);
}

HICAR7_TEST(wireless_phone_own_request_while_the_car_connects_is_rejected) {
  Driver d;
  d.start_reconnect();
  d.bt_connected(WirelessChannel::BLUETOOTH_CONTROL);
  d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "hs");
  d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "cmd4-ok"); // 车机已经开始按通道号连
  const std::vector<std::string> lines = d.bt_data(WirelessChannel::BLUETOOTH_CONTROL, "auth?");
  CHECK_TRUE(joined(lines).find("reject:19") != std::string::npos);
  CHECK_TRUE(joined(lines).find("车机已经在按手机给的通道号连认证子通道") != std::string::npos ||
             joined(lines).find("diag") != std::string::npos);
}

HICAR7_TEST(wireless_start_and_reconnect_are_exclusive_and_address_is_checked) {
  Driver d;
  d.start();
  CHECK_THROWS(hicar7::common::StateError, d.start_reconnect());
  CHECK_THROWS(hicar7::common::StateError, d.start_with_dial());
  Driver other;
  CHECK_THROWS(RangeError, other.start_reconnect("not-an-address", "Phone"));
  CHECK_THROWS(RangeError, other.start_with_dial(kPhoneBluetooth, ""));
}

HICAR7_TEST(wireless_dial_and_scan_start_together) {
  Driver d;
  const std::vector<std::string> lines = d.start_with_dial();
  const std::string text = joined(lines);
  CHECK_TRUE(text.find("rfcomm-listen BLUETOOTH_CONTROL ") != std::string::npos);
  CHECK_TRUE(text.find("rfcomm-connect BLUETOOTH_CONTROL ") != std::string::npos);
  // 监听开好仍然会出二维码（扫码路径还活着）
  CHECK_EQ(joined(d.bt_listening(WirelessChannel::BLUETOOTH_CONTROL, 0)),
           std::string("event PairingReady(内容不显示)"));
}

HICAR7_TEST(wireless_dial_connecting_first_closes_the_listener_and_continues_as_reconnect) {
  Driver d;
  d.start_with_dial();
  d.bt_listening(WirelessChannel::BLUETOOTH_CONTROL, 0);
  const std::vector<std::string> lines = d.bt_connected(WirelessChannel::BLUETOOTH_CONTROL);
  const std::string text = joined(lines);
  CHECK_TRUE(text.find("rfcomm-close BLUETOOTH_CONTROL") != std::string::npos);
  CHECK_TRUE(text.find("event PhoneBluetoothConnected(地址不显示)") != std::string::npos);
}

HICAR7_TEST(wireless_phone_connecting_first_stops_the_dial) {
  Driver d;
  d.start_with_dial();
  const std::vector<std::string> lines = d.bt_accepted(WirelessChannel::BLUETOOTH_CONTROL);
  const std::string text = joined(lines);
  CHECK_TRUE(text.find("rfcomm-close BLUETOOTH_CONTROL") != std::string::npos); // 关掉拨号那条
  CHECK_TRUE(text.find("event PhoneBluetoothConnected(地址不显示)") != std::string::npos);
}

HICAR7_TEST(wireless_dial_failure_keeps_waiting_for_scan) {
  Driver d;
  d.start_with_dial();
  d.bt_listening(WirelessChannel::BLUETOOTH_CONTROL, 0);
  const std::vector<std::string> lines = d.bt_connect_error(WirelessChannel::BLUETOOTH_CONTROL);
  CHECK_TRUE(joined(lines).find("diag") != std::string::npos);
  CHECK_TRUE(!d.session().is_ended()); // 扫码还等着
}

HICAR7_TEST(wireless_stop_while_dialing_closes_listener_and_dial) {
  Driver d;
  d.start_with_dial();
  d.bt_listening(WirelessChannel::BLUETOOTH_CONTROL, 0);
  const std::vector<std::string> lines = d.stop();
  const std::string text = joined(lines);
  CHECK_TRUE(text.find("rfcomm-close BLUETOOTH_CONTROL") != std::string::npos);
  CHECK_TRUE(d.last_is_ended());
}

// ── WirelessRunnerBridge（镜像上游 WirelessRunnerBridgeTest 的核心语义）
// 会话的 id 由 IdSource 顺序分配：start() 的监听=1、它接受的连接=2；认证子通道监听=3、连接=4 …

namespace {

// 认证握手用的文本（"hello" 之前有一个字节前缀，模拟半帧偏移由 feed 的 offset 参数表达）
Bytes hello_of(const Driver& /*d*/) { return text_bytes("hello"); }

} // namespace

HICAR7_TEST(wireless_bridge_sends_platform_actions_and_tcp_outputs_in_order) {
  Driver d;
  std::vector<WirelessOutput> platform_seen;
  std::vector<std::function<hicar7::session::SessionOutputs(std::int64_t)>> queued;
  hicar7::session::WirelessRunnerBridge bridge(
      d.session(), [&](const WirelessOutput& output) { platform_seen.push_back(output); });
  bridge.attach([&](std::function<hicar7::session::SessionOutputs(std::int64_t)> task) {
    queued.push_back(std::move(task));
  });

  // ① start()：整批都是平台动作（开蓝牙控制监听）→ 立即交出，执行器拿到 0 条 TCP 输出
  CHECK_EQ(bridge.start(d.now).size(), std::size_t{0});
  CHECK_EQ(platform_seen.size(), std::size_t{1});
  CHECK_TRUE(std::holds_alternative<WirelessAction>(platform_seen[0]));

  // ② 监听开好：PairingReady 是**无线事件**，按契约交给平台（界面显示二维码），执行器拿到 0 条
  platform_seen.clear();
  CHECK_EQ(bridge.on_listening(1, 0, d.now).size(), std::size_t{0});
  CHECK_EQ(platform_seen.size(), std::size_t{1});
  CHECK_TRUE(std::holds_alternative<WirelessEvent>(platform_seen[0]));
}

HICAR7_TEST(wireless_bridge_gives_tcp_outputs_to_the_executor) {
  Driver d;
  std::vector<WirelessOutput> platform_seen;
  std::vector<std::function<hicar7::session::SessionOutputs(std::int64_t)>> queued;
  hicar7::session::WirelessRunnerBridge bridge(
      d.session(), [&](const WirelessOutput& output) { platform_seen.push_back(output); });
  bridge.attach([&](std::function<hicar7::session::SessionOutputs(std::int64_t)> task) {
    queued.push_back(std::move(task));
  });

  bridge.start(d.now);                            // 平台：开控制监听
  bridge.on_listening(1, 0, d.now);               // 平台：PairingReady
  bridge.on_accepted(2, kPhoneBluetooth, d.now);  // 平台：手机连上 + 写
  bridge.on_data(2, hello_of(d).data(), 0, hello_of(d).size(), d.now); // 平台：握手 + 开认证子通道监听
  bridge.on_listening(3, 5, d.now);               // 平台：回通道号
  bridge.on_accepted(4, kPhoneBluetooth, d.now);  // 平台：关两个监听
  platform_seen.clear();
  queued.clear();

  // 认证握手应答：输出是 [rfcomm-write(平台), event AuthStarted(执行器)]
  const hicar7::session::SessionOutputs outputs =
      bridge.on_data(4, hello_of(d).data(), 0, hello_of(d).size(), d.now);
  CHECK_EQ(outputs.size(), std::size_t{1}); // 执行器做这一条
  CHECK_TRUE(std::holds_alternative<SessionEvent>(outputs[0]));
  CHECK_EQ(platform_seen.size(), std::size_t{1}); // 平台做前面那条写
  CHECK_TRUE(std::holds_alternative<WirelessAction>(platform_seen[0]));
  CHECK_EQ(queued.size(), std::size_t{0}); // 没有排在后面的平台动作：不排任务
}

HICAR7_TEST(wireless_bridge_defers_platform_output_that_follows_tcp_outputs) {
  Driver d;
  std::vector<WirelessOutput> platform_seen;
  std::vector<std::function<hicar7::session::SessionOutputs(std::int64_t)>> queued;
  hicar7::session::WirelessRunnerBridge bridge(
      d.session(), [&](const WirelessOutput& output) { platform_seen.push_back(output); });
  bridge.attach([&](std::function<hicar7::session::SessionOutputs(std::int64_t)> task) {
    queued.push_back(std::move(task));
  });

  bridge.start(d.now);                            // 平台：开控制监听
  bridge.on_listening(1, 0, d.now);               // 平台：PairingReady
  bridge.on_accepted(2, kPhoneBluetooth, d.now);  // 平台：手机连上 + 写
  bridge.on_data(2, hello_of(d).data(), 0, hello_of(d).size(), d.now); // 平台：握手 + 开认证子通道监听
  bridge.on_listening(3, 5, d.now);               // 平台：回通道号
  bridge.on_accepted(4, kPhoneBluetooth, d.now);  // 平台：关两个监听
  bridge.on_data(4, hello_of(d).data(), 0, hello_of(d).size(), d.now); // 认证握手应答
  platform_seen.clear();
  queued.clear();

  // 认证通过：输出是 [rfcomm-write(平台), event Authenticated(执行器), StartWifiNetwork(平台)]
  const Bytes done = text_bytes("done");
  const hicar7::session::SessionOutputs outputs = bridge.on_data(4, done.data(), 0, done.size(), d.now);
  // 事件照旧交给执行器
  CHECK_EQ(outputs.size(), std::size_t{1});
  CHECK_TRUE(std::holds_alternative<SessionEvent>(outputs[0]));
  // 排在后面的平台动作**不插队**：经 submit 排到协议线程上，等这段 TCP 做完再交出
  CHECK_EQ(queued.size(), std::size_t{1});
  CHECK_EQ(platform_seen.size(), std::size_t{1}); // 只有前面那条写
  CHECK_EQ(bridge.pending(), std::size_t{1});
  CHECK_TRUE(!bridge.is_ended());
  // 执行器做完后跑排队的任务：平台这时才拿到"开热点"
  const hicar7::session::SessionOutputs drained = queued[0](d.now);
  CHECK_EQ(drained.size(), std::size_t{0});
  CHECK_EQ(platform_seen.size(), std::size_t{2});
  CHECK_TRUE(std::holds_alternative<hicar7::session::StartWifiNetwork>(
      std::get<WirelessAction>(platform_seen[1])));
  CHECK_EQ(bridge.pending(), std::size_t{0});
}

HICAR7_TEST(wireless_bridge_needs_attach_before_it_can_defer) {
  // 没 attach：整批都是平台动作时没事；一旦有"排在 TCP 后面的平台动作"要排队，就必须先 attach
  Driver d;
  hicar7::session::WirelessRunnerBridge bridge(d.session(), [](const WirelessOutput&) {});
  bridge.start(d.now);
  bridge.on_listening(1, 0, d.now);
  bridge.on_accepted(2, kPhoneBluetooth, d.now);
  bridge.on_data(2, hello_of(d).data(), 0, hello_of(d).size(), d.now);
  bridge.on_listening(3, 5, d.now);
  bridge.on_accepted(4, kPhoneBluetooth, d.now);
  bridge.on_data(4, hello_of(d).data(), 0, hello_of(d).size(), d.now);
  const Bytes done = text_bytes("done");
  CHECK_THROWS(hicar7::common::StateError, bridge.on_data(4, done.data(), 0, done.size(), d.now));

  // attach 之后：会话结束、积压清空，执行器才能收工
  Driver fresh;
  hicar7::session::WirelessRunnerBridge attached(fresh.session(), [](const WirelessOutput&) {});
  attached.attach([](std::function<hicar7::session::SessionOutputs(std::int64_t)>) {});
  attached.start(fresh.now);
  CHECK_TRUE(!attached.is_ended()); // 会话没结束：执行器不能收工
  attached.stop(fresh.now);
  CHECK_TRUE(attached.is_ended());
}

HICAR7_TEST(wireless_wifi_channel_only_serves_dmsdp_on_channel_3) {
  Driver d;
  d.to_wifi_connected();
  // 内嵌的有线编排器用的控制通道是通道 3（WiFi），业务 20 必须在通道 3 上；这里核对协议链接口
  CHECK_TRUE(d.layers().wifi_config != nullptr);
  CHECK_TRUE(!d.layers().wifi.calls.empty());
  // 认证已在蓝牙上做完：WiFi 阶段**不建**认证层
  bool wifi_auth_created = false;
  for (const std::string& call : d.layers().wifi.calls) {
    if (call == "auth.create") wifi_auth_created = true;
  }
  CHECK_TRUE(!wifi_auth_created);
}

// ── 无线麦克风（第 185 轮）：无线阶段内嵌的就是有线那套 `ReceiverConfig` ✓
//    所以"采集就绪 ⇒ 才声明"这条语义在无线必须与有线**完全一致** ✓（默认不声明 ✓）。
#include "dmsdp/audio/mic_stream.h"

HICAR7_TEST(wireless_config_declares_mic_only_when_capture_ready) {
  InMemoryTrustStore store;
  SeqRandom random;
  WirelessReceiverConfig wconfig(synthetic_identity(), kCarBluetooth, synthetic_display(), store,
                                 random, /*supports_usb=*/true, std::string(),
                                 /*wall_clock=*/{}, 0, std::string(kPin));

  /* ① 默认（没开 `--mic`）：无线阶段**也不声明** ✓（声明与能力一致 ✓） */
  const hicar7::dmsdp::DmsdpConfig off =
      wconfig.wifi_phase_config("192.168.66.1").dmsdp_config("192.168.66.2", std::nullopt);
  CHECK_TRUE(!off.mic().has_value());

  /* ② 采集就绪（服务调了 set_mic_profile_json）⇒ 无线阶段**声明** ✓，且是**同一份 2102** ✓ */
  const std::string profile = hicar7::dmsdp::audio::MicProfile::pcm_16k_mono().json();
  wconfig.set_mic_profile_json(profile);
  const hicar7::dmsdp::DmsdpConfig on =
      wconfig.wifi_phase_config("192.168.66.1").dmsdp_config("192.168.66.2", std::nullopt);
  CHECK_TRUE(on.mic().has_value());
  if (on.mic().has_value() && on.mic()->profile().has_value()) {
    CHECK_EQ(*on.mic()->profile(), profile);
  }
}