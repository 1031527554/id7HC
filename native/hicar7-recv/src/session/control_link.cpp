// SPDX-License-Identifier: GPL-3.0-only
#include "session/control_link.h"

#include <utility>

#include "nearby/nearby_session.h"
#include "session/receiver_config.h"

namespace hicar7::session {

ControlLink ControlLink::wired(const ReceiverConfig& config) {
  // 通配监听时只接受连到车机 IP 的连接（经 USB 网卡进来的）；绑了具体地址就不用再筛。
  const bool filter = config.control_bind_host() == ReceiverConfig::WILDCARD() && config.control_local_filter();
  ControlLink link;
  link.channel = nearby::NearbySession::CHANNEL_USB;
  link.bind_host = config.control_bind_host();
  link.port = config.control_port();
  if (filter) link.require_local_host = config.local_ip();
  return link;
}

ControlLink ControlLink::wifi(std::string local_ip, common::Bytes session_key,
                              std::optional<std::string> phone_version, int port) {
  ControlLink link;
  link.channel = nearby::NearbySession::CHANNEL_WIFI;
  link.bind_host = std::move(local_ip);
  link.port = port;   // 0 = 系统分配；车上用放行端口（见 control_link.h 的说明）
  link.require_local_host = std::nullopt;
  link.session_key = std::move(session_key);
  link.phone_version = std::move(phone_version);
  return link;
}

std::string ControlLink::describe() const {
  return "ControlLink(通道 " + std::to_string(channel) + ", " + bind_host + ":" + std::to_string(port) + ")";
}

} // namespace hicar7::session
