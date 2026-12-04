// SPDX-License-Identifier: GPL-3.0-only
#include "service/smoke_logic.h"

#include <string>

namespace hicar7::service {

using session::CloseAction;
using session::EndReason;
using session::EndReasonKind;
using session::ListenAction;
using session::SessionChannel;
using session::SessionEvent;
using session::SessionEventKind;
using session::SessionOutputs;
using session::WriteAction;

namespace {

SessionEvent make_event(SessionEventKind kind) {
  SessionEvent e;
  e.kind = kind;
  return e;
}

SessionEvent diagnostic(const std::string& text) {
  SessionEvent e = make_event(SessionEventKind::DIAGNOSTIC);
  e.layer = session::SessionLayer::SESSION;
  e.text = text;
  return e;
}

SessionEvent ended(EndReasonKind kind, const std::string& detail,
                   SessionChannel channel = SessionChannel::CONTROL) {
  SessionEvent e = make_event(SessionEventKind::ENDED);
  e.reason.kind = kind;
  e.reason.layer = session::SessionLayer::SESSION;
  e.reason.channel = channel;
  e.reason.detail = detail;
  return e;
}

} // namespace

SmokeLogic::SmokeLogic(std::string host, int port, Reporter reporter)
    : host_(std::move(host)), port_(port), reporter_(std::move(reporter)) {}

void SmokeLogic::report(const SessionEvent& event) {
  if (reporter_) reporter_(event);
}

SessionOutputs SmokeLogic::start(std::int64_t /*now_millis*/) {
  if (ended_) return {};
  ListenAction listen;
  listen.id = kListenId;
  listen.channel = SessionChannel::CONTROL;
  listen.host = host_;
  listen.port = port_;
  listen.accept_id = kConnectionId;
  SessionOutputs out;
  out.push_back(diagnostic("smoke 模式：只做监听与回显，没有协议层"));
  out.push_back(listen);
  return out;
}

SessionOutputs SmokeLogic::on_listening(int id, int port, std::int64_t /*now_millis*/) {
  if (ended_ || id != kListenId) return {};
  SessionEvent e = make_event(SessionEventKind::CONTROL_LISTENING);
  e.port = port;
  report(e);
  listening_reported_ = true;
  SessionOutputs out;
  out.push_back(e);
  return out;
}

SessionOutputs SmokeLogic::on_accepted(int id, const std::string& remote_host,
                                       std::int64_t /*now_millis*/) {
  if (ended_ || id != kConnectionId) return {};
  SessionEvent e = make_event(SessionEventKind::PHONE_CONNECTED);
  e.text = remote_host;
  report(e);
  // 主动打个招呼：客户端能读到字节，就证明"接受 → 写"这条链路通了。
  const std::string greeting = "hicar7-recv smoke: connected\n";
  WriteAction write;
  write.id = kConnectionId;
  write.bytes.assign(greeting.begin(), greeting.end());
  SessionOutputs out;
  out.push_back(e);
  out.push_back(write);
  return out;
}

SessionOutputs SmokeLogic::on_connected(int /*id*/, std::int64_t /*now_millis*/) { return {}; }

SessionOutputs SmokeLogic::on_data(int id, const std::uint8_t* data, std::size_t offset,
                                   std::size_t length, std::int64_t /*now_millis*/) {
  if (ended_ || id != kConnectionId) return {};
  received_bytes_ += length;
  // 回显（同样原样写回）。
  WriteAction write;
  write.id = kConnectionId;
  write.bytes.assign(data + offset, data + offset + length);
  SessionOutputs out;
  out.push_back(diagnostic("收到 " + std::to_string(length) + " 字节，回显"));
  out.push_back(write);
  return out;
}

SessionOutputs SmokeLogic::on_datagram(int id, const std::uint8_t* /*data*/, std::size_t /*offset*/,
                                       std::size_t length, std::int64_t /*now_millis*/) {
  if (ended_) return {};
  SessionOutputs out;
  out.push_back(diagnostic("忽略 UDP 数据报（id=" + std::to_string(id) + "，" +
                           std::to_string(length) + " 字节）"));
  return out;
}

SessionOutputs SmokeLogic::on_closed(int id, std::int64_t /*now_millis*/) {
  if (ended_ || id != kConnectionId) return {};
  ended_ = true;
  SessionEvent e = ended(EndReasonKind::PEER_CLOSED, "客户端关闭了连接", SessionChannel::CONTROL);
  report(e);
  SessionOutputs out;
  out.push_back(CloseAction{kListenId});
  out.push_back(e);
  return out;
}

SessionOutputs SmokeLogic::on_io_error(int id, const std::string& message,
                                       std::int64_t /*now_millis*/) {
  if (ended_) return {};
  ended_ = true;
  SessionEvent e = ended(EndReasonKind::NETWORK_ERROR, message,
                         id == kListenId ? SessionChannel::CONTROL : SessionChannel::CONTROL);
  report(e);
  SessionOutputs out;
  out.push_back(CloseAction{kListenId});
  out.push_back(CloseAction{kConnectionId});
  out.push_back(e);
  return out;
}

SessionOutputs SmokeLogic::on_tick(std::int64_t /*now_millis*/) { return {}; }

SessionOutputs SmokeLogic::stop(std::int64_t /*now_millis*/) {
  if (ended_) return {};
  ended_ = true;
  SessionEvent e = ended(EndReasonKind::LOCAL_STOP, "");
  report(e);
  SessionOutputs out;
  out.push_back(CloseAction{kConnectionId});
  out.push_back(CloseAction{kListenId});
  out.push_back(e);
  return out;
}

} // namespace hicar7::service
