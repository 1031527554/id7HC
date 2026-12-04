// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/NearbySession.kt。
//
// nearby 层的入口：车机一端（服务端）在一条控制通道上的协议状态机，以及 carInfo、deviceId。
//
// 不做任何 I/O：收到的字节用 feed 喂进来，要发出去的帧和解析出的事件都在返回值里，按顺序处理；
// 时间由调用方传入（单调时钟毫秒）。不是线程安全的，同一会话的调用要串行。
//
// 与上层的关系：本类只产出 nearby 自己的动作/事件（nearby_action.h）。上层的 ReceiverSession
// （本仓库 src/session/，未实现）负责把它们翻译成 session::SessionAction/SessionEvent 交给 I/O 执行器。
// 认证与设备会话的消息**不经过控制通道**：握手完成后手机请求新开一条 TCP/RFCOMM，nearby 把端口回过去，
// 那条连接上的裸字节直接交给上层的 auth/dmsdp（见 core/nearby/README.md「与认证、设备会话的边界」）。
#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "auth/random.h"
#include "common/bytes.h"
#include "common/identity.h"
#include "nearby/channel_management.h"
#include "nearby/data_channel.h"
#include "nearby/frame_cipher.h"
#include "nearby/frame_decoder.h"
#include "nearby/link.h"
#include "nearby/nearby_action.h"
#include "nearby/socket_messages.h"
#include "nearby/wifi.h"

namespace hicar7::nearby {

class NearbySession {
public:
  // carInfo 控制传输参数。
  static constexpr int CAR_INFO_REQUEST_TYPE = 0x40;
  static constexpr int CAR_INFO_REQUEST = 0x34;
  static constexpr int CAR_INFO_VALUE = 0;
  static constexpr int CAR_INFO_INDEX = 0xA0;
  static constexpr int CAR_INFO_LENGTH = 91;

  static constexpr int CHANNEL_USB = 6;
  static constexpr int CHANNEL_BLUETOOTH = 2;
  static constexpr int CHANNEL_WIFI = 3;

  static constexpr const char* BLUETOOTH_SERVICE_UUID = "0000FE35-0000-1000-8000-00805F9B34FB";
  static constexpr const char* DEFAULT_SUBCHANNEL_UUID = "0000FE36-0000-1000-8000-00805F9B34FB";

  static constexpr int ROLE_GROUP_OWNER = 1;
  static constexpr int ROLE_GROUP_CLIENT = 2;
  static constexpr int MAX_RFCOMM_CHANNEL = 30;

  static constexpr int BUSINESS_AUTH = 19;
  static constexpr const char* TAG_AUTH = "hicarAuth";
  static constexpr int BUSINESS_DMSDP = 20;
  static constexpr const char* TAG_DMSDP = "DMSDP";

  static constexpr std::int64_t HANDSHAKE_TIMEOUT_MILLIS = 5000;

  // bluetooth_address 为 nullptr 表示"取不到"（按 02:00:00:00:00:00 与退化规则处理）。
  // initiator 省略时按上游默认：只有 WiFi 控制通道上车机是发起方。
  NearbySession(const hicar7::common::HostIdentity& host,
                const hicar7::common::NearbyKeyMaterial& keys,
                const std::string* bluetooth_address, hicar7::auth::RandomSource& random,
                NearbyLink link = NearbyLink::USB, std::optional<bool> initiator = std::nullopt);

  // 本机 deviceId（64 位大写十六进制）。
  static std::string device_id(const hicar7::common::HostIdentity& host,
                               const std::string* bluetooth_address);

  // 91 字节 carInfo。host_ip 必须是正好 14 字符的规范 IPv4（否则抛 RangeError）。
  static Bytes car_info(const hicar7::common::HostIdentity& host, const std::string* bluetooth_address,
                        const std::string& host_ip, int port);

  // RFCOMM 子通道要监听的服务 UUID（16 字节）：请求里带了就用它，没带用默认 FE36。
  static Bytes rfcomm_service_uuid(const SocketRequested& request);

  NearbyActions start(std::int64_t now_millis);

  // 喂入从控制通道读到的字节（半帧、粘包都可以）。
  NearbyActions feed(const std::uint8_t* data, std::size_t size, std::size_t offset,
                     std::size_t length);
  NearbyActions feed(const Bytes& data) { return feed(data.data(), data.size(), 0, data.size()); }

  // 到 next_tick_at_millis 时调用；握手超时返回 HandshakeTimedOut。
  NearbyActions on_tick(std::int64_t now_millis);

  NearbyActions accept_socket(const SocketRequested& request, int port);
  NearbyActions reject_socket(const SocketRequested& request);
  NearbyActions accept_rfcomm_socket(const SocketRequested& request, int rfcomm_channel);
  NearbyActions request_auth_channel(const Bytes& tag);
  NearbyActions accept_data_channel(const DataChannelRequested& request, int frequency_mhz);
  NearbyActions reject_data_channel(const DataChannelRequested& request,
                                    DataChannelRefusal refusal);
  NearbyActions request_wifi_peer_address();
  NearbyActions send_wifi_connection_info(const WifiConnectionInfo& info);
  NearbyActions request_wifi_disconnect();

  const std::string& device_id_hex() const { return device_id_hex_; }
  NearbyLink link() const { return link_; }
  bool is_initiator() const { return initiator_; }
  bool handshake_complete() const { return handshake_complete_; }
  bool is_encrypted() const { return encrypted_; }
  bool is_closed() const { return closed_; }
  // 返回引用而不是值：调用方常写 `if (next_tick_at_millis()) *s.next_tick_at_millis()`，
  // 若按值返回，那个临时对象在同一个表达式里就析构了（悬垂解引用）。
  const std::optional<std::int64_t>& next_tick_at_millis() const { return deadline_; }

  std::string describe() const;

private:
  struct LayerItem;

  void handle_frame(const NearbyFrame& frame, NearbyActions& out);
  void handle_channel_management(const Bytes& payload, NearbyActions& out);
  void handle_socket_layer(int outer_type, const Bytes& payload, NearbyActions& out);
  void handle_wifi_link(const Bytes& payload, NearbyActions& out);
  void handle_unknown_layer(int outer_type, const Bytes& payload, NearbyActions& out);
  LayerItem parse_layer_item(int outer_type, const Tlv& t) const;
  void on_socket_request(int outer_type, const SocketRequest& request, NearbyActions& out);
  void on_socket_response(const LayerItem& item, NearbyActions& out);

  NearbyActions respond(int outer_type, int status, int port, int channel, int business_id,
                        const Bytes& tag, int protocol,
                        const std::optional<Bytes>& uuid = std::nullopt);
  NearbyActions wifi_link(NearbyLink required, const Bytes& payload);
  void send(int outer_type, const Bytes& payload, NearbyActions& out);
  Bytes next_seed();
  int next_connect_id();

  NearbyLink link_;
  bool initiator_ = false;
  std::string device_id_hex_;
  Bytes own_device_id_text_;
  Bytes own_address_text_;
  NearbyFrameCipher cipher_;
  NearbyFrameDecoder decoder_;
  hicar7::auth::RandomSource& random_;

  bool started_ = false;
  bool closed_ = false;
  bool handshake_complete_ = false;
  std::optional<std::int64_t> deadline_;
  bool encrypted_ = false;
  int seen_ = 0;
  std::optional<std::int64_t> peer_version_;
  std::optional<Bytes> peer_summary_;
  std::optional<Bytes> peer_device_id_;
  std::optional<std::string> peer_bluetooth_;
  bool sent_bluetooth_request_ = false;
  std::optional<Bytes> auth_request_tag_;
  bool auth_answered_ = false;
};

} // namespace hicar7::nearby
