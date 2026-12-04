// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/session/ControlLink.kt：ReceiverSession 的控制通道从哪来、
// 认证是否已经做完。
//
//   · 有线：控制监听开在 carInfo 里的端口（通道 6），手机在控制通道上请求业务 19 做认证。
//   · 无线 WiFi 阶段：控制监听开在车机 WiFi 地址上（通道 3），端口由 ControlListening 事件交出、
//     写进连接串；认证已经在蓝牙上做完，会话密钥直接交给编排器，手机不会再请求业务 19。
//     **端口可指定**：0 = 系统分配（上游行为）；车上固定成防火墙放行的端口（如 41000），
//     否则手机要连的是一个随机端口，会被默认拒绝的 input 链挡掉。
#pragma once

#include <optional>
#include <string>

#include "common/bytes.h"

namespace hicar7::session {

class ReceiverConfig;

struct ControlLink {
  // 控制通道的通道号，也是业务 20 请求里应有的通道号。
  int channel = 0;
  std::string bind_host;
  // 0 表示由系统分配。
  int port = 0;
  // 见 ListenAction.require_local_host。
  std::optional<std::string> require_local_host;
  // 有值 = 认证已在别处（蓝牙上）做完；有线为空。
  std::optional<common::Bytes> session_key;
  // 无线时蓝牙认证里手机报的 HiCar 版本（有线时由编排器自己的认证得到，这里为空）。
  std::optional<std::string> phone_version;

  bool pre_authenticated() const { return session_key.has_value(); }

  // 有线：通道 6、配置里的控制端口；通配监听时只接受连到车机 IP 的连接（经 USB 网卡进来的）。
  static ControlLink wired(const ReceiverConfig& config);

  // 无线 WiFi 阶段：通道 3、车机 WiFi 地址、端口取 port（0 = 系统分配）、不做本机地址筛选。
  // session_key 会被复制进会话，调用方自己那份由调用方清零。
  static ControlLink wifi(std::string local_ip, common::Bytes session_key,
                          std::optional<std::string> phone_version = std::nullopt, int port = 0);

  std::string describe() const;
};

} // namespace hicar7::session
