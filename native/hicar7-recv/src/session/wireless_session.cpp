// SPDX-License-Identifier: GPL-3.0-only
#include "session/wireless_session.h"

#include <algorithm>
#include <string>
#include <type_traits>
#include <utility>

#include "common/error.h"

namespace hicar7::session {
namespace {

using common::Bytes;
using common::MalformedMessage;
using common::RangeError;
using common::StateError;

// 手机在这么短的时间里就拒绝开认证子通道，算「当场拒绝」（没弹框）。
// 手机开着热点、弹框问用户时约 10 秒后才回拒绝；不认这辆车时不到 1 秒（实车 2026-11）。
constexpr std::int64_t kQuickDeclineMillis = 3000;

std::string exception_text(const std::exception& e) { return std::string(e.what()); }

SessionEvent make_session_event(SessionEventKind kind) {
  SessionEvent event;
  event.kind = kind;
  return event;
}

// 枚举名（与上游 `refusal.name` 一致，只用于诊断文本）。
const char* refusal_name(nearby::DataChannelRefusal refusal) {
  return refusal == nearby::DataChannelRefusal::BUSY ? "BUSY" : "NO_CHANNEL";
}

} // namespace

WirelessReceiverSession::WirelessReceiverSession(const WirelessReceiverConfig& config,
                                                 VideoSink& video_sink, WirelessLayers& layers)
    : config_(&config), layers_(&layers), video_sink_(&video_sink),
      pin_code_(config.pin().has_value() ? config.pin().value()
                                         : auth::PinCodes::random(config.random())) {}

WirelessReceiverSession::WirelessReceiverSession(const WirelessReceiverConfig& config,
                                                 VideoSink& video_sink)
    : config_(&config), owned_layers_(new ProductionWirelessLayers(config)),
      video_sink_(&video_sink),
      pin_code_(config.pin().has_value() ? config.pin().value()
                                         : auth::PinCodes::random(config.random())) {
  layers_ = owned_layers_.get();
}

WirelessReceiverSession::~WirelessReceiverSession() = default;

template <typename Fn>
WirelessOutputs WirelessReceiverSession::session(std::int64_t now_millis, Fn block) {
  if (ended_) return {};
  Out out;
  try {
    block(out);
  } catch (const MalformedMessage& e) {
    finish(WirelessEndReason::failed(active_step_, "数据格式不对：" + exception_text(e)), now_millis,
           out);
  } catch (const std::exception& e) {
    // 上游用反射取异常类名（describe)；C++ 这里退化为 what()，语义一致：都只写诊断，不含密钥。
    finish(WirelessEndReason::internal_error(std::string(wireless_step_label(active_step_)) + "：" +
                                             exception_text(e)),
           now_millis, out);
  }
  return std::move(out.list);
}

std::optional<std::int64_t> WirelessReceiverSession::next_tick_at_millis() const {
  if (ended_) return std::nullopt;
  std::optional<std::int64_t> next;
  const auto consider = [&next](const std::optional<std::int64_t>& candidate) {
    if (!candidate.has_value()) return;
    if (!next.has_value() || candidate.value() < next.value()) next = candidate;
  };
  if (nearby_ != nullptr && control_ != nullptr && control_->state == State::OPEN) {
    consider(nearby_->next_tick_at_millis());
  }
  consider(reconnect_deadline_);
  consider(auth_accept_deadline_);
  consider(auth_deadline_);
  consider(network_deadline_);
  consider(join_deadline_);
  if (wired_ != nullptr) consider(wired_->next_tick_at_millis());
  return next;
}

std::int64_t WirelessReceiverSession::video_frames() const {
  return wired_ != nullptr ? wired_->video_frames() : 0;
}

// ── 开始（三种入口二/三选一）

WirelessOutputs WirelessReceiverSession::start(std::int64_t now_millis) {
  if (started_) throw StateError("start 只能调用一次");
  started_ = true;
  return session(now_millis, [&](Out& out) {
    Endpoint& listener = listen_rfcomm(WirelessChannel::BLUETOOTH_CONTROL,
                                       rfcomm_uuid_from_text(nearby::NearbySession::BLUETOOTH_SERVICE_UUID), false, out);
    control_listener_ = &listener;
    control_ = find(listener.accept_id);
  });
}

WirelessOutputs WirelessReceiverSession::start_reconnect(const std::string& phone_address,
                                                         const std::string& phone_name,
                                                         std::int64_t now_millis) {
  if (started_) throw StateError("start 只能调用一次");
  if (phone_name.empty()) throw RangeError("手机名不能为空");
  const Bytes parsed = common::BluetoothAddress::parse(phone_address);
  const std::string address = common::BluetoothAddress::format(parsed);
  started_ = true;
  ReconnectTarget target;
  target.address = address;
  target.tag = Bytes(phone_name.begin(), phone_name.end());
  reconnect_ = target;
  return session(now_millis, [&](Out& out) {
    Endpoint& endpoint = new_endpoint(WirelessChannel::BLUETOOTH_CONTROL, false);
    control_ = &endpoint;
    ConnectRfcomm connect;
    connect.id = endpoint.id;
    connect.channel = WirelessChannel::BLUETOOTH_CONTROL;
    connect.address = address;
    connect.uuid = rfcomm_uuid_from_text(nearby::NearbySession::BLUETOOTH_SERVICE_UUID);
    connect.rfcomm_channel = std::nullopt;
    out.add(connect);
  });
}

WirelessOutputs WirelessReceiverSession::start_with_dial(const std::string& phone_address,
                                                         const std::string& phone_name,
                                                         std::int64_t now_millis) {
  if (started_) throw StateError("start 只能调用一次");
  if (phone_name.empty()) throw RangeError("手机名不能为空");
  const Bytes parsed = common::BluetoothAddress::parse(phone_address);
  const std::string address = common::BluetoothAddress::format(parsed);
  started_ = true;
  ReconnectTarget target;
  target.address = address;
  target.tag = Bytes(phone_name.begin(), phone_name.end());
  pending_dial_ = target;
  return session(now_millis, [&](Out& out) {
    Endpoint& listener = listen_rfcomm(WirelessChannel::BLUETOOTH_CONTROL,
                                       rfcomm_uuid_from_text(nearby::NearbySession::BLUETOOTH_SERVICE_UUID), false, out);
    control_listener_ = &listener;
    control_ = find(listener.accept_id);
    Endpoint& dial = new_endpoint(WirelessChannel::BLUETOOTH_CONTROL, false);
    dial_endpoint_ = &dial;
    ConnectRfcomm connect;
    connect.id = dial.id;
    connect.channel = WirelessChannel::BLUETOOTH_CONTROL;
    connect.address = address;
    connect.uuid = rfcomm_uuid_from_text(nearby::NearbySession::BLUETOOTH_SERVICE_UUID);
    connect.rfcomm_channel = std::nullopt;
    out.add(connect);
  });
}

// ── 平台交回的结果

WirelessOutputs WirelessReceiverSession::on_listening(int id, int port, std::int64_t now_millis) {
  return session(now_millis, [&](Out& out) {
    Endpoint* endpoint = find(id);
    if (endpoint == nullptr) {
      route_wired(now_millis, out, [&](ReceiverSession& wired) { return wired.on_listening(id, port, now_millis); });
      return;
    }
    if (!endpoint->listener || endpoint->state != State::OPENING) return;
    endpoint->state = State::OPEN;
    endpoint->port = port;
    if (endpoint == control_listener_) {
      PairingReady ready;
      ready.qr_code = config_->qr_code(pin_code_);
      ready.pin_code = pin_code_;
      out.add(ready);
    } else if (endpoint == auth_listener_) {
      on_auth_listening(port, now_millis, out);
    }
  });
}

WirelessOutputs WirelessReceiverSession::on_accepted(int id, const std::string& remote,
                                                     std::int64_t now_millis) {
  return session(now_millis, [&](Out& out) {
    Endpoint* endpoint = find(id);
    if (endpoint == nullptr) {
      route_wired(now_millis, out,
                  [&](ReceiverSession& wired) { return wired.on_accepted(id, remote, now_millis); });
      return;
    }
    if (endpoint->listener || endpoint->state != State::OPENING) return;
    endpoint->state = State::OPEN;
    if (endpoint == control_) {
      if (dial_endpoint_ != nullptr) {
        // 手机先连上来了：停掉车机这边还在拨的那条，之后按手机连上来的流程走。
        close(dial_endpoint_, out);
        diag(SessionLayer::SESSION, "手机先连上来了，停掉车机拨手机", out);
      }
      dial_endpoint_ = nullptr;
      pending_dial_.reset();
      out.add(PhoneBluetoothConnected{remote});
      // 控制通道的监听先不关：它一关，它占的 RFCOMM 通道号就空出来，接着开的认证子通道监听会分到同一个号。
      nearby_ = &layers_->bluetooth_nearby(false);
      handle_bluetooth(call(WirelessStep::BLUETOOTH, [&] { return nearby_->start(now_millis); }),
                       now_millis, out);
    } else if (endpoint == auth_conn_) {
      // 手机连上认证子通道后，关掉它的监听，也关掉一直留着的控制通道监听（同时撤掉服务记录）。
      close(auth_listener_, out);
      close(control_listener_, out);
      auth_accept_deadline_.reset();
      auth_deadline_ = now_millis + config_->timeouts().auth_millis;
      auth_ = &layers_->auth(pin_code_);
    }
  });
}

WirelessOutputs WirelessReceiverSession::on_connected(int id, std::int64_t now_millis) {
  return session(now_millis, [&](Out& out) {
    Endpoint* endpoint = find(id);
    if (endpoint == nullptr) {
      route_wired(now_millis, out, [&](ReceiverSession& wired) { return wired.on_connected(id, now_millis); });
      return;
    }
    if (endpoint == dial_endpoint_) {
      on_dial_connected(*endpoint, now_millis, out);
      return;
    }
    if (!reconnect_.has_value() || endpoint->listener || endpoint->state != State::OPENING) return;
    endpoint->state = State::OPEN;
    if (endpoint == control_) {
      out.add(PhoneBluetoothConnected{reconnect_->address});
      nearby_ = &layers_->bluetooth_nearby(true);
      handle_bluetooth(call(WirelessStep::BLUETOOTH, [&] { return nearby_->start(now_millis); }),
                       now_millis, out);
    } else if (endpoint == auth_conn_) {
      // 手机在认证子通道上先发认证握手，车机只应答。
      auth_accept_deadline_.reset();
      auth_deadline_ = now_millis + config_->timeouts().auth_millis;
      auth_ = &layers_->auth(pin_code_);
    }
  });
}

WirelessOutputs WirelessReceiverSession::on_data(int id, const std::uint8_t* data, std::size_t offset,
                                                 std::size_t length, std::int64_t now_millis) {
  return session(now_millis, [&](Out& out) {
    Endpoint* endpoint = find(id);
    if (endpoint == nullptr) {
      route_wired(now_millis, out, [&](ReceiverSession& wired) {
        return wired.on_data(id, data, offset, length, now_millis);
      });
      return;
    }
    if (endpoint->listener || endpoint->state != State::OPEN) return;
    if (endpoint == control_) {
      if (nearby_ == nullptr) throw StateError("控制通道连上之后 nearby 层必须已经建好");
      handle_bluetooth(call(WirelessStep::BLUETOOTH, [&] { return nearby_->feed(data, offset, length); }),
                       now_millis, out);
    } else if (endpoint == auth_conn_) {
      if (auth_ == nullptr) throw StateError("认证子通道连上之后认证层必须已经建好");
      handle_auth(call(WirelessStep::AUTH, [&] { return auth_->feed(data, offset, length); }),
                  now_millis, out);
    }
  });
}

WirelessOutputs WirelessReceiverSession::on_datagram(int id, const std::uint8_t* data,
                                                     std::size_t offset, std::size_t length,
                                                     std::int64_t now_millis) {
  return session(now_millis, [&](Out& out) {
    route_wired(now_millis, out, [&](ReceiverSession& wired) {
      return wired.on_datagram(id, data, offset, length, now_millis);
    });
  });
}

WirelessOutputs WirelessReceiverSession::on_closed(int id, std::int64_t now_millis) {
  return session(now_millis, [&](Out& out) {
    Endpoint* endpoint = find(id);
    if (endpoint == nullptr) {
      // StartWifiNetwork 的 id 表示网络没了（不在 endpoints_ 里，但会是 network_）。
      if (network_ != nullptr && network_->id == id) {
        close(network_, out);
        finish(WirelessEndReason::failed(WirelessStep::WIFI_NETWORK, "车机的 WiFi 网络没了"),
               now_millis, out);
        return;
      }
      route_wired(now_millis, out, [&](ReceiverSession& wired) { return wired.on_closed(id, now_millis); });
      return;
    }
    if (endpoint->listener || endpoint->state != State::OPEN) return;
    if (endpoint == control_) {
      close(endpoint, out);
      if (phone_on_wifi_) {
        diag(SessionLayer::SESSION, "蓝牙控制通道被手机关闭（WiFi 已接上，会话继续）", out);
      } else if (reconnect_.has_value() && !auth_succeeded_) {
        finish(WirelessEndReason::reconnect_failed(awaiting_phone_ ? "手机上没确认（关了连接）"
                                                                  : "手机关了蓝牙控制通道"),
               now_millis, out);
      } else {
        finish(WirelessEndReason::failed(WirelessStep::BLUETOOTH,
                                         "WiFi 数据通道接上之前手机关闭了蓝牙控制通道"),
               now_millis, out);
      }
    } else if (endpoint == auth_conn_) {
      close(endpoint, out);
      if (auth_succeeded_) {
        diag(SessionLayer::SESSION, "认证子通道被手机关闭（认证已完成）", out);
      } else if (auth_ != nullptr) {
        handle_auth(call(WirelessStep::AUTH, [&] { return auth_->on_connection_closed(); }), now_millis,
                    out);
      }
    } else if (endpoint == network_) {
      close(endpoint, out);
      finish(WirelessEndReason::failed(WirelessStep::WIFI_NETWORK, "车机的 WiFi 网络没了"), now_millis,
             out);
    }
  });
}

WirelessOutputs WirelessReceiverSession::on_io_error(int id, const std::string& message,
                                                     std::int64_t now_millis) {
  return session(now_millis, [&](Out& out) {
    Endpoint* endpoint = find(id);
    if (endpoint == nullptr) {
      if (network_ != nullptr && network_->id == id) {
        finish(WirelessEndReason::failed(WirelessStep::WIFI_NETWORK, "建网失败：" + message), now_millis,
               out);
        return;
      }
      route_wired(now_millis, out, [&](ReceiverSession& wired) {
        return wired.on_io_error(id, message, now_millis);
      });
      return;
    }
    if (endpoint->state == State::CLOSED) return;
    const bool settled = (endpoint == control_ && phone_on_wifi_) ||
                         (endpoint == auth_conn_ && auth_succeeded_);
    if (endpoint == dial_endpoint_) {
      // 扫码等待时顺带拨的那条没拨通：不影响扫码，接着等。
      close(endpoint, out);
      dial_endpoint_ = nullptr;
      pending_dial_.reset();
      diag(SessionLayer::SESSION, "车机拨手机没拨通，接着等扫码（" + message + "）", out);
    } else if (settled) {
      // 手机关蓝牙连接时，系统常报成读出错而不是读到结尾：用完了的连接出错当作被关闭。
      close(endpoint, out);
      diag(SessionLayer::SESSION,
           std::string(wireless_channel_label(endpoint->channel)) + "出错，已经用不到了，会话继续（" +
               message + "）",
           out);
    } else if (endpoint == control_ && reconnect_.has_value() && !auth_succeeded_) {
      const std::string what = endpoint->state == State::OPENING ? "连不上手机" : "蓝牙控制通道出错";
      finish(WirelessEndReason::reconnect_failed(what + "：" + message), now_millis, out);
    } else if (endpoint == network_) {
      const std::string what = endpoint->state == State::OPENING ? "建网失败" : "网络出错";
      finish(WirelessEndReason::failed(WirelessStep::WIFI_NETWORK, what + "：" + message), now_millis,
             out);
    } else if (endpoint->channel == WirelessChannel::BLUETOOTH_AUTH) {
      finish(WirelessEndReason::failed(WirelessStep::AUTH,
                                       std::string(wireless_channel_label(endpoint->channel)) + "出错：" +
                                           message),
             now_millis, out);
    } else {
      finish(WirelessEndReason::failed(WirelessStep::BLUETOOTH,
                                       std::string(wireless_channel_label(endpoint->channel)) + "出错：" +
                                           message),
             now_millis, out);
    }
  });
}

WirelessOutputs WirelessReceiverSession::on_wifi_network_ready(int id, const WifiNetwork& network,
                                                               std::int64_t now_millis) {
  return session(now_millis, [&](Out& out) {
    Endpoint* endpoint = find(id);
    if (endpoint == nullptr || endpoint != network_ || endpoint->state != State::OPENING) return;
    endpoint->state = State::OPEN;
    network_deadline_.reset();
    const std::optional<std::string> problem = check_network(network);
    if (problem.has_value()) {
      finish(WirelessEndReason::failed(WirelessStep::WIFI_NETWORK, "网络信息不合法：" + problem.value()),
             now_millis, out);
      return;
    }
    network_info_ = network;
    out.add(WifiNetworkReady{network.frequency_mhz});
    if (pending_data_channel_.has_value()) {
      BluetoothDataChannelRequest request = pending_data_channel_.value();
      pending_data_channel_.reset();
      answer_with_hotspot(request, now_millis, out);
    }
  });
}

WirelessOutputs WirelessReceiverSession::on_tick(std::int64_t now_millis) {
  return session(now_millis, [&](Out& out) {
    if (nearby_ != nullptr && control_ != nullptr && control_->state == State::OPEN) {
      handle_bluetooth(call(WirelessStep::BLUETOOTH, [&] { return nearby_->on_tick(now_millis); }),
                       now_millis, out);
    }
    if (due(reconnect_deadline_, now_millis)) {
      finish(WirelessEndReason::reconnect_failed(awaiting_phone_ ? "手机上一直没确认" : "手机一直没回应"),
             now_millis, out);
    }
    if (due(auth_accept_deadline_, now_millis)) {
      const std::string detail =
          auth_listener_ == nullptr
              ? "车机 " + std::to_string(config_->timeouts().reconnect_auth_connect_millis) +
                    " 毫秒内没连上手机的认证子通道"
              : "手机 " + std::to_string(config_->timeouts().auth_channel_accept_millis) +
                    " 毫秒内没连上认证子通道";
      close(auth_listener_, out);
      finish(WirelessEndReason::failed(WirelessStep::AUTH, detail), now_millis, out);
    }
    if (due(auth_deadline_, now_millis)) {
      finish(WirelessEndReason::failed(WirelessStep::AUTH, "认证超时"), now_millis, out);
    }
    if (due(network_deadline_, now_millis)) {
      finish(WirelessEndReason::failed(WirelessStep::WIFI_NETWORK, "建网超时"), now_millis, out);
    }
    if (due(join_deadline_, now_millis)) {
      finish(WirelessEndReason::failed(WirelessStep::PHONE_JOIN, "手机没在时限内连上车机 WiFi 上的端口"),
             now_millis, out);
    }
    if (!ended_) {
      route_wired(now_millis, out, [&](ReceiverSession& wired) { return wired.on_tick(now_millis); });
    }
  });
}

WirelessOutputs WirelessReceiverSession::stop(std::int64_t now_millis) {
  return session(now_millis, [&](Out& out) { finish(WirelessEndReason::local_stop(), now_millis, out); });
}

WirelessOutputs WirelessReceiverSession::send_input(const HiSightInput& input) {
  if (ended_ || wired_ == nullptr) return {};
  WirelessOutputs out;
  for (const SessionOutput& output : wired_->send_input(input)) out.push_back(output);
  return out;
}

// ── 蓝牙控制通道

void WirelessReceiverSession::handle_bluetooth(const BluetoothOutputs& outputs, std::int64_t now_millis,
                                               Out& out) {
  for (const BluetoothOutput& output : outputs) {
    if (ended_) return;
    std::visit(
        [&](const auto& concrete) {
          using T = std::decay_t<decltype(concrete)>;
          if constexpr (std::is_same_v<T, BluetoothSend>) {
            write(control_, concrete.bytes, out);
          } else if constexpr (std::is_same_v<T, BtHandshakeCompleted>) {
            // 交给界面的是无线事件（不是蓝牙层的输出）：BluetoothHandshakeCompleted。
            out.add(BluetoothHandshakeCompleted{concrete.encrypted});
            if (reconnect_.has_value()) request_auth_channel(now_millis, out);
          } else if constexpr (std::is_same_v<T, BluetoothHandshakeTimedOut>) {
            finish(WirelessEndReason::failed(
                       WirelessStep::BLUETOOTH,
                       "连上后 " + std::to_string(nearby::NearbySession::HANDSHAKE_TIMEOUT_MILLIS / 1000) +
                           " 秒内握手没完成"),
                   now_millis, out);
          } else if constexpr (std::is_same_v<T, BluetoothSocketRequest>) {
            on_socket_request(concrete, now_millis, out);
          } else if constexpr (std::is_same_v<T, BluetoothDataChannelRequest>) {
            on_data_channel_request(concrete, now_millis, out);
          } else if constexpr (std::is_same_v<T, BluetoothDataChannelResult>) {
            on_data_channel_result(concrete, now_millis, out);
          } else if constexpr (std::is_same_v<T, BluetoothPeerMac>) {
            on_peer_mac(concrete.mac, now_millis, out);
          } else if constexpr (std::is_same_v<T, BluetoothAuthChannelReady>) {
            on_auth_channel_ready(concrete, now_millis, out);
          } else if constexpr (std::is_same_v<T, BluetoothAuthChannelRejected>) {
            on_reconnect_declined(concrete.status, now_millis, out);
          } else if constexpr (std::is_same_v<T, BluetoothPeerBusy>) {
            finish(WirelessEndReason::failed(WirelessStep::PHONE_JOIN, "手机回了忙"), now_millis, out);
          } else if constexpr (std::is_same_v<T, BluetoothNote>) {
            diag(SessionLayer::NEARBY, concrete.text, out);
          }
        },
        output);
  }
}

void WirelessReceiverSession::on_socket_request(const BluetoothSocketRequest& request,
                                                std::int64_t now_millis, Out& out) {
  if (request.business_id != nearby::NearbySession::BUSINESS_AUTH || !request.rfcomm) {
    reject_subchannel(request, "蓝牙控制通道上只开认证子通道", now_millis, out);
    return;
  }
  if (reconnect_.has_value()) {
    // 主动回连时手机自己来请求（例如手机上确认之后）：车机还没按手机给的通道号去连，就照手机连上来时的做法接受。
    if (auth_conn_ != nullptr && auth_listener_ == nullptr) {
      reject_subchannel(request, "车机已经在按手机给的通道号连认证子通道", now_millis, out);
      return;
    }
    reconnect_deadline_.reset();
  }
  Endpoint* listener = auth_listener_;
  if (listener == nullptr) {
    pending_auth_requests_.push_back(request);
    if (nearby_ == nullptr) throw StateError("还没有蓝牙 nearby 层");
    const Bytes uuid = nearby_->rfcomm_uuid(request);
    Endpoint& opened = listen_rfcomm(WirelessChannel::BLUETOOTH_AUTH, uuid, true, out);
    auth_listener_ = &opened;
    auth_conn_ = find(opened.accept_id);
  } else if (listener->state == State::OPENING) {
    pending_auth_requests_.push_back(request);
  } else if (listener->state == State::OPEN) {
    answer_subchannel(request, listener->port, now_millis, out);
  } else {
    reject_subchannel(request, "认证子通道已经连上", now_millis, out);
  }
}

void WirelessReceiverSession::on_auth_listening(int port, std::int64_t now_millis, Out& out) {
  std::vector<BluetoothSocketRequest> waiting;
  waiting.swap(pending_auth_requests_);
  if (port < 1 || port > nearby::NearbySession::MAX_RFCOMM_CHANNEL) {
    // 通道号回不给手机，手机就连不上认证子通道：拒绝后结束。
    for (const BluetoothSocketRequest& request : waiting) {
      reject_subchannel(request, "拿不到 RFCOMM 通道号", now_millis, out);
    }
    finish(WirelessEndReason::failed(WirelessStep::AUTH, "认证子通道拿不到 RFCOMM 通道号"), now_millis,
           out);
    return;
  }
  auth_accept_deadline_ = now_millis + config_->timeouts().auth_channel_accept_millis;
  for (const BluetoothSocketRequest& request : waiting) {
    if (ended_) return;
    answer_subchannel(request, port, now_millis, out);
  }
}

void WirelessReceiverSession::answer_subchannel(const BluetoothSocketRequest& request, int channel,
                                                std::int64_t now_millis, Out& out) {
  if (nearby_ == nullptr) throw StateError("还没有蓝牙 nearby 层");
  handle_bluetooth(call(WirelessStep::BLUETOOTH,
                        [&] { return nearby_->accept_rfcomm(request, channel); }),
                   now_millis, out);
}

void WirelessReceiverSession::reject_subchannel(const BluetoothSocketRequest& request,
                                                const std::string& why, std::int64_t now_millis,
                                                Out& out) {
  diag(SessionLayer::SESSION, "拒绝子通道请求（" + request.describe() + "）：" + why, out);
  if (nearby_ == nullptr) throw StateError("还没有蓝牙 nearby 层");
  handle_bluetooth(call(WirelessStep::BLUETOOTH, [&] { return nearby_->reject(request); }), now_millis,
                   out);
}

// ── 车机主动回连

void WirelessReceiverSession::on_dial_connected(Endpoint& endpoint, std::int64_t now_millis, Out& out) {
  if (!pending_dial_.has_value()) throw StateError("拨号状态丢了");
  const ReconnectTarget target = pending_dial_.value();
  dial_endpoint_ = nullptr;
  pending_dial_.reset();
  if (endpoint.state != State::OPENING) return;
  close(control_, out);
  close(control_listener_, out);
  control_listener_ = nullptr;
  reconnect_ = target;
  endpoint.state = State::OPEN;
  control_ = &endpoint;
  diag(SessionLayer::SESSION, "车机拨通了手机，不再等扫码，按车机主动回连继续", out);
  out.add(PhoneBluetoothConnected{target.address});
  nearby_ = &layers_->bluetooth_nearby(true);
  handle_bluetooth(call(WirelessStep::BLUETOOTH, [&] { return nearby_->start(now_millis); }),
                   now_millis, out);
}

void WirelessReceiverSession::request_auth_channel(std::int64_t now_millis, Out& out) {
  if (!reconnect_.has_value()) throw StateError("没有回连目标");
  if (nearby_ == nullptr) throw StateError("还没有蓝牙 nearby 层");
  reconnect_deadline_ = now_millis + config_->timeouts().reconnect_answer_millis;
  auth_requested_at_ = now_millis;
  handle_bluetooth(
      call(WirelessStep::BLUETOOTH, [&] { return nearby_->request_auth_channel(reconnect_->tag); }),
      now_millis, out);
}

void WirelessReceiverSession::on_auth_channel_ready(const BluetoothAuthChannelReady& ready,
                                                    std::int64_t now_millis, Out& out) {
  if (!reconnect_.has_value() || auth_conn_ != nullptr) {
    diag(SessionLayer::SESSION, "认证子通道已经有了，不理手机的应答（" + ready.describe() + "）", out);
    return;
  }
  reconnect_deadline_.reset();
  Endpoint& endpoint = new_endpoint(WirelessChannel::BLUETOOTH_AUTH, false);
  auth_conn_ = &endpoint;
  auth_accept_deadline_ = now_millis + config_->timeouts().reconnect_auth_connect_millis;
  ConnectRfcomm connect;
  connect.id = endpoint.id;
  connect.channel = WirelessChannel::BLUETOOTH_AUTH;
  connect.address = reconnect_->address;
  connect.uuid = ready.uuid.has_value() ? ready.uuid.value()
                                        : rfcomm_uuid_from_text(nearby::NearbySession::DEFAULT_SUBCHANNEL_UUID);
  connect.rfcomm_channel = ready.port;
  out.add(connect);
}

void WirelessReceiverSession::on_reconnect_declined(int status, std::int64_t now_millis, Out& out) {
  if (!reconnect_.has_value() || auth_conn_ != nullptr) {
    diag(SessionLayer::SESSION, "认证子通道已经有了，不理手机的拒绝（状态 " + std::to_string(status) + "）",
         out);
    return;
  }
  if (now_millis - auth_requested_at_ < kQuickDeclineMillis) {
    finish(WirelessEndReason::reconnect_failed(
               "手机当场拒绝了（状态 " + std::to_string(status) + "，多半是手机上删了这辆车）",
               /*needs_pairing=*/true),
           now_millis, out);
    return;
  }
  awaiting_phone_ = true;
  reconnect_deadline_ = now_millis + config_->timeouts().reconnect_confirm_millis;
  out.add(ReconnectAwaitingPhone{status});
}

// ── 认证

void WirelessReceiverSession::handle_auth(const std::vector<auth::HiCarAuthAction>& actions,
                                          std::int64_t now_millis, Out& out) {
  for (const auth::HiCarAuthAction& action : actions) {
    if (ended_) return;
    std::visit(
        [&](const auto& concrete) {
          using T = std::decay_t<decltype(concrete)>;
          if constexpr (std::is_same_v<T, auth::HiCarAuthSend>) {
            write(auth_conn_, concrete.bytes, out);
          } else if constexpr (std::is_same_v<T, auth::HiCarAuthHandshakeAnswered>) {
            // 连接码早已和二维码一起显示，这里不再单独给。主动回连时没有二维码：要输码就结束，请用户重新扫码。
            if (reconnect_.has_value() && concrete.mode == auth::AuthMode::PIN_PAIRING) {
              finish(WirelessEndReason::reconnect_failed("手机要求输码配对", /*needs_pairing=*/true),
                     now_millis, out);
              return;
            }
            SessionEvent event = make_session_event(SessionEventKind::AUTH_STARTED);
            event.auth_mode = concrete.mode == auth::AuthMode::PIN_PAIRING ? AuthMode::PIN_PAIRING
                                                                          : AuthMode::TRUSTED_RECONNECT;
            out.common(event);
          } else if constexpr (std::is_same_v<T, auth::HiCarAuthSucceeded>) {
            session_key_ = concrete.session_key;
            auth_succeeded_ = true;
            phone_version_ = concrete.phone_version;
            auth_deadline_.reset();
            SessionEvent event = make_session_event(SessionEventKind::AUTHENTICATED);
            event.auth_mode = concrete.mode == auth::AuthMode::PIN_PAIRING ? AuthMode::PIN_PAIRING
                                                                          : AuthMode::TRUSTED_RECONNECT;
            out.common(event);
            // 认证通过才开热点。开热点会让单射频车机断开自己的 WiFi，等扫码、等回连、没通过认证的连接都不该付这个代价；
            // 手机约 1 秒后才发协商请求，到时还没开好就等开好再回。
            if (network_ == nullptr) start_network(now_millis, out);
          } else if constexpr (std::is_same_v<T, auth::HiCarAuthFailed>) {
            finish(WirelessEndReason::auth_failed(concrete.failure), now_millis, out);
          } else if constexpr (std::is_same_v<T, auth::HiCarAuthNote>) {
            diag(SessionLayer::AUTH, concrete.text, out);
          }
        },
        action);
  }
}

// ── 数据通道协商与组网

void WirelessReceiverSession::on_data_channel_request(const BluetoothDataChannelRequest& request,
                                                      std::int64_t now_millis, Out& out) {
  if (request.capability.unparsed_from.has_value() && negotiated_frequency_ == 0) {
    diag(SessionLayer::SESSION,
         "手机报的 WiFi 能力没有全解开，只用解开的部分：" + request.capability.describe(), out);
  }
  if (!auth_succeeded_) {
    refuse(request, nearby::DataChannelRefusal::BUSY, "认证完成之前收到数据通道协商请求", now_millis, out);
    return;
  }
  if (request.data_channel != nearby::NearbySession::CHANNEL_WIFI) {
    refuse(request, nearby::DataChannelRefusal::NO_CHANNEL,
           "手机要的数据通道 " + std::to_string(request.data_channel) + " 不是 WiFi", now_millis, out);
    return;
  }
  if (negotiated_frequency_ != 0) {
    diag(SessionLayer::SESSION, "手机重发了数据通道协商请求，回同一个频率", out);
    accept_data_channel(request, negotiated_frequency_, now_millis, out);
    return;
  }
  if (network_info_.has_value()) {
    answer_with_hotspot(request, now_millis, out);
    return;
  }
  pending_data_channel_ = request;
  diag(SessionLayer::SESSION, "热点还没开好，协商请求等热点就绪再回", out);
}

void WirelessReceiverSession::answer_with_hotspot(const BluetoothDataChannelRequest& request,
                                                  std::int64_t now_millis, Out& out) {
  if (!network_info_.has_value()) throw StateError("热点信息还没有");
  const int frequency = network_info_->frequency_mhz;
  if (!request.capability.can_use(frequency)) {
    refuse(request, nearby::DataChannelRefusal::NO_CHANNEL, "手机用不了热点所在的频率", now_millis, out);
    finish(WirelessEndReason::failed(WirelessStep::NEGOTIATION,
                                     "热点在 " + std::to_string(frequency) + " MHz，手机报的能力用不了"),
           now_millis, out);
    return;
  }
  accept_data_channel(request, frequency, now_millis, out);
}

void WirelessReceiverSession::accept_data_channel(const BluetoothDataChannelRequest& request,
                                                  int frequency_mhz, std::int64_t now_millis, Out& out) {
  negotiated_frequency_ = frequency_mhz;
  if (nearby_ == nullptr) throw StateError("还没有蓝牙 nearby 层");
  handle_bluetooth(call(WirelessStep::NEGOTIATION,
                        [&] { return nearby_->accept_data_channel(request, frequency_mhz); }),
                   now_millis, out);
}

void WirelessReceiverSession::refuse(const BluetoothDataChannelRequest& request,
                                     nearby::DataChannelRefusal refusal, const std::string& why,
                                     std::int64_t now_millis, Out& out) {
  diag(SessionLayer::SESSION,
       "拒绝数据通道协商（" + std::string(refusal_name(refusal)) + "）：" + why, out);
  if (nearby_ == nullptr) throw StateError("还没有蓝牙 nearby 层");
  handle_bluetooth(call(WirelessStep::NEGOTIATION,
                        [&] { return nearby_->reject_data_channel(request, refusal); }),
                   now_millis, out);
}

void WirelessReceiverSession::on_data_channel_result(const BluetoothDataChannelResult& result,
                                                     std::int64_t now_millis, Out& out) {
  if (negotiated_frequency_ == 0) {
    diag(SessionLayer::SESSION, "还没回协商应答就收到协商结果，忽略", out);
    return;
  }
  if (!result.accepted) {
    const std::string why =
        result.result == static_cast<int>(nearby::DataChannelRefusal::NO_CHANNEL)
            ? "手机：没有可用的数据通道"
            : "手机忙（结果 " + std::to_string(result.result) + "）";
    finish(WirelessEndReason::failed(WirelessStep::NEGOTIATION, why), now_millis, out);
    return;
  }
  if (negotiation_confirmed_) {
    diag(SessionLayer::SESSION, "手机重复确认了协商结果，忽略", out);
    return;
  }
  if (result.frequency_mhz.has_value() && result.frequency_mhz.value() != negotiated_frequency_) {
    diag(SessionLayer::SESSION,
         "手机确认的频率 " + std::to_string(result.frequency_mhz.value()) + " MHz 和车机给的 " +
             std::to_string(negotiated_frequency_) + " MHz 不同",
         out);
  }
  negotiation_confirmed_ = true;
  out.add(DataChannelNegotiated{negotiated_frequency_});
  // 只有热点开好了才会回协商应答：这时直接在热点上开控制监听。
  start_wifi_phase(now_millis, out);
}

void WirelessReceiverSession::start_network(std::int64_t now_millis, Out& out) {
  Endpoint& endpoint = new_endpoint(WirelessChannel::WIFI_NETWORK, false);
  network_ = &endpoint;
  network_deadline_ = now_millis + config_->timeouts().network_start_millis;
  out.add(StartWifiNetwork{endpoint.id});
}

std::optional<std::string> WirelessReceiverSession::check_network(const WifiNetwork& network) const {
  try {
    // 端口这时还不知道，填一个合法值只为检查其余字段。
    (void)connection_info(network, 1);
    return std::nullopt;
  } catch (const std::exception& e) {
    return std::string(e.what());
  }
}

nearby::WifiConnectionInfo WirelessReceiverSession::connection_info(const WifiNetwork& network,
                                                                   int port) const {
  return nearby::WifiConnectionInfo(network.mode,
                                    nearby::WifiConnectionInfo::pick_phone_address(network.local_ip),
                                    network.ssid, network.bssid, network.passphrase,
                                    network.frequency_mhz, port, network.local_ip);
}

void WirelessReceiverSession::start_wifi_phase(std::int64_t now_millis, Out& out) {
  if (!network_info_.has_value()) throw StateError("热点信息还没有");
  if (!session_key_.has_value()) throw StateError("认证成功之前不该进 WiFi 阶段");
  const WifiNetwork& net = network_info_.value();
  wired_config_ = config_->wifi_phase_config(net.local_ip);
  ReceiverConfig& phase_config = wired_config_.value();
  Layers& phase_layers = layers_->wifi_phase(phase_config);
  wired_.reset(new ReceiverSession(phase_config, *video_sink_, phase_layers, ids_,
                                   ControlLink::wifi(net.local_ip, session_key_.value(),
                                                     phone_version_, config_->wifi_port())));
  // 内嵌的编排器已经拿到自己的副本。
  wipe_key();
  route_wired(now_millis, out, [&](ReceiverSession& wired) { return wired.start(now_millis); });
}

void WirelessReceiverSession::on_wifi_control_listening(int port, std::int64_t now_millis, Out& out) {
  if (wifi_port_ != 0) return;
  if (port < 1 || port > 65535) {
    finish(WirelessEndReason::failed(WirelessStep::PHONE_JOIN, "WiFi 控制监听没有拿到端口"), now_millis,
           out);
    return;
  }
  wifi_port_ = port;
  mac_requested_ = true;
  join_deadline_ = now_millis + config_->timeouts().phone_join_millis;
  if (nearby_ == nullptr) throw StateError("还没有蓝牙 nearby 层");
  handle_bluetooth(call(WirelessStep::PHONE_JOIN, [&] { return nearby_->request_peer_mac(); }),
                   now_millis, out);
}

void WirelessReceiverSession::on_peer_mac(const std::string& mac, std::int64_t now_millis, Out& out) {
  if (!mac_requested_) {
    diag(SessionLayer::SESSION, "还没要就收到了手机 MAC，忽略", out);
    return;
  }
  if (connection_info_sent_) {
    diag(SessionLayer::SESSION, "手机重复报了 MAC，忽略", out);
    return;
  }
  if (!network_info_.has_value()) throw StateError("热点信息还没有");
  const nearby::WifiConnectionInfo info = connection_info(network_info_.value(), wifi_port_);
  connection_info_sent_ = true;
  if (nearby_ == nullptr) throw StateError("还没有蓝牙 nearby 层");
  handle_bluetooth(
      call(WirelessStep::PHONE_JOIN, [&] { return nearby_->send_connection_info(info); }), now_millis,
      out);
  if (!ended_) out.add(ConnectionInfoSent{wifi_port_, mac, info.hotspot_channel()});
}

// ── WiFi 阶段（内嵌的有线编排器）

template <typename Fn>
void WirelessReceiverSession::route_wired(std::int64_t now_millis, Out& out, Fn block) {
  if (wired_ == nullptr) return;
  for (const SessionOutput& output : block(*wired_)) {
    if (ended_) return;
    if (!std::holds_alternative<SessionEvent>(output)) {
      out.common(output);
      continue;
    }
    const SessionEvent& event = std::get<SessionEvent>(output);
    if (event.kind == SessionEventKind::CONTROL_LISTENING) {
      // 控制监听开好不往外交：改为向手机要 MAC（端口写进连接串）。
      on_wifi_control_listening(event.port, now_millis, out);
    } else if (event.kind == SessionEventKind::PHONE_CONNECTED) {
      phone_on_wifi_ = true;
      join_deadline_.reset();
      out.common(event);
    } else if (event.kind == SessionEventKind::ENDED) {
      finish(WirelessEndReason::wired_reason(event.reason), now_millis, out);
    } else {
      out.common(event);
    }
  }
}

// ── 结束

void WirelessReceiverSession::finish(const WirelessEndReason& reason, std::int64_t now_millis,
                                     Out& out) {
  if (ended_) return;
  ended_ = true;
  if (wired_ != nullptr && !wired_->is_ended()) {
    // 内嵌的编排器按它自己的顺序收尾（TEARDOWN、由上到下关闭）；它的 Ended 由这里的 Ended 代替。
    try {
      for (const SessionOutput& output : wired_->stop(now_millis)) {
        if (std::holds_alternative<SessionEvent>(output) &&
            std::get<SessionEvent>(output).kind == SessionEventKind::ENDED) {
          continue;
        }
        out.common(output);
      }
    } catch (const std::exception&) {
      // 收尾时的异常不改变"已经要结束"这个事实（上游 quietly 同义）。
    }
  }
  const Endpoint* order[] = {auth_conn_, auth_listener_, control_, control_listener_, dial_endpoint_,
                             network_};
  for (const Endpoint* endpoint : order) close(const_cast<Endpoint*>(endpoint), out);
  wipe_key();
  pending_auth_requests_.clear();
  pending_data_channel_.reset();
  reconnect_deadline_.reset();
  auth_accept_deadline_.reset();
  auth_deadline_.reset();
  network_deadline_.reset();
  join_deadline_.reset();
  out.add(WirelessEnded{reason});
}

// ── 工具

bool WirelessReceiverSession::due(const std::optional<std::int64_t>& deadline,
                                  std::int64_t now_millis) const {
  return !ended_ && deadline.has_value() && now_millis >= deadline.value();
}

WirelessReceiverSession::Endpoint& WirelessReceiverSession::new_endpoint(WirelessChannel channel,
                                                                        bool listener) {
  Endpoint endpoint;
  endpoint.id = ids_.next();
  endpoint.channel = channel;
  endpoint.listener = listener;
  const int id = endpoint.id;
  auto inserted = endpoints_.insert(std::make_pair(id, endpoint));
  return inserted.first->second;
}

WirelessReceiverSession::Endpoint& WirelessReceiverSession::listen_rfcomm(WirelessChannel channel,
                                                                         const common::Bytes& uuid,
                                                                         bool need_channel_number,
                                                                         Out& out) {
  Endpoint& listener = new_endpoint(channel, true);
  Endpoint& accepted = new_endpoint(channel, false);
  listener.accept_id = accepted.id;
  ListenRfcomm action;
  action.id = listener.id;
  action.channel = channel;
  action.uuid = uuid;
  action.accept_id = accepted.id;
  action.need_channel_number = need_channel_number;
  out.add(action);
  return listener;
}

void WirelessReceiverSession::write(Endpoint* endpoint, const common::Bytes& bytes, Out& out) {
  if (endpoint != nullptr && endpoint->state == State::OPEN) {
    RfcommWrite action;
    action.id = endpoint->id;
    action.bytes = bytes;
    out.add(action);
  }
}

void WirelessReceiverSession::close(Endpoint* endpoint, Out& out) {
  if (endpoint == nullptr || endpoint->state == State::CLOSED) return;
  endpoint->state = State::CLOSED;
  if (endpoint->channel == WirelessChannel::WIFI_NETWORK) {
    out.add(StopWifiNetwork{endpoint->id});
  } else {
    out.add(RfcommClose{endpoint->id});
  }
}

void WirelessReceiverSession::diag(SessionLayer layer, const std::string& message, Out& out) {
  SessionEvent event = make_session_event(SessionEventKind::DIAGNOSTIC);
  event.layer = layer;
  event.text = message;
  out.common(event);
}

void WirelessReceiverSession::wipe_key() { session_key_.reset(); }

WirelessReceiverSession::Endpoint* WirelessReceiverSession::find(int id) {
  auto found = endpoints_.find(id);
  return found == endpoints_.end() ? nullptr : &found->second;
}

std::string WirelessReceiverSession::describe() const {
  return "WirelessReceiverSession(已结束=" + std::string(ended_ ? "true" : "false") +
         ", 认证=" + std::string(auth_succeeded_ ? "true" : "false") +
         ", 频率=" + std::to_string(negotiated_frequency_) +
         ", WiFi 已接上=" + std::string(phone_on_wifi_ ? "true" : "false") + ")";
}

// ── WirelessRunnerBridge

WirelessRunnerBridge::WirelessRunnerBridge(WirelessReceiverSession& session, Platform platform,
                                           Begin begin)
    : session_(&session), platform_(std::move(platform)), begin_(std::move(begin)) {
  if (!begin_) {
    begin_ = [this](std::int64_t now) { return session_->start(now); };
  }
  submit_ = [](std::function<SessionOutputs(std::int64_t)>) {
    throw common::StateError("先调用 attach");
  };
}

void WirelessRunnerBridge::attach(io::SocketRunner& runner) {
  submit_ = [&runner](std::function<SessionOutputs(std::int64_t)> task) {
    runner.submit(std::move(task));
  };
}

void WirelessRunnerBridge::attach(Submit submit) { submit_ = std::move(submit); }

std::optional<std::int64_t> WirelessRunnerBridge::next_tick_at_millis() const {
  return session_->next_tick_at_millis();
}

bool WirelessRunnerBridge::is_ended() const {
  return session_->is_ended() && backlog_.empty() && !drain_scheduled_;
}

SessionOutputs WirelessRunnerBridge::start(std::int64_t now_millis) { return route(begin_(now_millis)); }

SessionOutputs WirelessRunnerBridge::on_listening(int id, int port, std::int64_t now_millis) {
  return route(session_->on_listening(id, port, now_millis));
}

SessionOutputs WirelessRunnerBridge::on_accepted(int id, const std::string& remote_host,
                                                 std::int64_t now_millis) {
  return route(session_->on_accepted(id, remote_host, now_millis));
}

SessionOutputs WirelessRunnerBridge::on_connected(int id, std::int64_t now_millis) {
  return route(session_->on_connected(id, now_millis));
}

SessionOutputs WirelessRunnerBridge::on_data(int id, const std::uint8_t* data, std::size_t offset,
                                             std::size_t length, std::int64_t now_millis) {
  return route(session_->on_data(id, data, offset, length, now_millis));
}

SessionOutputs WirelessRunnerBridge::on_datagram(int id, const std::uint8_t* data, std::size_t offset,
                                                 std::size_t length, std::int64_t now_millis) {
  return route(session_->on_datagram(id, data, offset, length, now_millis));
}

SessionOutputs WirelessRunnerBridge::on_closed(int id, std::int64_t now_millis) {
  return route(session_->on_closed(id, now_millis));
}

SessionOutputs WirelessRunnerBridge::on_io_error(int id, const std::string& message,
                                                 std::int64_t now_millis) {
  return route(session_->on_io_error(id, message, now_millis));
}

SessionOutputs WirelessRunnerBridge::on_tick(std::int64_t now_millis) {
  return route(session_->on_tick(now_millis));
}

SessionOutputs WirelessRunnerBridge::stop(std::int64_t now_millis) {
  return route(session_->stop(now_millis));
}

SessionOutputs WirelessRunnerBridge::on_wifi_network_ready(int id, const WifiNetwork& network,
                                                           std::int64_t now_millis) {
  return route(session_->on_wifi_network_ready(id, network, now_millis));
}

SessionOutputs WirelessRunnerBridge::send_input(const HiSightInput& input) {
  return route(session_->send_input(input));
}

SessionOutputs WirelessRunnerBridge::route(const WirelessOutputs& outputs) {  for (const WirelessOutput& output : outputs) backlog_.push_back(output);
  return drain_scheduled_ ? SessionOutputs{} : drain();
}

SessionOutputs WirelessRunnerBridge::drain() {
  for (;;) {
    if (backlog_.empty()) return {};
    if (std::holds_alternative<SessionOutput>(backlog_.front())) break;
    // 平台输出：立即交出（顺序与会话给出的一致）
    WirelessOutput head = std::move(backlog_.front());
    backlog_.pop_front();
    if (platform_) platform_(head);
  }
  SessionOutputs common;
  while (!backlog_.empty() && std::holds_alternative<SessionOutput>(backlog_.front())) {
    SessionOutput move = std::get<SessionOutput>(std::move(backlog_.front()));
    backlog_.pop_front();
    common.push_back(std::move(move));
  }
  if (!backlog_.empty()) {
    // 后面还有平台输出：等执行器做完刚才这段 TCP 动作，再经 submit 排到协议线程上继续。
    drain_scheduled_ = true;
    submit_([this](std::int64_t) {
      drain_scheduled_ = false;
      return drain();
    });
  }
  return common;
}

void WirelessRunnerBridge::deliver(WirelessOutputs outputs) {
  /* 平台侧回灌：走与内部同一条 route（顺序与背压一致）。drain 需要交出的 SessionOutputs
     由桥在协议线程上继续处理，这里不重复交出。 */
  route(outputs);
}

std::string WirelessRunnerBridge::describe() const {  return "WirelessRunnerBridge(" + session_->describe() + ", 待交出 " + std::to_string(backlog_.size()) +
         ")";
}

} // namespace hicar7::session
