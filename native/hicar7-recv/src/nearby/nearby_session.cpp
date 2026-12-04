// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/NearbySession.kt。
#include "nearby/nearby_session.h"

#include "common/byte_reader.h"
#include "common/byte_writer.h"
#include "common/error.h"
#include "nearby/car_info.h"
#include "nearby/tlv.h"

#include <string>
#include <vector>

namespace hicar7::nearby {
namespace {

using hicar7::common::ByteReader;
using hicar7::common::ByteWriter;
using hicar7::common::MalformedMessage;
using hicar7::common::RangeError;
using hicar7::common::StateError;

constexpr int SEEN_VERSION = 1;
constexpr int SEEN_SUMMARY = 2;
constexpr int SEEN_ENCRYPTION = 4;
constexpr int SEEN_ALL = SEEN_VERSION | SEEN_SUMMARY | SEEN_ENCRYPTION;

constexpr int MESSAGE_PROBE = 1;
constexpr int MESSAGE_PROBE_ACK = 2;
constexpr std::size_t UUID_BYTES = 16;

Bytes local_version_value() { return Bytes{ChannelManagement::LOCAL_VERSION}; }
Bytes encryption_on() { return Bytes{1}; }

// 车机蓝牙地址取不到时线上填的值（安卓对普通应用隐藏真实地址时给的就是它）。
Bytes unavailable_address() { return Bytes{2, 0, 0, 0, 0, 0}; }

Bytes text_bytes(const std::string& text) { return Bytes(text.begin(), text.end()); }

std::string as_text(const Bytes& raw) { return std::string(raw.begin(), raw.end()); }

// 手机没带 uuid 时用的子通道 UUID：0000FE36-0000-1000-8000-00805F9B34FB
Bytes default_subchannel_uuid() {
  return Bytes{0x00, 0x00, 0xFE, 0x36, 0x00, 0x00, 0x10, 0x00,
               0x80, 0x00, 0x00, 0x80, 0x5F, 0x9B, 0x34, 0xFB};
}

} // namespace

struct NearbySession::LayerItem {
  enum class Kind { SOCKET, SOCKET_RESPONSE, DATA_CHANNEL, RESULT, PROBE, OTHER };
  Kind kind = Kind::OTHER;
  SocketRequest socket;
  SocketResponse response;
  std::optional<Tlv> tlv;
  DataChannelMessages::Request dc_request;
  DataChannelMessages::Result dc_result;
};

NearbySession::NearbySession(const hicar7::common::HostIdentity& host,
                             const hicar7::common::NearbyKeyMaterial& keys,
                             const std::string* bluetooth_address,
                             hicar7::auth::RandomSource& random, NearbyLink link,
                             std::optional<bool> initiator)
    : link_(link),
      initiator_(initiator.has_value() ? *initiator : link == NearbyLink::WIFI),
      cipher_(keys),
      random_(random) {
  if (link_ == NearbyLink::USB && initiator_) {
    throw RangeError("有线控制通道上车机只当应答方");
  }
  if (link_ == NearbyLink::WIFI && !initiator_) {
    throw RangeError("WiFi 控制通道上车机总是发起方");
  }
  const Bytes model = host.model_id_bytes();
  const int sub = host.sub_model_id_value();
  const Bytes bt = bluetooth_address == nullptr ? unavailable_address()
                                                : hicar7::common::BluetoothAddress::parse(*bluetooth_address);
  const Bytes id = hicar7::common::DeviceId::derive(model, sub, bt);
  device_id_hex_ = hicar7::common::to_hex(id, true);
  own_device_id_text_ = text_bytes(device_id_hex_);
  own_address_text_ = text_bytes(hicar7::common::BluetoothAddress::format(bt));
}

std::string NearbySession::device_id(const hicar7::common::HostIdentity& host,
                                     const std::string* bluetooth_address) {
  const Bytes bt = bluetooth_address == nullptr
                       ? unavailable_address()
                       : hicar7::common::BluetoothAddress::parse(*bluetooth_address);
  return hicar7::common::to_hex(
      hicar7::common::DeviceId::derive(host.model_id_bytes(), host.sub_model_id_value(), bt), true);
}

Bytes NearbySession::car_info(const hicar7::common::HostIdentity& host,
                              const std::string* bluetooth_address, const std::string& host_ip,
                              int port) {
  const Bytes bt = bluetooth_address == nullptr
                       ? unavailable_address()
                       : hicar7::common::BluetoothAddress::parse(*bluetooth_address);
  const Bytes id = hicar7::common::DeviceId::derive(host.model_id_bytes(),
                                                    host.sub_model_id_value(), bt);
  return CarInfo::create(host, id, bt, host_ip, port).encode();
}

Bytes NearbySession::rfcomm_service_uuid(const SocketRequested& request) {
  if (!request.uuid) return default_subchannel_uuid();
  if (request.uuid->size() != UUID_BYTES) {
    throw RangeError("uuid 应为 " + std::to_string(UUID_BYTES) + " 字节");
  }
  return *request.uuid;
}

NearbyActions NearbySession::start(std::int64_t now_millis) {
  if (started_) throw StateError("start 只能调用一次");
  started_ = true;
  deadline_ = now_millis + HANDSHAKE_TIMEOUT_MILLIS;
  NearbyActions out;
  send(ChannelManagement::OUTER_TYPE,
       encode_tlv(ChannelManagement::TAG_CONNECT_ID,
                  ChannelManagement::connect_id_value(next_connect_id())),
       out);
  if (initiator_) {
    ByteWriter w;
    write_tlv(w, ChannelManagement::TAG_VERSION_REQUEST, local_version_value());
    write_tlv(w, ChannelManagement::TAG_SUMMARY_REQUEST, own_device_id_text_);
    write_tlv(w, ChannelManagement::TAG_ENCRYPTION_REQUEST, encryption_on());
    send(ChannelManagement::OUTER_TYPE, w.to_bytes(), out);
  }
  return out;
}

NearbyActions NearbySession::feed(const std::uint8_t* data, std::size_t size, std::size_t offset,
                                  std::size_t length) {
  if (!started_) throw StateError("先调用 start");
  if (closed_) return {};
  decoder_.feed(data, size, offset, length);
  NearbyActions out;
  while (true) {
    const std::size_t pending = decoder_.buffered();
    std::optional<NearbyFrame> frame;
    try {
      frame = decoder_.next();
    } catch (const MalformedMessage& e) {
      out.push_back(InputDiscarded{e.what(), static_cast<int>(pending)});
      break;
    }
    if (!frame) break;
    handle_frame(*frame, out);
  }
  return out;
}

NearbyActions NearbySession::on_tick(std::int64_t now_millis) {
  if (!deadline_) return {};
  if (now_millis < *deadline_) return {};
  deadline_.reset();
  closed_ = true;
  decoder_.clear();
  return NearbyActions{HandshakeTimedOut{}};
}

NearbyActions NearbySession::accept_socket(const SocketRequested& request, int port) {
  if (closed_) throw StateError("控制通道已作废");
  if (port < 1 || port > 65535) {
    throw RangeError("端口必须在 1～65535 之间，实际 " + std::to_string(port));
  }
  return respond(request.outer_type, SocketMessages::STATUS_ACCEPTED, port, request.channel,
                 request.business_id, request.raw_tag, SocketMessages::PROTOCOL_TCP);
}

NearbyActions NearbySession::reject_socket(const SocketRequested& request) {
  if (closed_) throw StateError("控制通道已作废");
  return respond(request.outer_type, SocketMessages::STATUS_REJECTED, 0, request.channel,
                 request.business_id, request.raw_tag, 0);
}

NearbyActions NearbySession::accept_rfcomm_socket(const SocketRequested& request, int rfcomm_channel) {
  if (closed_) throw StateError("控制通道已作废");
  if (link_ != NearbyLink::BLUETOOTH) {
    throw StateError("只有蓝牙控制通道上才开 RFCOMM 子通道");
  }
  if (rfcomm_channel < 1 || rfcomm_channel > MAX_RFCOMM_CHANNEL) {
    throw RangeError("RFCOMM 通道号必须在 1～" + std::to_string(MAX_RFCOMM_CHANNEL) +
                     " 之间，实际 " + std::to_string(rfcomm_channel));
  }
  return respond(request.outer_type, SocketMessages::STATUS_ACCEPTED, rfcomm_channel, request.channel,
                 request.business_id, request.raw_tag, request.protocol,
                 rfcomm_service_uuid(request));
}

NearbyActions NearbySession::request_auth_channel(const Bytes& tag) {
  if (closed_) throw StateError("控制通道已作废");
  if (!(link_ == NearbyLink::BLUETOOTH && initiator_)) {
    throw StateError("只有车机主动连上的蓝牙控制通道才请求认证子通道");
  }
  if (!handshake_complete_) throw StateError("控制通道握手还没完成");
  if (auth_request_tag_) throw StateError("认证子通道只请求一次");
  if (tag.empty()) throw RangeError("业务标签不能为空");
  auth_request_tag_ = tag;
  SocketRequest req;
  req.channel = link_channel(NearbyLink::BLUETOOTH);
  req.business_id = BUSINESS_AUTH;
  req.tag = tag;
  req.protocol = 0;
  NearbyActions out;
  send(SocketMessages::OUTER_TYPE_MESSAGE,
       encode_tlv(SocketMessages::CMD_CREATE_REQUEST, SocketMessages::encode_request(req)), out);
  return out;
}

NearbyActions NearbySession::accept_data_channel(const DataChannelRequested& request,
                                                 int frequency_mhz) {
  if (closed_) throw StateError("控制通道已作废");
  if (!WifiChannels::channel_of(frequency_mhz)) {
    throw RangeError("不是 2.4 GHz 或 5 GHz 的信道频率: " + std::to_string(frequency_mhz));
  }
  NearbyActions out;
  send(SocketMessages::OUTER_TYPE_RESOURCE,
       DataChannelMessages::accept_payload(request.data_channel, ROLE_GROUP_OWNER, frequency_mhz),
       out);
  return out;
}

NearbyActions NearbySession::reject_data_channel(const DataChannelRequested& request,
                                                 DataChannelRefusal refusal) {
  if (closed_) throw StateError("控制通道已作废");
  NearbyActions out;
  send(SocketMessages::OUTER_TYPE_RESOURCE,
       DataChannelMessages::refuse_payload(request.data_channel, refusal), out);
  return out;
}

NearbyActions NearbySession::request_wifi_peer_address() {
  return wifi_link(NearbyLink::BLUETOOTH, encode_tlv(WifiLinkMessages::TAG_GET_PEER_MAC));
}

NearbyActions NearbySession::send_wifi_connection_info(const WifiConnectionInfo& info) {
  return wifi_link(NearbyLink::BLUETOOTH,
                   encode_tlv(WifiLinkMessages::TAG_CONNECTION_INFO,
                              text_bytes(info.encode())));
}

NearbyActions NearbySession::request_wifi_disconnect() {
  return wifi_link(NearbyLink::WIFI, encode_tlv(WifiLinkMessages::TAG_DISCONNECT));
}

NearbyActions NearbySession::wifi_link(NearbyLink required, const Bytes& payload) {
  if (closed_) throw StateError("控制通道已作废");
  if (link_ != required) {
    throw StateError(std::string("这条消息只在 ") + link_name(required) + " 控制通道上发");
  }
  if (!handshake_complete_) throw StateError("控制通道握手还没完成");
  NearbyActions out;
  send(WifiLinkMessages::OUTER_TYPE, payload, out);
  return out;
}

void NearbySession::handle_frame(const NearbyFrame& frame, NearbyActions& out) {
  try {
    const Bytes payload = cipher_.open(frame);
    switch (frame.outer_type()) {
      case ChannelManagement::OUTER_TYPE:
        handle_channel_management(payload, out);
        break;
      case SocketMessages::OUTER_TYPE_MESSAGE:
      case SocketMessages::OUTER_TYPE_RESOURCE:
        handle_socket_layer(frame.outer_type(), payload, out);
        break;
      case WifiLinkMessages::OUTER_TYPE:
        if (link_ == NearbyLink::USB) {
          handle_unknown_layer(frame.outer_type(), payload, out);
        } else {
          handle_wifi_link(payload, out);
        }
        break;
      default:
        handle_unknown_layer(frame.outer_type(), payload, out);
        break;
    }
  } catch (const MalformedMessage& e) {
    // 写明是哪一层，方便看诊断日志时对上是哪条消息。
    out.push_back(InputDiscarded{"外层类型 " + std::to_string(frame.outer_type()) + "：" + e.what(),
                                 static_cast<int>(frame.payload().size())});
  }
}

void NearbySession::handle_channel_management(const Bytes& payload, NearbyActions& out) {
  const std::vector<ChannelManagement::Item> items = ChannelManagement::decode(payload);
  ByteWriter replies;
  for (const auto& item : items) {
    if (const auto* version = std::get_if<ChannelManagement::Version>(&item)) {
      peer_version_ = version->version;
      seen_ |= SEEN_VERSION;
      if (version->request) {
        write_tlv(replies, ChannelManagement::TAG_VERSION_RESPONSE, local_version_value());
      }
    } else if (const auto* summary = std::get_if<ChannelManagement::Summary>(&item)) {
      seen_ |= SEEN_SUMMARY;
      if (summary->request) {
        peer_summary_ = summary->raw;
        write_tlv(replies, ChannelManagement::TAG_SUMMARY_RESPONSE, own_device_id_text_);
      } else {
        peer_device_id_ = summary->raw;
      }
    } else if (const auto* enc = std::get_if<ChannelManagement::Encryption>(&item)) {
      encrypted_ = enc->enabled;
      seen_ |= SEEN_ENCRYPTION;
      if (enc->request) {
        write_tlv(replies, ChannelManagement::TAG_ENCRYPTION_RESPONSE,
                  Bytes{static_cast<std::uint8_t>(enc->enabled ? 1 : 0)});
      }
    } else if (const auto* bt = std::get_if<ChannelManagement::BluetoothAddress>(&item)) {
      peer_bluetooth_ = bt->text();
      out.push_back(PeerBluetoothAddress{bt->text()});
      if (bt->request) {
        write_tlv(replies, ChannelManagement::TAG_BLUETOOTH_RESPONSE, own_address_text_);
      }
    } else if (std::get_if<ChannelManagement::ConnectId>(&item)) {
      // 收到的一方不处理
    } else if (const auto* unknown = std::get_if<ChannelManagement::Unknown>(&item)) {
      out.push_back(Unhandled{ChannelManagement::OUTER_TYPE, unknown->tlv.tag(),
                              unknown->tlv.value_copy()});
    }
  }
  const bool peer_known = peer_summary_.has_value() || peer_device_id_.has_value();
  if (link_ == NearbyLink::USB && encrypted_ && peer_known && !peer_bluetooth_.has_value() &&
      !sent_bluetooth_request_) {
    sent_bluetooth_request_ = true;
    send(ChannelManagement::OUTER_TYPE,
         encode_tlv(ChannelManagement::TAG_BLUETOOTH_REQUEST, own_address_text_), out);
  }
  if (replies.size() > 0) send(ChannelManagement::OUTER_TYPE, replies.to_bytes(), out);
  if (!handshake_complete_ && seen_ == SEEN_ALL) {
    handshake_complete_ = true;
    deadline_.reset();
    HandshakeCompleted event;
    event.peer_version = peer_version_;
    if (peer_summary_) event.peer_summary = ChannelManagement::text_of(*peer_summary_);
    event.encrypted = encrypted_;
    out.push_back(event);
  }
}

NearbySession::LayerItem NearbySession::parse_layer_item(int outer_type, const Tlv& t) const {
  try {
    const bool bluetooth = link_ == NearbyLink::BLUETOOTH;
    LayerItem item;
    if (t.tag() == SocketMessages::CMD_CREATE_REQUEST) {
      item.kind = LayerItem::Kind::SOCKET;
      item.socket = SocketMessages::parse_request(t.value_copy());
      return item;
    }
    if (bluetooth && initiator_ && outer_type == SocketMessages::OUTER_TYPE_MESSAGE &&
        t.tag() == SocketMessages::CMD_CREATE_RESPONSE) {
      item.kind = LayerItem::Kind::SOCKET_RESPONSE;
      item.response = SocketMessages::parse_response(t.value_copy());
      item.tlv = t;
      return item;
    }
    if (bluetooth && outer_type == SocketMessages::OUTER_TYPE_MESSAGE && t.tag() == MESSAGE_PROBE) {
      item.kind = LayerItem::Kind::PROBE;
      return item;
    }
    if (bluetooth && outer_type == SocketMessages::OUTER_TYPE_RESOURCE &&
        t.tag() == DataChannelMessages::CMD_REQUEST) {
      item.kind = LayerItem::Kind::DATA_CHANNEL;
      item.dc_request = DataChannelMessages::parse_request(t.value_copy());
      return item;
    }
    if (bluetooth && outer_type == SocketMessages::OUTER_TYPE_RESOURCE &&
        t.tag() == DataChannelMessages::CMD_RESULT) {
      item.kind = LayerItem::Kind::RESULT;
      item.dc_result = DataChannelMessages::parse_result(t.value_copy());
      return item;
    }
    item.kind = LayerItem::Kind::OTHER;
    item.tlv = t;
    return item;
  } catch (const MalformedMessage& e) {
    throw MalformedMessage("命令 " + std::to_string(t.tag()) + "（" + std::to_string(t.length()) +
                           " 字节）：" + e.what());
  }
}

void NearbySession::handle_socket_layer(int outer_type, const Bytes& payload, NearbyActions& out) {
  std::vector<LayerItem> items;
  for (const Tlv& t : Tlv::parse_all(payload)) items.push_back(parse_layer_item(outer_type, t));
  for (const LayerItem& item : items) {
    switch (item.kind) {
      case LayerItem::Kind::SOCKET:
        on_socket_request(outer_type, item.socket, out);
        break;
      case LayerItem::Kind::SOCKET_RESPONSE:
        on_socket_response(item, out);
        break;
      case LayerItem::Kind::DATA_CHANNEL:
        out.push_back(DataChannelRequested{item.dc_request.data_channel, item.dc_request.capability});
        break;
      case LayerItem::Kind::RESULT:
        out.push_back(DataChannelResult{item.dc_result.data_channel, item.dc_result.result,
                                       item.dc_result.role, item.dc_result.frequency_mhz});
        break;
      case LayerItem::Kind::PROBE:
        send(SocketMessages::OUTER_TYPE_MESSAGE, encode_tlv(MESSAGE_PROBE_ACK), out);
        break;
      case LayerItem::Kind::OTHER:
        out.push_back(Unhandled{outer_type, item.tlv->tag(), item.tlv->value_copy()});
        break;
    }
  }
}

void NearbySession::on_socket_response(const LayerItem& item, NearbyActions& out) {
  const SocketResponse& r = item.response;
  if (!auth_request_tag_ || auth_answered_ || r.business_id != BUSINESS_AUTH ||
      r.tag != *auth_request_tag_) {
    out.push_back(Unhandled{SocketMessages::OUTER_TYPE_MESSAGE, item.tlv->tag(),
                            item.tlv->value_copy()});
    return;
  }
  auth_answered_ = true;
  if (r.status != SocketMessages::STATUS_ACCEPTED) {
    out.push_back(AuthChannelRejected{r.status});
    return;
  }
  if (r.port < 1 || r.port > MAX_RFCOMM_CHANNEL) {
    out.push_back(InputDiscarded{"认证子通道应答里的通道号 " + std::to_string(r.port) + " 不在 1～" +
                                     std::to_string(MAX_RFCOMM_CHANNEL),
                                 0});
    out.push_back(AuthChannelRejected{SocketMessages::STATUS_REJECTED});
    return;
  }
  std::optional<Bytes> uuid;
  if (r.uuid && r.uuid->size() == UUID_BYTES) uuid = *r.uuid;
  out.push_back(AuthChannelReady{r.port, uuid});
}

void NearbySession::on_socket_request(int outer_type, const SocketRequest& req, NearbyActions& out) {
  const bool bluetooth = link_ == NearbyLink::BLUETOOTH;
  const bool rfcomm = bluetooth && (req.protocol & SocketMessages::PROTOCOL_TCP) == 0;
  // 蓝牙控制通道上通道字段可能填 0，按蓝牙通道（2）处理，应答里也回 2。
  const int channel = (bluetooth && req.channel == 0) ? CHANNEL_BLUETOOTH : req.channel;
  std::optional<std::string> refusal;
  if (!handshake_complete_) {
    refusal = "控制通道握手还没完成";
  } else if (rfcomm && req.uuid && req.uuid->size() != UUID_BYTES) {
    refusal = "RFCOMM 子通道请求里的 uuid 不是 " + std::to_string(UUID_BYTES) + " 字节";
  } else if (!rfcomm && (req.protocol & SocketMessages::PROTOCOL_TCP) == 0) {
    refusal = "对端请求的协议里没有 TCP";
  }
  if (!refusal) {
    out.push_back(SocketRequested{outer_type, channel, req.business_id, req.tag, req.protocol,
                                  req.uuid, as_text(req.tag)});
    return;
  }
  for (auto& action :
       respond(outer_type, SocketMessages::STATUS_REJECTED, 0, channel, req.business_id, req.tag, 0)) {
    out.push_back(action);
  }
  out.push_back(SocketRequestRejected{channel, req.business_id, as_text(req.tag), *refusal});
}

void NearbySession::handle_wifi_link(const Bytes& payload, NearbyActions& out) {
  const std::vector<Tlv> items = Tlv::parse_all(payload);
  std::vector<std::optional<std::string>> macs;
  macs.reserve(items.size());
  for (const Tlv& t : items) {
    macs.push_back(t.tag() == WifiLinkMessages::TAG_PEER_MAC
                       ? WifiLinkMessages::parse_peer_mac(t.value_copy())
                       : std::nullopt);
  }
  for (std::size_t i = 0; i < items.size(); ++i) {
    const Tlv& t = items[i];
    if (t.tag() == WifiLinkMessages::TAG_PEER_MAC) {
      if (macs[i]) {
        out.push_back(WifiPeerAddress{*macs[i]});
      } else {
        out.push_back(WifiPeerBusy{});
      }
    } else if (t.tag() == WifiLinkMessages::TAG_DISCONNECT) {
      send(WifiLinkMessages::OUTER_TYPE, encode_tlv(WifiLinkMessages::TAG_DISCONNECT_ACK), out);
      out.push_back(WifiDisconnectRequested{});
    } else if (t.tag() == WifiLinkMessages::TAG_DISCONNECT_ACK) {
      out.push_back(WifiDisconnectAnswered{});
    } else {
      out.push_back(Unhandled{WifiLinkMessages::OUTER_TYPE, t.tag(), t.value_copy()});
    }
  }
}

void NearbySession::handle_unknown_layer(int outer_type, const Bytes& payload, NearbyActions& out) {
  try {
    const std::vector<Tlv> items = Tlv::parse_all(payload);
    if (items.empty()) {
      out.push_back(Unhandled{outer_type, std::nullopt, payload});
      return;
    }
    for (const Tlv& t : items) out.push_back(Unhandled{outer_type, t.tag(), t.value_copy()});
  } catch (const MalformedMessage&) {
    out.push_back(Unhandled{outer_type, std::nullopt, payload});
  }
}

NearbyActions NearbySession::respond(int outer_type, int status, int port, int channel,
                                     int business_id, const Bytes& tag, int protocol,
                                     const std::optional<Bytes>& uuid) {
  NearbyActions out;
  send(outer_type, SocketMessages::response_payload(status, port, channel, business_id, tag, protocol,
                                                    uuid),
       out);
  return out;
}

Bytes NearbySession::next_seed() { return random_.next(NearbyFrame::SEED_LENGTH); }

int NearbySession::next_connect_id() {
  const Bytes raw = random_.next(4);
  const std::uint32_t value = hicar7::common::ByteReader(raw).u32_be();
  const std::int64_t span = ChannelManagement::CONNECT_ID_MAX - ChannelManagement::CONNECT_ID_MIN + 1;
  return static_cast<int>(ChannelManagement::CONNECT_ID_MIN + value % span);
}

void NearbySession::send(int outer_type, const Bytes& payload, NearbyActions& out) {
  const NearbyFrame frame = encrypted_ ? cipher_.seal(outer_type, payload, next_seed())
                                       : NearbyFrame::plain(outer_type, payload);
  out.push_back(SendAction{frame.encode()});
}

std::string NearbySession::describe() const {
  return std::string("NearbySession(") + link_name(link_) +
         ", 握手完成=" + (handshake_complete_ ? "true" : "false") +
         ", 加密=" + (encrypted_ ? "true" : "false") +
         ", 已作废=" + (closed_ ? "true" : "false") + ")";
}

std::string to_string(const NearbyAction& action) {
  struct Visitor {
    std::string operator()(const SendAction& a) const {
      return "Send(" + std::to_string(a.frame.size()) + " 字节)";
    }
    std::string operator()(const HandshakeCompleted& e) const {
      return "HandshakeCompleted(对端版本=" +
             (e.peer_version ? std::to_string(*e.peer_version) : std::string("null")) +
             ", 加密=" + (e.encrypted ? "true" : "false") + ")";
    }
    std::string operator()(const HandshakeTimedOut&) const { return "HandshakeTimedOut"; }
    std::string operator()(const PeerBluetoothAddress& e) const {
      return "PeerBluetoothAddress(" + std::to_string(e.address.size()) + " 字符，内容不显示)";
    }
    std::string operator()(const SocketRequested& e) const {
      return "SocketRequested(外层类型=" + std::to_string(e.outer_type) +
             ", 通道=" + std::to_string(e.channel) + ", 业务=" + std::to_string(e.business_id) +
             ", 标签=" + e.tag + ", 协议=" + std::to_string(e.protocol) + ")";
    }
    std::string operator()(const SocketRequestRejected& e) const {
      return "SocketRequestRejected(通道=" + std::to_string(e.channel) +
             ", 业务=" + std::to_string(e.business_id) + ", 标签=" + e.tag + "：" + e.reason + ")";
    }
    std::string operator()(const DataChannelRequested& e) const {
      return "DataChannelRequested(数据通道=" + std::to_string(e.data_channel) + ", " +
             e.capability.describe() + ")";
    }
    std::string operator()(const DataChannelResult& e) const {
      return "DataChannelResult(数据通道=" + std::to_string(e.data_channel) +
             ", 结果=" + std::to_string(e.result) +
             ", 角色=" + (e.peer_role ? std::to_string(*e.peer_role) : std::string("null")) +
             ", 频率=" + (e.frequency_mhz ? std::to_string(*e.frequency_mhz) : std::string("null")) +
             ")";
    }
    std::string operator()(const WifiPeerAddress&) const { return "WifiPeerAddress(内容不显示)"; }
    std::string operator()(const WifiPeerBusy&) const { return "WifiPeerBusy"; }
    std::string operator()(const WifiDisconnectRequested&) const {
      return "WifiDisconnectRequested";
    }
    std::string operator()(const WifiDisconnectAnswered&) const { return "WifiDisconnectAnswered"; }
    std::string operator()(const Unhandled& e) const {
      return "Unhandled(外层类型=" + std::to_string(e.outer_type) +
             ", tag=" + (e.tag ? std::to_string(*e.tag) : std::string("null")) + ", " +
             std::to_string(e.value.size()) + " 字节)";
    }
    std::string operator()(const InputDiscarded& e) const {
      return "InputDiscarded(" + e.reason + "，丢弃 " + std::to_string(e.byte_count) + " 字节)";
    }
    std::string operator()(const AuthChannelReady& e) const {
      return "AuthChannelReady(通道号=" + std::to_string(e.port) + ")";
    }
    std::string operator()(const AuthChannelRejected& e) const {
      return "AuthChannelRejected(状态=" + std::to_string(e.status) + ")";
    }
  };
  return std::visit(Visitor{}, action);
}

} // namespace hicar7::nearby
