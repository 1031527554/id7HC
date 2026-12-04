// SPDX-License-Identifier: GPL-3.0-only
// 控制通道取值的测试。
//
// 重点是**无线设备的端口**：手机要连的那个端口写进连接串，而车机的 input 链默认是拒绝的。
// 上游行为是"系统分配（随机）"，那在车上会被防火墙挡掉；所以端口必须能固定成放行端口（如 41000）。
#include "session/control_link.h"

#include "check.h"
#include "common/bytes.h"
#include "nearby/nearby_session.h"

#include <string>

using hicar7::session::ControlLink;

namespace {

hicar7::common::Bytes session_key() { return hicar7::common::Bytes{0x11, 0x22, 0x33, 0x44}; }

} // namespace

HICAR7_TEST(control_link_wifi_uses_the_configured_port) {
  const ControlLink link = ControlLink::wifi("192.168.66.1", session_key(), std::nullopt, 41000);
  CHECK_EQ(link.port, 41000);                                  // 指定的放行端口
  CHECK_EQ(link.bind_host, std::string("192.168.66.1"));        // 绑车机在 AP 上的地址
  CHECK_EQ(link.channel, hicar7::nearby::NearbySession::CHANNEL_WIFI);
  CHECK_TRUE(link.pre_authenticated());                         // 认证已在蓝牙上做完
  CHECK_TRUE(!link.require_local_host.has_value());             // 无线不做本机地址筛选
}

HICAR7_TEST(control_link_wifi_defaults_to_a_system_assigned_port) {
  const ControlLink link = ControlLink::wifi("192.168.66.1", session_key());
  CHECK_EQ(link.port, 0);                                       // 0 = 系统分配（上游行为不变）
}

HICAR7_TEST(control_link_wifi_keeps_the_phone_version) {
  const ControlLink link =
      ControlLink::wifi("192.168.66.1", session_key(), std::string("5.0.0"), 41000);
  CHECK_TRUE(link.phone_version.has_value());
  if (link.phone_version.has_value()) CHECK_EQ(*link.phone_version, std::string("5.0.0"));
}
