// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/session/WirelessLayers.kt：无线编排器看到的各层接口。
// 和 Layers.kt 的思路一样：正式实现原样转给各层的会话对象，单元测试换成假的层。
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "auth/hicar_auth_session.h"
#include "nearby/data_channel.h"
#include "nearby/nearby_action.h"
#include "nearby/nearby_session.h"
#include "nearby/wifi.h"
#include "session/layers.h"
#include "session/wireless_config.h"
#include "session/wireless_output.h"

namespace hicar7::session {

// 蓝牙控制通道上 nearby 层的输出（nearby 的事件只能由它自己构造，这里转一层）。
struct BluetoothSend {
  common::Bytes bytes;
};
struct BtHandshakeCompleted {
  bool encrypted = false;
};
struct BluetoothHandshakeTimedOut {};
struct BluetoothSocketRequest {
  int business_id = 0;
  std::string tag;
  bool rfcomm = false; // 协议 0 的 RFCOMM 子通道请求
  std::optional<nearby::SocketRequested> handle;
  std::string describe() const;
};
struct BluetoothDataChannelRequest {
  int data_channel = 0;
  nearby::WifiCapability capability;
  std::optional<nearby::DataChannelRequested> handle;
};
struct BluetoothDataChannelResult {
  bool accepted = false;
  int result = 0;
  std::optional<int> frequency_mhz;
};
struct BluetoothPeerMac {
  std::string mac;
};
struct BluetoothPeerBusy {};
struct BluetoothAuthChannelReady {
  int port = 0;
  std::optional<common::Bytes> uuid;
  std::string describe() const;
};
struct BluetoothAuthChannelRejected {
  int status = 0;
  std::string describe() const;
};
struct BluetoothNote {
  std::string text;
};

using BluetoothOutput =
    std::variant<BluetoothSend, BtHandshakeCompleted, BluetoothHandshakeTimedOut,
                 BluetoothSocketRequest, BluetoothDataChannelRequest, BluetoothDataChannelResult,
                 BluetoothPeerMac, BluetoothPeerBusy, BluetoothAuthChannelReady,
                 BluetoothAuthChannelRejected, BluetoothNote>;
using BluetoothOutputs = std::vector<BluetoothOutput>;

std::string to_string(const BluetoothOutput& output);

// RFCOMM 服务 UUID 的两种写法互转：nearby 层用 "0000FE35-…" 文本，动作里用 16 字节原值。
common::Bytes rfcomm_uuid_from_text(const std::string& text);

// 蓝牙控制通道上的 nearby 层（next_tick_at_millis 按值返回：接口返回引用容易悬垂）。
class BluetoothNearbyLayer {
public:
  virtual ~BluetoothNearbyLayer() = default;
  virtual std::optional<std::int64_t> next_tick_at_millis() const = 0;
  virtual BluetoothOutputs start(std::int64_t now_millis) = 0;
  virtual BluetoothOutputs feed(const std::uint8_t* data, std::size_t offset, std::size_t length) = 0;
  virtual BluetoothOutputs on_tick(std::int64_t now_millis) = 0;
  // 车机主动回连：握手完成后请手机开认证子通道，tag 是业务标签（手机设备名的 UTF-8）。
  virtual BluetoothOutputs request_auth_channel(const common::Bytes& tag) = 0;
  virtual common::Bytes rfcomm_uuid(const BluetoothSocketRequest& request) = 0;
  virtual BluetoothOutputs accept_rfcomm(const BluetoothSocketRequest& request, int rfcomm_channel) = 0;
  virtual BluetoothOutputs reject(const BluetoothSocketRequest& request) = 0;
  virtual BluetoothOutputs accept_data_channel(const BluetoothDataChannelRequest& request,
                                               int frequency_mhz) = 0;
  virtual BluetoothOutputs reject_data_channel(const BluetoothDataChannelRequest& request,
                                               nearby::DataChannelRefusal refusal) = 0;
  virtual BluetoothOutputs request_peer_mac() = 0;
  virtual BluetoothOutputs send_connection_info(const nearby::WifiConnectionInfo& info) = 0;
};

// 无线编排器看到的各层。
class WirelessLayers {
public:
  virtual ~WirelessLayers() = default;
  // 蓝牙控制通道连上时创建：手机连上来的车机是应答方，车机主动回连时 initiator 为 true。
  virtual BluetoothNearbyLayer& bluetooth_nearby(bool initiator) = 0;
  // 手机连上认证子通道时创建；pin_code 是二维码和屏幕上的连接码。
  virtual AuthLayer& auth(const std::string& pin_code) = 0;
  // WiFi 阶段内嵌的有线编排器用的各层；config 是按车机 WiFi 地址建的配置。
  virtual Layers& wifi_phase(const ReceiverConfig& config) = 0;
};

// ── 正式实现

// 把蓝牙控制通道上 nearby 层的动作和事件转成 BluetoothOutput，反向也转回去。
class BluetoothNearbyAdapter : public BluetoothNearbyLayer {
public:
  explicit BluetoothNearbyAdapter(nearby::NearbySession session) : session_(std::move(session)) {}

  std::optional<std::int64_t> next_tick_at_millis() const override {
    return session_.next_tick_at_millis();
  }
  BluetoothOutputs start(std::int64_t now_millis) override;
  BluetoothOutputs feed(const std::uint8_t* data, std::size_t offset, std::size_t length) override;
  BluetoothOutputs on_tick(std::int64_t now_millis) override;
  BluetoothOutputs request_auth_channel(const common::Bytes& tag) override;
  common::Bytes rfcomm_uuid(const BluetoothSocketRequest& request) override;
  BluetoothOutputs accept_rfcomm(const BluetoothSocketRequest& request, int rfcomm_channel) override;
  BluetoothOutputs reject(const BluetoothSocketRequest& request) override;
  BluetoothOutputs accept_data_channel(const BluetoothDataChannelRequest& request,
                                       int frequency_mhz) override;
  BluetoothOutputs reject_data_channel(const BluetoothDataChannelRequest& request,
                                       nearby::DataChannelRefusal refusal) override;
  BluetoothOutputs request_peer_mac() override;
  BluetoothOutputs send_connection_info(const nearby::WifiConnectionInfo& info) override;

private:
  static BluetoothOutputs convert(const nearby::NearbyActions& actions);

  nearby::NearbySession session_;
};

// WiFi 阶段：nearby 换成 WiFi 控制通道（车机先当一次握手发起方、不报 TLV7），其余各层与有线相同。
class WifiPhaseLayers : public Layers {
public:
  explicit WifiPhaseLayers(const ReceiverConfig& config);

  NearbyLayer* nearby() override;
  AuthLayer* auth() override { return base_.auth(); }
  // 采集转发给内嵌的有线那套 ✓（`Layers` 基类没有这个口子 ⇒ 不写 override ✓，它只是本类的方法 ✓）
  void set_mic_capture(hicar7::media::AlsaAudioCapture* capture) {
    base_.set_mic_capture(capture);
  }

  DmsdpLayer* dmsdp(const common::Bytes& session_key, const std::string& phone_ip,
                    const std::optional<std::string>& phone_version) override {
    return base_.dmsdp(session_key, phone_ip, phone_version);
  }
  HiSightLayer* hisight(const common::Bytes& session_key, VideoSink& sink) override {
    return base_.hisight(session_key, sink);
  }

private:
  const ReceiverConfig* config_;
  ProductionLayers base_;
  std::vector<std::unique_ptr<NearbyLayer>> nearby_layers_;
};

// 正式无线各层：蓝牙 nearby、认证各用真的会话对象，WiFi 阶段用 WifiPhaseLayers。
class ProductionWirelessLayers : public WirelessLayers {
public:
  explicit ProductionWirelessLayers(const WirelessReceiverConfig& config);

  /** 采集实现（与有线同一套 ✓）：记下来，建 WiFi 阶段层时注入 ✓ */
  void set_mic_capture(hicar7::media::AlsaAudioCapture* capture) {
    mic_capture_ = capture;
  }

  BluetoothNearbyLayer& bluetooth_nearby(bool initiator) override;
  AuthLayer& auth(const std::string& pin_code) override;
  Layers& wifi_phase(const ReceiverConfig& config) override;

private:
  const WirelessReceiverConfig* config_;
  std::vector<std::unique_ptr<BluetoothNearbyLayer>> bluetooth_layers_;
  std::vector<std::unique_ptr<AuthLayer>> auth_layers_;
  std::vector<std::unique_ptr<Layers>> wifi_layers_;
  hicar7::media::AlsaAudioCapture* mic_capture_ = nullptr;
};

} // namespace hicar7::session
