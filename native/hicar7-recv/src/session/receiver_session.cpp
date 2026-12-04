// SPDX-License-Identifier: GPL-3.0-only
#include "session/receiver_session.h"

#include <algorithm>
#include <string>
#include <utility>

namespace hicar7::session {
namespace {

// 设备服务状态通知（命令 103）的动作：202 是服务暂停（投屏界面上点「车机」图标时，手机对显示服务发这个）。
constexpr std::int32_t kServiceActionPause = 202;

SessionEvent make_event(SessionEventKind kind) {
  SessionEvent event;
  event.kind = kind;
  return event;
}

} // namespace

// ── 构造

ReceiverSession::ReceiverSession(const ReceiverConfig& config, VideoSink& video_sink, Layers& layers,
                                 IdSource& ids)
    : config_(&config), layers_(&layers), ids_(&ids), video_sink_(&video_sink), sink_(*this) {}

ReceiverSession::ReceiverSession(const ReceiverConfig& config, VideoSink& video_sink, Layers& layers,
                                 IdSource& ids, ControlLink link)
    : config_(&config), layers_(&layers), ids_(&ids), control_link_(std::move(link)),
      video_sink_(&video_sink), sink_(*this) {
  // 认证已经在蓝牙上做完：会话密钥与手机版本随 link 交进来，业务 20 监听照着它建 dmsdp。
  // （上游在构造时就 takeSessionKey()；这里存一份副本，调用方自己那份由调用方清零。）
  if (control_link_->session_key.has_value()) {
    session_key_ = control_link_->session_key;
    phone_version_ = control_link_->phone_version;
    auth_succeeded_ = true;
  }
}

ReceiverSession::~ReceiverSession() = default;

void ReceiverSession::SinkAdapter::on_access_unit(const AccessUnit& unit) {
  session_->frames_delivered_ += 1;
  if (unit.gap_before.has_value()) session_->video_gaps_.push_back(unit.gap_before.value());
  try {
    session_->video_sink_->on_access_unit(unit);
  } catch (const std::exception& e) {
    throw SinkFailure(e.what());
  }
}

// ── SessionLogic

std::optional<std::int64_t> ReceiverSession::next_tick_at_millis() const {
  if (ended_) return std::nullopt;
  std::optional<std::int64_t> handshake;
  if (nearby_ != nullptr && control_ != nullptr && control_->state == State::OPEN) {
    handshake = nearby_->next_tick_at_millis();
  }
  const std::optional<std::int64_t> device =
      dmsdp_ != nullptr ? dmsdp_->next_tick_at_millis() : std::nullopt;
  if (!handshake.has_value()) return device;
  if (!device.has_value()) return handshake;
  return std::min(handshake.value(), device.value());
}

SessionOutputs ReceiverSession::start(std::int64_t /*now_millis*/) {
  // 与上游一致：这个检查在 session{} 外壳**之外**，所以它抛出去（而不是变成 Ended(内部错误)）。
  if (started_) throw common::StateError("start 只能调用一次");
  return guarded([&](Out& out) {
    started_ = true;
    // 有线按 ReceiverConfig 的控制端口；无线 WiFi 阶段按 ControlLink（通道 3、系统分配端口、不筛本机地址）。
    const std::string bind_host =
        control_link_.has_value() ? control_link_->bind_host : config_->link_bind_host();
    const int port = control_link_.has_value() ? control_link_->port : config_->link_port();
    const std::optional<std::string> require_local =
        control_link_.has_value() ? control_link_->require_local_host : config_->require_local_host();
    Endpoint* listener =
        listen(SessionChannel::CONTROL, bind_host, port, require_local, out);
    control_listener_ = listener;
    control_ = listener->accept;
  });
}

SessionOutputs ReceiverSession::on_listening(int id, int port, std::int64_t now_millis) {
  return guarded([&](Out& out) {
    auto found = endpoints_.find(id);
    if (found == endpoints_.end()) return;
    Endpoint* ep = &found->second;
    if (ep->kind != Kind::LISTENER || ep->state != State::OPENING) return;
    ep->state = State::OPEN;
    ep->port = port;
    if (ep == control_listener_) {
      SessionEvent event = make_event(SessionEventKind::CONTROL_LISTENING);
      event.port = port;
      out.add(event);
    } else if (ep == auth_listener_) {
      answer_all(pending_auth_requests_, port, out);
    } else if (ep == dmsdp_listener_) {
      answer_all(pending_dmsdp_requests_, port, out);
    } else if (ep == dmsdp_control_listener_) {
      if (dmsdp_ == nullptr) return;
      handle_dmsdp(call(SessionLayer::DMSDP, [&] { return dmsdp_->control_listener_ready(port); }),
                   out);
    } else if (ep == dmsdp_mic_listener_) {
      /* 麦克风数据端口绑定好了：把端口回给状态机，它会发出带该端口的 200 ✓ */
      if (dmsdp_ == nullptr) return;
      handle_dmsdp(call(SessionLayer::DMSDP, [&] { return dmsdp_->mic_listener_ready(port, now_millis); }),
                   out);
    } else if (ep == dmsdp_audio_listener_) {
      /* 音频数据端口绑定好了：把端口回给会话状态机，它会发出带该端口的 SETUP */
      if (dmsdp_ == nullptr) return;
      handle_dmsdp(call(SessionLayer::DMSDP, [&] { return dmsdp_->audio_listener_ready(port, now_millis); }),
                   out);
    }
    (void)now_millis;
  });
}

SessionOutputs ReceiverSession::on_accepted(int id, const std::string& remote_host,
                                            std::int64_t now_millis) {
  return guarded([&](Out& out) {
    auto found = endpoints_.find(id);
    if (found == endpoints_.end()) return;
    Endpoint* ep = &found->second;
    if (ep->kind != Kind::TCP || ep->state != State::OPENING) return;
    ep->state = State::OPEN;
    ep->remote_host = remote_host;
    if (ep == control_) {
      SessionEvent event = make_event(SessionEventKind::PHONE_CONNECTED);
      event.text = remote_host;
      out.add(event);
      nearby_ = layers_->nearby();
      handle_nearby(call(SessionLayer::NEARBY, [&] { return nearby_->start(now_millis); }), out);
    } else if (ep == auth_conn_) {
      auth_ = layers_->auth();
    } else if (ep == dmsdp_conn_) {
      if (!session_key_.has_value()) {
        throw common::StateError("认证成功之前不该开业务 20 监听");
      }
      dmsdp_ = layers_->dmsdp(session_key_.value(), remote_host, phone_version_);
      handle_dmsdp(call(SessionLayer::DMSDP, [&] {
                     return dmsdp_->on_connected(dmsdp::DmsdpChannel::SESSION, now_millis);
                   }),
                   out);
    } else if (ep == dmsdp_control_) {
      if (dmsdp_ == nullptr) return;
      handle_dmsdp(call(SessionLayer::DMSDP, [&] {
                     return dmsdp_->on_connected(dmsdp::DmsdpChannel::CONTROL, now_millis);
                   }),
                   out);
    } else if (ep == dmsdp_mic_) {
      /* 手机连上了麦克风数据端口：状态机标记已连并开始推流（帧由采集侧喂进来 ✓） */
      if (dmsdp_ == nullptr) return;
      handle_dmsdp(call(SessionLayer::DMSDP, [&] { return dmsdp_->mic_connected(now_millis); }), out);
    } else if (ep == dmsdp_audio_) {
      /* 手机连上了音频数据端口：状态机标记已连，并给出 DataPlaneReady（平台据此建数据面） */
      if (dmsdp_ == nullptr) return;
      handle_dmsdp(call(SessionLayer::DMSDP, [&] { return dmsdp_->audio_connected(now_millis); }), out);
    }
  });
}

SessionOutputs ReceiverSession::on_connected(int id, std::int64_t /*now_millis*/) {
  return guarded([&](Out& out) {
    auto found = endpoints_.find(id);
    if (found == endpoints_.end()) return;
    Endpoint* ep = &found->second;
    if (ep->kind != Kind::TCP || ep->state != State::OPENING) return;
    ep->state = State::OPEN;
    if (hisight_ == nullptr) return;
    if (ep == hisight_control_) {
      handle_hisight(call(SessionLayer::HISIGHT, [&] { return hisight_->start(); }), out);
    } else if (ep == video_) {
      handle_hisight(call(SessionLayer::HISIGHT, [&] { return hisight_->on_video_connected(); }), out);
      // 视频连上之后才去连回控，两条都连上后投屏层才发 PLAY。
      if (!ended_ && pending_remote_port_ != 0) {
        const int port = pending_remote_port_;
        pending_remote_port_ = 0;
        remote_ = connect(SessionChannel::REMOTE_CONTROL, hisight_host_, port, out);
      }
    } else if (ep == remote_) {
      handle_hisight(
          call(SessionLayer::HISIGHT, [&] { return hisight_->on_remote_control_connected(); }), out);
    }
  });
}

SessionOutputs ReceiverSession::on_data(int id, const std::uint8_t* data, std::size_t offset,
                                       std::size_t length, std::int64_t now_millis) {
  return guarded([&](Out& out) {
    auto found = endpoints_.find(id);
    if (found == endpoints_.end()) return;
    Endpoint* ep = &found->second;
    if (ep->kind != Kind::TCP || ep->state != State::OPEN) return;
    if (ep == control_) {
      if (nearby_ == nullptr) return;
      handle_nearby(call(SessionLayer::NEARBY, [&] { return nearby_->feed(data, offset, length); }),
                    out);
    } else if (ep == auth_conn_) {
      if (auth_ == nullptr) return;
      handle_auth(call(SessionLayer::AUTH, [&] { return auth_->feed(data, offset, length); }), out);
    } else if (ep == dmsdp_conn_) {
      feed_dmsdp(dmsdp::DmsdpChannel::SESSION, data, offset, length, now_millis, out);
    } else if (ep == dmsdp_control_) {
      feed_dmsdp(dmsdp::DmsdpChannel::CONTROL, data, offset, length, now_millis, out);
    } else if (ep == dmsdp_mic_) {
      /* 麦克风数据连接上收到的字节：手机不该在这里发数据，状态机只记一笔 ✓ */
      if (dmsdp_ != nullptr) dmsdp_->mic_feed(data, offset + length, offset, length);
    } else if (ep == dmsdp_audio_) {
      /* 音频数据连接上的字节：交给会话状态机（再转发给数据面；未注入数据面时只计数） */
      if (dmsdp_ != nullptr) dmsdp_->audio_feed(data, offset + length, offset, length);
    } else if (ep == hisight_control_) {      if (hisight_ == nullptr) return;
      const std::int64_t wall_clock = config_->wall_clock();
      handle_hisight(call(SessionLayer::HISIGHT, [&] {
                       return hisight_->feed_control(data, offset, length, wall_clock);
                     }),
                     out);
    } else if (ep == video_) {
      feed_video(data, offset, length, out);
    } else if (ep == remote_) {
      // 协议没有定义回控连接上手机发来的数据，投屏层收到即判为协议错误。
      if (hisight_ == nullptr) return;
      call(SessionLayer::HISIGHT,
           [&] { return hisight_->feed_remote_control(data, offset, length); });
    }
  });
}

SessionOutputs ReceiverSession::on_datagram(int id, const std::uint8_t* data, std::size_t offset,
                                           std::size_t length, std::int64_t now_millis) {
  return guarded([&](Out& out) {
    auto found = endpoints_.find(id);
    if (found == endpoints_.end()) return;
    Endpoint* ep = &found->second;
    if (ep->state != State::OPEN) return;
    if (dmsdp_ == nullptr) return;
    if (ep == keep_alive_) {
      handle_dmsdp(call(SessionLayer::DMSDP, [&] {
                     return dmsdp_->on_datagram(data, offset, length, now_millis);
                   }),
                   out);
    }
  });
}

SessionOutputs ReceiverSession::on_closed(int id, std::int64_t now_millis) {
  return guarded([&](Out& out) {
    auto found = endpoints_.find(id);
    if (found == endpoints_.end()) return;
    Endpoint* ep = &found->second;
    if (ep->kind != Kind::TCP || ep->state != State::OPEN) return;
    close(ep, out);
    if (ep == control_) {
      on_control_closed(out);
    } else if (ep == auth_conn_) {
      // 认证成功之后手机关掉认证连接是正常的；之前关掉就是认证失败。
      if (!auth_succeeded_ && auth_ != nullptr) {
        handle_auth(call(SessionLayer::AUTH, [&] { return auth_->on_connection_closed(); }), out);
      }
    } else if (ep == dmsdp_conn_) {
      if (dmsdp_ != nullptr) {
        handle_dmsdp(call(SessionLayer::DMSDP, [&] {
                       return dmsdp_->on_closed(dmsdp::DmsdpChannel::SESSION, now_millis);
                     }),
                     out);
      }
      if (!ended_ && dmsdp_control_listener_ == nullptr) {
        finish(EndReason{EndReasonKind::PEER_CLOSED, SessionLayer::DMSDP,
                         SessionChannel::DMSDP_SESSION, "还没协商出设备控制端口"},
               out);
      }
    } else if (ep == dmsdp_control_) {
      if (dmsdp_ != nullptr) {
        handle_dmsdp(call(SessionLayer::DMSDP, [&] {
                       return dmsdp_->on_closed(dmsdp::DmsdpChannel::CONTROL, now_millis);
                     }),
                     out);
      }
      if (!ended_) {
        if (hisight_active()) {
          diag(SessionLayer::SESSION, "设备控制连接被手机关闭，投屏继续", out);
        } else {
          finish(EndReason{EndReasonKind::PEER_CLOSED, SessionLayer::DMSDP,
                           SessionChannel::DMSDP_CONTROL, "投屏还没开始"},
                 out);
        }
      }
    } else if (ep == dmsdp_mic_) {
      /* 麦克风数据连接被关闭：状态机收尾（给汇总 ✓），不影响投屏与控制连接 */
      if (dmsdp_ != nullptr) {
        handle_dmsdp(call(SessionLayer::DMSDP, [&] { return dmsdp_->mic_closed(now_millis); }), out);
      }
    } else if (ep == dmsdp_audio_) {
      /* 音频数据连接被关闭：状态机收尾（数据面 finish）；不影响投屏与控制连接 */
      if (dmsdp_ != nullptr) {
        handle_dmsdp(call(SessionLayer::DMSDP, [&] { return dmsdp_->audio_closed(now_millis); }), out);
      }
    } else if (ep == hisight_control_) {
      on_hisight_control_closed(out);
    } else if (ep == video_) {
      if (hisight_ != nullptr) {
        handle_hisight(
            call(SessionLayer::HISIGHT, [&] { return hisight_->on_video_closed(); }), out);
      }
    } else if (ep == remote_) {
      if (hisight_ != nullptr) {
        handle_hisight(
            call(SessionLayer::HISIGHT, [&] { return hisight_->on_remote_control_closed(); }), out);
      }
    }
  });
}

SessionOutputs ReceiverSession::on_io_error(int id, const std::string& message,
                                            std::int64_t /*now_millis*/) {
  return guarded([&](Out& out) {
    auto found = endpoints_.find(id);
    if (found == endpoints_.end()) return;
    Endpoint* ep = &found->second;
    if (ep->state == State::CLOSED) return;
    // 除音频、麦克风（本轮未启用）以外，任何一条还在用的连接、监听或 UDP 出错都结束整个会话。
    finish(EndReason{EndReasonKind::NETWORK_ERROR, SessionLayer::SESSION, ep->channel, message}, out);
  });
}

SessionOutputs ReceiverSession::on_tick(std::int64_t now_millis) {
  return guarded([&](Out& out) {
    if (nearby_ != nullptr && control_ != nullptr && control_->state == State::OPEN) {
      handle_nearby(call(SessionLayer::NEARBY, [&] { return nearby_->on_tick(now_millis); }), out);
    }
    if (!ended_ && dmsdp_ != nullptr) {
      handle_dmsdp(call(SessionLayer::DMSDP, [&] { return dmsdp_->on_tick(now_millis); }), out);
    }
  });
}

SessionOutputs ReceiverSession::stop(std::int64_t /*now_millis*/) {
  return guarded([&](Out& out) {
    finish(EndReason{EndReasonKind::LOCAL_STOP, SessionLayer::SESSION, SessionChannel::CONTROL, ""},
           out);
  });
}

// ── nearby

void ReceiverSession::handle_nearby(const NearbyOutputs& outputs, Out& out) {
  for (const NearbyOutput& output : outputs) {
    if (ended_) return;
    if (const auto* send = std::get_if<NearbySend>(&output)) {
      write(control_, send->bytes, out);
    } else if (const auto* completed = std::get_if<NearbyHandshakeCompleted>(&output)) {
      SessionEvent event = make_event(SessionEventKind::CONTROL_HANDSHAKE_COMPLETED);
      event.flag = completed->encrypted;
      out.add(event);
    } else if (std::holds_alternative<NearbyHandshakeTimedOut>(output)) {
      finish(EndReason{EndReasonKind::CONTROL_HANDSHAKE_TIMEOUT, SessionLayer::NEARBY,
                       SessionChannel::CONTROL, ""},
             out);
    } else if (const auto* request = std::get_if<NearbySocketRequest>(&output)) {
      on_socket_request(*request, out);
    } else if (const auto* note = std::get_if<NearbyNote>(&output)) {
      diag(SessionLayer::NEARBY, note->text, out);
    }
  }
}

bool ReceiverSession::is_dmsdp_request(const NearbySocketRequest& request) const {
  const int channel = control_link_.has_value() ? control_link_->channel : config_->link_channel();
  return request.business_id == nearby::NearbySession::BUSINESS_DMSDP &&
         request.channel == channel &&
         request.tag == nearby::NearbySession::TAG_DMSDP;
}

void ReceiverSession::on_socket_request(const NearbySocketRequest& request, Out& out) {
  if (request.business_id == nearby::NearbySession::BUSINESS_AUTH) {
    if (auth_listener_ == nullptr) {
      pending_auth_requests_.push_back(request);
      Endpoint* opened =
          listen(SessionChannel::AUTH, config_->local_ip(), 0, std::nullopt, out);
      auth_listener_ = opened;
      auth_conn_ = opened->accept;
    } else if (auth_listener_->state == State::OPEN) {
      answer(request, auth_listener_->port, out);
    } else {
      pending_auth_requests_.push_back(request);
    }
  } else if (is_dmsdp_request(request)) {
    if (auth_succeeded_) {
      accept_dmsdp(request, out);
    } else if (auth_answered_) {
      pending_dmsdp_requests_.push_back(request);
      diag(SessionLayer::SESSION, "设备会话请求先于认证完成到达，认证成功后再回端口", out);
    } else {
      reject(request, "认证还没开始", out);
    }
  } else {
    reject(request, "不支持的业务", out);
  }
}

void ReceiverSession::accept_dmsdp(const NearbySocketRequest& request, Out& out) {
  if (dmsdp_listener_ == nullptr) {
    pending_dmsdp_requests_.push_back(request);
    Endpoint* opened = listen(SessionChannel::DMSDP_SESSION, config_->local_ip(), 0, std::nullopt, out);
    dmsdp_listener_ = opened;
    dmsdp_conn_ = opened->accept;
  } else if (dmsdp_listener_->state == State::OPEN) {
    answer(request, dmsdp_listener_->port, out);
  } else {
    pending_dmsdp_requests_.push_back(request);
  }
}

void ReceiverSession::answer_all(std::vector<NearbySocketRequest>& requests, int port, Out& out) {
  std::vector<NearbySocketRequest> waiting;
  waiting.swap(requests);
  for (const NearbySocketRequest& request : waiting) {
    if (ended_) return;
    answer(request, port, out);
  }
}

void ReceiverSession::answer(const NearbySocketRequest& request, int port, Out& out) {
  if (nearby_ == nullptr) return;
  handle_nearby(call(SessionLayer::NEARBY, [&] { return nearby_->accept(request, port); }), out);
}

void ReceiverSession::reject(const NearbySocketRequest& request, const std::string& why, Out& out) {
  diag(SessionLayer::SESSION, "拒绝建 socket 请求（业务 " + std::to_string(request.business_id) +
                                  "，通道 " + std::to_string(request.channel) + "，标签 " +
                                  request.tag + "）：" + why,
       out);
  if (nearby_ == nullptr) return;
  handle_nearby(call(SessionLayer::NEARBY, [&] { return nearby_->reject(request); }), out);
}

void ReceiverSession::on_control_closed(Out& out) {
  if (!auth_succeeded_) {
    finish(EndReason{EndReasonKind::PEER_CLOSED, SessionLayer::SESSION, SessionChannel::CONTROL,
                     "认证完成前"},
           out);
  } else if (dmsdp_listener_ == nullptr) {
    finish(EndReason{EndReasonKind::PEER_CLOSED, SessionLayer::SESSION, SessionChannel::CONTROL,
                     "设备会话还没开始"},
           out);
  } else if (dmsdp_listener_->state != State::OPEN || !pending_dmsdp_requests_.empty()) {
    finish(EndReason{EndReasonKind::PEER_CLOSED, SessionLayer::SESSION, SessionChannel::CONTROL,
                     "设备会话请求还没应答"},
           out);
  } else {
    diag(SessionLayer::SESSION, "控制通道被手机关闭，设备会话继续", out);
  }
}

// ── auth

void ReceiverSession::handle_auth(const std::vector<auth::HiCarAuthAction>& actions, Out& out) {
  for (const auth::HiCarAuthAction& action : actions) {
    if (ended_) return;
    if (const auto* send = std::get_if<auth::HiCarAuthSend>(&action)) {
      write(auth_conn_, send->bytes, out);
    } else if (const auto* answered = std::get_if<auth::HiCarAuthHandshakeAnswered>(&action)) {
      auth_answered_ = true;
      SessionEvent started = make_event(SessionEventKind::AUTH_STARTED);
      started.auth_mode = answered->mode == auth::AuthMode::TRUSTED_RECONNECT ? AuthMode::TRUSTED_RECONNECT : AuthMode::PIN_PAIRING;
      out.add(started);
      if (answered->pin_code.has_value()) {
        SessionEvent pin = make_event(SessionEventKind::SHOW_PIN_CODE);
        pin.text = answered->pin_code.value();
        out.add(pin);
      }
    } else if (const auto* succeeded = std::get_if<auth::HiCarAuthSucceeded>(&action)) {
      session_key_ = succeeded->session_key; // 上游在这里复制一份再清零自己的
      auth_succeeded_ = true;
      phone_version_ = succeeded->phone_version;
      SessionEvent event = make_event(SessionEventKind::AUTHENTICATED);
      event.auth_mode = succeeded->mode == auth::AuthMode::TRUSTED_RECONNECT ? AuthMode::TRUSTED_RECONNECT : AuthMode::PIN_PAIRING;
      out.add(event);
      if (!pending_dmsdp_requests_.empty()) {
        std::vector<NearbySocketRequest> waiting;
        waiting.swap(pending_dmsdp_requests_);
        for (const NearbySocketRequest& request : waiting) accept_dmsdp(request, out);
      }
    } else if (const auto* failed = std::get_if<auth::HiCarAuthFailed>(&action)) {
      finish(EndReason{EndReasonKind::AUTH_FAILED, SessionLayer::AUTH, SessionChannel::AUTH,
                       failed->failure.to_string()},
             out);
    } else if (const auto* note = std::get_if<auth::HiCarAuthNote>(&action)) {
      diag(SessionLayer::AUTH, note->text, out);
    }
  }
}

// ── dmsdp

void ReceiverSession::feed_dmsdp(dmsdp::DmsdpChannel channel, const std::uint8_t* data,
                                 std::size_t offset, std::size_t length, std::int64_t now_millis,
                                 Out& out) {
  if (dmsdp_ == nullptr) return;
  handle_dmsdp(call(SessionLayer::DMSDP, [&] {
                 return dmsdp_->feed(channel, data, offset, length, now_millis);
               }),
               out);
}

void ReceiverSession::handle_dmsdp(const dmsdp::DmsdpOutputs& outputs, Out& out) {
  for (const dmsdp::DmsdpOutput& output : outputs) {
    if (ended_) return;
    if (const auto* send = std::get_if<dmsdp::SendAction>(&output)) {
      write(dmsdp_endpoint(send->channel), send->bytes, out);
    } else if (const auto* datagram = std::get_if<dmsdp::SendDatagramAction>(&output)) {
      if (keep_alive_ != nullptr && keep_alive_->state == State::OPEN) {
        SessionAction action = SendDatagramAction{keep_alive_->id, datagram->bytes};
        out.add(std::move(action));
      }
    } else if (std::holds_alternative<dmsdp::OpenControlListenerAction>(output)) {
      if (dmsdp_control_listener_ == nullptr) {
        Endpoint* opened =
            listen(SessionChannel::DMSDP_CONTROL, config_->local_ip(), 0, std::nullopt, out);
        dmsdp_control_listener_ = opened;
        dmsdp_control_ = opened->accept;
      }
    } else if (const auto* keep = std::get_if<dmsdp::OpenKeepAliveSocketAction>(&output)) {
      open_keep_alive(keep->remote_port, out);
    } else if (const auto* connect = std::get_if<dmsdp::ConnectAction>(&output)) {
      diag(SessionLayer::DMSDP,
           std::string("文件分享没有启用，忽略连接请求（") + dmsdp::channel_label(connect->channel) +
               "）",
           out);
    } else if (const auto* close_action = std::get_if<dmsdp::CloseAction>(&output)) {
      close(dmsdp_endpoint(close_action->channel), out);
    } else if (const auto* ready = std::get_if<dmsdp::EncryptionEnabledEvent>(&output)) {
      SessionEvent event = make_event(SessionEventKind::DEVICE_SESSION_READY);
      event.keep_alive =
          ready->mode == dmsdp::KeepAliveMode::UDP ? KeepAliveMode::UDP : KeepAliveMode::TCP;
      out.add(event);
    } else if (const auto* timeout = std::get_if<dmsdp::KeepAliveTimeoutEvent>(&output)) {
      const KeepAliveMode mode =
          timeout->mode == dmsdp::KeepAliveMode::UDP ? KeepAliveMode::UDP : KeepAliveMode::TCP;
      finish(EndReason{EndReasonKind::KEEPALIVE_TIMEOUT, SessionLayer::DMSDP,
                       SessionChannel::KEEPALIVE, keep_alive_name(mode)},
             out);
    } else if (const auto* display = std::get_if<dmsdp::DisplayPortAnnouncedEvent>(&output)) {
      begin_hisight(display->port, out);
    } else if (const auto* audio = std::get_if<dmsdp::AudioActionOutput>(&output)) {
      handle_audio_action(audio->action, out);
    } else if (const auto* mic = std::get_if<dmsdp::MicActionOutput>(&output)) {
      handle_mic_actions(mic->actions, out);
    } else if (const auto* status = std::get_if<dmsdp::ServiceStatusChangedEvent>(&output)) {
      diag(SessionLayer::DMSDP, dmsdp::describe(output), out);
      if (status->action == kServiceActionPause &&
          status->service_type == dmsdp::SERVICE_TYPE_DISPLAY) {
        out.add(make_event(SessionEventKind::PROJECTION_PAUSED));
      }
    } else {
      diag(SessionLayer::DMSDP, dmsdp::describe(output), out);
    }
  }
}

void ReceiverSession::handle_mic_actions(const dmsdp::audio::MicActions& actions, Out& out) {
  /* 文本（对触发的 200、能力协商 OPTIONS、SETUP 的 200）都走**加密的控制连接** ✓ */
  for (const common::Bytes& text : actions.texts) {
    write(dmsdp_endpoint(dmsdp::DmsdpChannel::CONTROL), text, out);
  }
  if (actions.open_listener && dmsdp_mic_listener_ == nullptr) {
    /* 端口由系统分配（传 0 ✓）；绑定好之后由端点分支回报 mic_listener_ready(port) ✓ */
    Endpoint* opened = listen(SessionChannel::MIC, config_->local_ip(), /*port=*/0, std::nullopt, out);
    dmsdp_mic_listener_ = opened;
    dmsdp_mic_ = opened->accept;   // 手机连入后走这条 ✓
  }
  if (actions.close_transport) {
    if (dmsdp_mic_listener_ != nullptr) {
      close(dmsdp_mic_listener_, out);
      dmsdp_mic_listener_ = nullptr;
    }
    if (dmsdp_mic_ != nullptr) {
      close(dmsdp_mic_, out);
      dmsdp_mic_ = nullptr;
    }
  }
  /* 推流帧：走麦克风数据连接 ✓（连接还没建好时状态机自己会计数丢弃 ✓） */
  for (const common::Bytes& frame : actions.frames) {
    if (dmsdp_mic_ != nullptr) write(dmsdp_mic_, frame, out);
  }
}

void ReceiverSession::handle_audio_action(const dmsdp::audio::AudioSessionAction& action, Out& out) {
  using Kind = dmsdp::audio::AudioSessionAction::Kind;
  switch (action.kind) {
    case Kind::SendText:
      /* SETUP / 200 都走加密的控制连接 */
      write(dmsdp_endpoint(dmsdp::DmsdpChannel::CONTROL), action.text, out);
      return;
    case Kind::StartListener:
      if (dmsdp_audio_listener_ == nullptr) {
        Endpoint* opened = listen(SessionChannel::AUDIO, config_->local_ip(), action.port,
                                  std::nullopt, out);
        dmsdp_audio_listener_ = opened;
        dmsdp_audio_ = opened->accept;
      }
      return;
    case Kind::StopListener:
      if (dmsdp_audio_listener_ != nullptr) {
        close(dmsdp_audio_listener_, out);
        dmsdp_audio_listener_ = nullptr;
      }
      if (dmsdp_audio_ != nullptr) {
        close(dmsdp_audio_, out);
        dmsdp_audio_ = nullptr;
      }
      return;
    case Kind::DataPlaneReady: {
      /* 数据面（拆包器 + 播放）由**层**用自己的会话密钥建（密钥不外泄）；没配播放实现就
         如实记一条诊断并继续按字节计数，不假装出声音。 */
      const bool built = dmsdp_ != nullptr && dmsdp_->build_audio_plane();
      if (built) {
        diag(SessionLayer::DMSDP, std::string("音频数据面已建立") +
                                      (dmsdp_->audio() != nullptr
                                           ? "（" + dmsdp_->audio()->summary().to_string() + "）"
                                           : std::string()),
             out);
      } else {
        diag(SessionLayer::DMSDP, "音频数据连接已建立，但播放未配置（--audio / 音频设备）：先只计数", out);
      }
      return;
    }
    case Kind::Focus:
      /* 手机焦点消息 → 播放实现的每路增益/静音；这里只记一条诊断（内容已脱敏：没有密钥/载荷） */
      if (dmsdp_ != nullptr) dmsdp_->apply_audio_focus(action.focus);
      diag(SessionLayer::DMSDP, "手机音频焦点：" + action.focus.to_string(), out);
      return;
    case Kind::Note:
      diag(SessionLayer::DMSDP, action.message, out);
      return;
  }
}

void ReceiverSession::open_keep_alive(int remote_port, Out& out) {
  if (keep_alive_ != nullptr) return;
  if (dmsdp_control_ == nullptr || !dmsdp_control_->remote_host.has_value()) return;
  const std::string phone = dmsdp_control_->remote_host.value();
  Endpoint* udp = new_endpoint(SessionChannel::KEEPALIVE, Kind::UDP);
  udp->state = State::OPEN;
  udp->remote_host = phone;
  keep_alive_ = udp;
  SessionAction action = OpenUdpAction{udp->id, SessionChannel::KEEPALIVE, config_->local_ip(), phone,
                                       remote_port};
  out.add(std::move(action));
}

ReceiverSession::Endpoint* ReceiverSession::dmsdp_endpoint(dmsdp::DmsdpChannel channel) const {
  switch (channel) {
  case dmsdp::DmsdpChannel::SESSION:
    return dmsdp_conn_;
  case dmsdp::DmsdpChannel::CONTROL:
    return dmsdp_control_;
  // 文件分享、音频、麦克风本轮都没有启用，不会有这些连接。
  default:
    return nullptr;
  }
}

// ── hisight

void ReceiverSession::begin_hisight(int port, Out& out) {
  if (hisight_ != nullptr) {
    if (port == hisight_port_) {
      diag(SessionLayer::SESSION, "手机重复通告同一个投屏端口，忽略", out);
    } else {
      finish(EndReason{EndReasonKind::PROTOCOL_ERROR, SessionLayer::DMSDP, SessionChannel::HISIGHT_CONTROL,
                       "手机重复通告了不同的投屏端口"},
             out);
    }
    return;
  }
  if (!session_key_.has_value()) throw common::StateError("没有会话密钥");
  if (dmsdp_conn_ == nullptr || !dmsdp_conn_->remote_host.has_value()) {
    throw common::StateError("没有业务 20 连接");
  }
  const std::string host = dmsdp_conn_->remote_host.value();
  hisight_host_ = host;
  hisight_port_ = port;
  hisight_ = layers_->hisight(session_key_.value(), sink_);
  wipe_key(); // dmsdp 与 hisight 都已拿到自己的副本
  SessionEvent event = make_event(SessionEventKind::PROJECTION_REQUESTED);
  event.port = port;
  out.add(event);
  hisight_control_ = connect(SessionChannel::HISIGHT_CONTROL, host, port, out);
}

void ReceiverSession::handle_hisight(const HiSightOutputs& outputs, Out& out) {
  for (const HiSightOutput& output : outputs) {
    if (ended_) return;
    if (const auto* send = std::get_if<HiSightSend>(&output)) {
      write(hisight_endpoint(send->channel), send->bytes, out);
    } else if (const auto* connect_action = std::get_if<HiSightConnect>(&output)) {
      if (connect_action->channel == HiSightChannel::VIDEO) {
        if (video_ == nullptr) {
          video_ = connect(SessionChannel::VIDEO, hisight_host_, connect_action->port, out);
        }
      } else if (connect_action->channel == HiSightChannel::REMOTE_CONTROL) {
        if (remote_ == nullptr) {
          if (video_ != nullptr && video_->state == State::OPEN) {
            remote_ = connect(SessionChannel::REMOTE_CONTROL, hisight_host_, connect_action->port, out);
          } else {
            pending_remote_port_ = connect_action->port;
          }
        }
      } else {
        diag(SessionLayer::HISIGHT, "忽略投屏层对控制连接的连接请求", out);
      }
    } else if (const auto* negotiated = std::get_if<HiSightStreamNegotiated>(&output)) {
      VideoParameters params;
      params.width = negotiated->width;
      params.height = negotiated->height;
      params.fps = negotiated->fps;
      params.touch_input = negotiated->touch_input;
      params.key_input = negotiated->key_input;
      params.text_input = negotiated->text_input;
      video_parameters_ = params;
      SessionEvent event = make_event(SessionEventKind::VIDEO_NEGOTIATED);
      event.video = params;
      out.add(event);
    } else if (std::holds_alternative<HiSightPlayAccepted>(output)) {
      play_accepted_ = true;
      out.add(make_event(SessionEventKind::PLAY_ACCEPTED));
    } else if (std::holds_alternative<HiSightCloseAll>(output)) {
      close(hisight_control_, out);
      close(video_, out);
      close(remote_, out);
    } else if (const auto* note = std::get_if<HiSightNote>(&output)) {
      diag(SessionLayer::HISIGHT, note->text, out);
    } else if (const auto* ended = std::get_if<HiSightEnded>(&output)) {
      hisight_ended_ = true;
      finish(EndReason{EndReasonKind::PROJECTION_ENDED, SessionLayer::HISIGHT,
                       SessionChannel::HISIGHT_CONTROL, ended->reason},
             out);
    }
  }
}

void ReceiverSession::feed_video(const std::uint8_t* data, std::size_t offset, std::size_t length,
                                 Out& out) {
  if (hisight_ == nullptr) return;
  const std::int64_t before = frames_delivered_;
  call(SessionLayer::HISIGHT, [&] {
    hisight_->feed_video(data, offset, length);
    return 0;
  });
  for (const std::string& gap : video_gaps_) {
    diag(SessionLayer::HISIGHT,
         "视频断档：" + gap + "（手机发送端拥塞时会整批丢掉普通帧），从下一帧接上，解码等关键帧", out);
  }
  video_gaps_.clear();
  if (before == 0 && frames_delivered_ > 0) {
    SessionEvent event = make_event(SessionEventKind::VIDEO_STARTED);
    if (video_parameters_.has_value()) event.video = video_parameters_;
    out.add(event);
  }
}

void ReceiverSession::on_hisight_control_closed(Out& out) {
  if (play_accepted_ && video_ != nullptr && video_->state == State::OPEN) {
    diag(SessionLayer::SESSION, "投屏控制连接被手机关闭，视频还在推流，继续接收到视频连接结束", out);
    return;
  }
  if (hisight_ != nullptr) {
    handle_hisight(call(SessionLayer::HISIGHT, [&] { return hisight_->on_control_closed(); }), out);
  }
}

ReceiverSession::Endpoint* ReceiverSession::hisight_endpoint(HiSightChannel channel) const {
  switch (channel) {
  case HiSightChannel::CONTROL:
    return hisight_control_;
  case HiSightChannel::VIDEO:
    return video_;
  case HiSightChannel::REMOTE_CONTROL:
    return remote_;
  }
  return nullptr;
}

// ── 结束

void ReceiverSession::finish(const EndReason& reason, Out& out) {
  if (ended_) return;
  ended_ = true;
  if (hisight_ != nullptr && !hisight_ended_) {
    hisight_ended_ = true;
    // 投屏层自己判断还能不能发 TEARDOWN；发不出去的写会被丢掉。
    for (const HiSightOutput& output : quietly<HiSightOutput>([&] { return hisight_->shutdown(); })) {
      if (const auto* send = std::get_if<HiSightSend>(&output)) {
        write(hisight_endpoint(send->channel), send->bytes, out);
      } else if (const auto* note = std::get_if<HiSightNote>(&output)) {
        diag(SessionLayer::HISIGHT, note->text, out);
      }
    }
  }
  if (dmsdp_ != nullptr) {
    for (const dmsdp::DmsdpOutput& output : quietly<dmsdp::DmsdpOutput>([&] {
           return dmsdp_->close();
         })) {
      if (const auto* send = std::get_if<dmsdp::SendAction>(&output)) {
        write(dmsdp_endpoint(send->channel), send->bytes, out);
      }
    }
  }
  Endpoint* order[] = {
      hisight_control_, video_,       remote_,       keep_alive_, dmsdp_control_,
      dmsdp_control_listener_, dmsdp_conn_, dmsdp_listener_, auth_conn_,  auth_listener_,
      control_,        control_listener_};
  for (Endpoint* ep : order) close(ep, out);
  wipe_key();
  pending_auth_requests_.clear();
  pending_dmsdp_requests_.clear();
  SessionEvent event = make_event(SessionEventKind::ENDED);
  event.reason = reason;
  event.layer = reason.layer;
  out.add(event);
}

// ── 工具

ReceiverSession::Endpoint* ReceiverSession::new_endpoint(SessionChannel channel, Kind kind) {
  const int id = ids_->next();
  auto inserted = endpoints_.emplace(id, Endpoint{});
  Endpoint& ep = inserted.first->second;
  ep.id = id;
  ep.channel = channel;
  ep.kind = kind;
  return &ep;
}

ReceiverSession::Endpoint* ReceiverSession::listen(SessionChannel channel, const std::string& host,
                                                 int port,
                                                 std::optional<std::string> require_local,
                                                 Out& out) {
  Endpoint* listener = new_endpoint(channel, Kind::LISTENER);
  Endpoint* accepted = new_endpoint(channel, Kind::TCP);
  listener->accept = accepted;
  ListenAction action;
  action.id = listener->id;
  action.channel = channel;
  action.host = host;
  action.port = port;
  action.accept_id = accepted->id;
  action.require_local_host = std::move(require_local);
  out.add(std::move(action));
  return listener;
}

ReceiverSession::Endpoint* ReceiverSession::connect(SessionChannel channel, const std::string& host,
                                                   int port, Out& out) {
  Endpoint* ep = new_endpoint(channel, Kind::TCP);
  ep->remote_host = host;
  ConnectAction action;
  action.id = ep->id;
  action.channel = channel;
  action.host = host;
  action.port = port;
  out.add(std::move(action));
  return ep;
}

void ReceiverSession::write(Endpoint* ep, const Bytes& bytes, Out& out) {
  // 只往已建立、没关闭的连接写；连接已经没了的写直接丢掉（例如对端先关了连接之后的 TEARDOWN）。
  if (ep == nullptr || ep->state != State::OPEN) return;
  WriteAction action;
  action.id = ep->id;
  action.bytes = bytes;
  out.add(std::move(action));
}

void ReceiverSession::close(Endpoint* ep, Out& out) {
  if (ep == nullptr || ep->state == State::CLOSED) return;
  ep->state = State::CLOSED;
  out.add(CloseAction{ep->id});
}

void ReceiverSession::diag(SessionLayer layer, const std::string& message, Out& out) {
  SessionEvent event = make_event(SessionEventKind::DIAGNOSTIC);
  event.layer = layer;
  event.text = message;
  out.add(event);
}

void ReceiverSession::wipe_key() {
  if (session_key_.has_value()) {
    std::fill(session_key_->begin(), session_key_->end(), 0);
    session_key_.reset();
  }
}

std::string ReceiverSession::to_string() const {
  return "ReceiverSession(已结束=" + std::string(ended_ ? "true" : "false") +
         ", 认证=" + std::string(auth_succeeded_ ? "true" : "false") +
         ", 投屏=" + std::string(hisight_ != nullptr ? "true" : "false") +
         ", 帧=" + std::to_string(frames_delivered_) + ")";
}

SessionOutputs ReceiverSession::send_input(const HiSightInput& input) {
  if (!hisight_active()) return {}; // 没在投屏：丢掉（界面可能比会话快一步）
  return guarded([&](Out& out) {
    handle_hisight(call(SessionLayer::HISIGHT, [&] { return hisight_->send_input(input); }), out);
  });
}

SessionOutputs ReceiverSession::release_inputs() {
  if (!hisight_active()) return {};
  return guarded([&](Out& out) {
    handle_hisight(call(SessionLayer::HISIGHT, [&] { return hisight_->release_inputs(); }), out);
  });
}

} // namespace hicar7::session
