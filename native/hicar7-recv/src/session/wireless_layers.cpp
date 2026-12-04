// SPDX-License-Identifier: GPL-3.0-only
#include "session/wireless_layers.h"

#include <string>
#include <type_traits>
#include <utility>

#include "auth/accessory_authenticator.h"
#include "auth/hicar_auth_session.h"
#include "common/error.h"

namespace hicar7::session {
namespace {

// 建 socket 请求的协议能力位 bit0 = TCP；蓝牙通道上不含 TCP 的请求是要开 RFCOMM 子通道。
constexpr int kProtocolTcp = 1;

bool is_rfcomm(const nearby::SocketRequested& requested) {
  return (requested.protocol & kProtocolTcp) == 0;
}

// 认证层：把 HiCarAuthSession 适配成 AuthLayer（与有线 layers.cpp 里的做法一致）。
class ProductionAuthLayer : public AuthLayer {
public:
  ProductionAuthLayer(auth::HiCarAuthConfig config,
                      auth::AccessoryAuthenticatorFactory authenticators, auth::RandomSource& random,
                      std::vector<std::pair<std::string, std::string>> device_info)
      : session_(std::move(config), std::move(authenticators), random,
                 [info = std::move(device_info)](const auth::PhoneHandshake&) { return info; }) {}

  std::vector<auth::HiCarAuthAction> feed(const std::uint8_t* data, std::size_t offset,
                                          std::size_t length) override {
    return session_.feed(data, offset, length);
  }
  std::vector<auth::HiCarAuthAction> on_connection_closed() override {
    return session_.on_connection_closed();
  }

private:
  auth::HiCarAuthSession session_;
};

} // namespace

common::Bytes rfcomm_uuid_from_text(const std::string& text) {
  std::string hex;
  hex.reserve(text.size());
  for (char c : text) {
    if (c == '-') continue;
    hex.push_back(c);
  }
  const common::Bytes bytes = common::from_hex(hex);
  if (bytes.size() != 16) throw common::RangeError("RFCOMM UUID 必须是 16 字节：" + text);
  return bytes;
}

std::string BluetoothSocketRequest::describe() const {  return "SocketRequest(业务=" + std::to_string(business_id) + ", 标签=" + tag +
         ", RFCOMM=" + (rfcomm ? std::string("true") : std::string("false")) + ")";
}

std::string BluetoothAuthChannelReady::describe() const {
  return "AuthChannelReady(通道 " + std::to_string(port) + ")";
}

std::string BluetoothAuthChannelRejected::describe() const {
  return "AuthChannelRejected(状态 " + std::to_string(status) + ")";
}

std::string to_string(const BluetoothOutput& output) {
  return std::visit(
      [](const auto& concrete) -> std::string {
        using T = std::decay_t<decltype(concrete)>;
        if constexpr (std::is_same_v<T, BluetoothSocketRequest>) {
          return concrete.describe();
        } else if constexpr (std::is_same_v<T, BluetoothAuthChannelReady>) {
          return concrete.describe();
        } else if constexpr (std::is_same_v<T, BluetoothAuthChannelRejected>) {
          return concrete.describe();
        } else if constexpr (std::is_same_v<T, BluetoothNote>) {
          return concrete.text;
        } else if constexpr (std::is_same_v<T, BluetoothSend>) {
          return "Send(" + std::to_string(concrete.bytes.size()) + " 字节)";
        } else if constexpr (std::is_same_v<T, BtHandshakeCompleted>) {
          return std::string("HandshakeCompleted(加密=") + (concrete.encrypted ? "true" : "false") + ")";
        } else if constexpr (std::is_same_v<T, BluetoothHandshakeTimedOut>) {
          return "HandshakeTimedOut";
        } else if constexpr (std::is_same_v<T, BluetoothDataChannelRequest>) {
          return "DataChannelRequest(通道 " + std::to_string(concrete.data_channel) + ")";
        } else if constexpr (std::is_same_v<T, BluetoothDataChannelResult>) {
          return "DataChannelResult(接受=" + std::string(concrete.accepted ? "true" : "false") +
                 ", 结果 " + std::to_string(concrete.result) + ")";
        } else if constexpr (std::is_same_v<T, BluetoothPeerMac>) {
          return "PeerMac(地址不显示)";
        } else {
          return "PeerBusy";
        }
      },
      output);
}

// ── BluetoothNearbyAdapter

BluetoothOutputs BluetoothNearbyAdapter::convert(const nearby::NearbyActions& actions) {
  BluetoothOutputs out;
  out.reserve(actions.size());
  for (const nearby::NearbyAction& action : actions) {
    std::visit(
        [&out, &action](const auto& concrete) {
          using T = std::decay_t<decltype(concrete)>;
          if constexpr (std::is_same_v<T, nearby::SendAction>) {
            out.push_back(BluetoothSend{concrete.frame});
          } else if constexpr (std::is_same_v<T, nearby::HandshakeCompleted>) {
            out.push_back(BtHandshakeCompleted{concrete.encrypted});
          } else if constexpr (std::is_same_v<T, nearby::HandshakeTimedOut>) {
            out.push_back(BluetoothHandshakeTimedOut{});
          } else if constexpr (std::is_same_v<T, nearby::SocketRequested>) {
            BluetoothSocketRequest request;
            request.business_id = concrete.business_id;
            request.tag = concrete.tag;
            request.rfcomm = is_rfcomm(concrete);
            request.handle = concrete;
            out.push_back(std::move(request));
          } else if constexpr (std::is_same_v<T, nearby::DataChannelRequested>) {
            BluetoothDataChannelRequest request;
            request.data_channel = concrete.data_channel;
            request.capability = concrete.capability;
            request.handle = concrete;
            out.push_back(std::move(request));
          } else if constexpr (std::is_same_v<T, nearby::DataChannelResult>) {
            BluetoothDataChannelResult result;
            result.accepted = concrete.accepted();
            result.result = concrete.result;
            result.frequency_mhz = concrete.frequency_mhz;
            out.push_back(std::move(result));
          } else if constexpr (std::is_same_v<T, nearby::WifiPeerAddress>) {
            out.push_back(BluetoothPeerMac{concrete.address});
          } else if constexpr (std::is_same_v<T, nearby::WifiPeerBusy>) {
            out.push_back(BluetoothPeerBusy{});
          } else if constexpr (std::is_same_v<T, nearby::AuthChannelReady>) {
            BluetoothAuthChannelReady ready;
            ready.port = concrete.port;
            ready.uuid = concrete.uuid;
            out.push_back(std::move(ready));
          } else if constexpr (std::is_same_v<T, nearby::AuthChannelRejected>) {
            out.push_back(BluetoothAuthChannelRejected{concrete.status});
          } else {
            // 其余事件（自动拒绝、未处理条目、丢弃的数据等）的文本都不含设备标识。
            out.push_back(BluetoothNote{nearby::to_string(action)});
          }
        },
        action);
  }
  return out;
}

BluetoothOutputs BluetoothNearbyAdapter::start(std::int64_t now_millis) {
  return convert(session_.start(now_millis));
}

BluetoothOutputs BluetoothNearbyAdapter::feed(const std::uint8_t* data, std::size_t offset,
                                              std::size_t length) {
  // 本仓库的 feed 形如 (data, size, offset, length)：size 是缓冲区长度，window 是 (offset,length)。
  return convert(session_.feed(data, offset + length, offset, length));
}

BluetoothOutputs BluetoothNearbyAdapter::on_tick(std::int64_t now_millis) {
  return convert(session_.on_tick(now_millis));
}

BluetoothOutputs BluetoothNearbyAdapter::request_auth_channel(const common::Bytes& tag) {
  return convert(session_.request_auth_channel(tag));
}

common::Bytes BluetoothNearbyAdapter::rfcomm_uuid(const BluetoothSocketRequest& request) {
  if (!request.handle.has_value()) {
    throw common::RangeError("SocketRequest 缺少 nearby 的原始事件，拿不到服务 UUID");
  }
  return nearby::NearbySession::rfcomm_service_uuid(request.handle.value());
}

BluetoothOutputs BluetoothNearbyAdapter::accept_rfcomm(const BluetoothSocketRequest& request,
                                                       int rfcomm_channel) {
  if (!request.handle.has_value()) throw common::RangeError("SocketRequest 缺少 nearby 的原始事件");
  return convert(session_.accept_rfcomm_socket(request.handle.value(), rfcomm_channel));
}

BluetoothOutputs BluetoothNearbyAdapter::reject(const BluetoothSocketRequest& request) {
  if (!request.handle.has_value()) throw common::RangeError("SocketRequest 缺少 nearby 的原始事件");
  return convert(session_.reject_socket(request.handle.value()));
}

BluetoothOutputs BluetoothNearbyAdapter::accept_data_channel(const BluetoothDataChannelRequest& request,
                                                             int frequency_mhz) {
  if (!request.handle.has_value()) throw common::RangeError("DataChannelRequest 缺少 nearby 的原始事件");
  return convert(session_.accept_data_channel(request.handle.value(), frequency_mhz));
}

BluetoothOutputs BluetoothNearbyAdapter::reject_data_channel(const BluetoothDataChannelRequest& request,
                                                             nearby::DataChannelRefusal refusal) {
  if (!request.handle.has_value()) throw common::RangeError("DataChannelRequest 缺少 nearby 的原始事件");
  return convert(session_.reject_data_channel(request.handle.value(), refusal));
}

BluetoothOutputs BluetoothNearbyAdapter::request_peer_mac() {
  return convert(session_.request_wifi_peer_address());
}

BluetoothOutputs BluetoothNearbyAdapter::send_connection_info(
    const nearby::WifiConnectionInfo& info) {
  return convert(session_.send_wifi_connection_info(info));
}

// ── WifiPhaseLayers

WifiPhaseLayers::WifiPhaseLayers(const ReceiverConfig& config)
    : config_(&config), base_(config) {}

NearbyLayer* WifiPhaseLayers::nearby() {
  // WiFi 控制通道：车机先当一次握手发起方（NearbySession 对 WIFI 链路的默认值）。
  nearby::NearbySession session(config_->identity().host(), config_->identity().nearby_keys(),
                                config_->bluetooth_or_null(), config_->random(),
                                nearby::NearbyLink::WIFI);
  nearby_layers_.push_back(std::unique_ptr<NearbyLayer>(new NearbyAdapter(std::move(session))));
  return nearby_layers_.back().get();
}

// ── ProductionWirelessLayers

ProductionWirelessLayers::ProductionWirelessLayers(const WirelessReceiverConfig& config)
    : config_(&config) {}

BluetoothNearbyLayer& ProductionWirelessLayers::bluetooth_nearby(bool initiator) {
  nearby::NearbySession session(config_->identity().host(), config_->identity().nearby_keys(),
                                &config_->bluetooth_address(), config_->random(),
                                nearby::NearbyLink::BLUETOOTH, initiator);
  bluetooth_layers_.push_back(
      std::unique_ptr<BluetoothNearbyLayer>(new BluetoothNearbyAdapter(std::move(session))));
  return *bluetooth_layers_.back();
}

AuthLayer& ProductionWirelessLayers::auth(const std::string& pin_code) {
  auth_layers_.push_back(std::unique_ptr<AuthLayer>(new ProductionAuthLayer(
      config_->auth_config(pin_code),
      auth::KotlinAccessoryAuthenticator::factory(config_->trust_store(), config_->random()),
      config_->random(), config_->auth_device_info())));
  return *auth_layers_.back();
}

Layers& ProductionWirelessLayers::wifi_phase(const ReceiverConfig& config) {
  wifi_layers_.push_back(std::unique_ptr<Layers>(new WifiPhaseLayers(config)));
  static_cast<WifiPhaseLayers*>(wifi_layers_.back().get())->set_mic_capture(mic_capture_);
  /* 采集在 WiFi 阶段层建好之后注入 ✓（与有线同义：只有服务确认采集打开了才会走到这里 ✓） */
  return *wifi_layers_.back();
}

} // namespace hicar7::session
