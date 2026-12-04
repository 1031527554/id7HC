// SPDX-License-Identifier: GPL-3.0-only
// 无线动作驱动器：把会话动作流里的**起网/收网**落到平台，并把结果回报给会话。
//
// 为什么需要它：会话会发出 `StartWifiNetwork{id}` / `StopWifiNetwork{id}`（wireless_session.cpp:768/947），
// 但此前**没有任何东西消费这两条动作**（执行器只管 socket 类动作）。本类只做这一件事：
//   StartWifiNetwork → WifiNetworkPlatform::start() → 成功则 session.on_wifi_network_ready(id, network, now)
//   StopWifiNetwork  → WifiNetworkPlatform::stop()
// 其余动作**原样交回**调用方（由执行器处理），不在这里吞掉。
//
// 会话只以窄接口出现（`WifiNetworkSink`），于是本类可以用假实现离线测；生产用它包住真会话。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "session/wifi_network_platform.h"
#include "session/wireless_output.h"

namespace hicar7::session {

class WirelessReceiverSession;

/** 会话里本类只用到的一个方法（便于注入假实现）。 */
class WifiNetworkSink {
public:
  virtual ~WifiNetworkSink() = default;
  virtual WirelessOutputs on_wifi_network_ready(int id, const WifiNetwork& network,
                                                std::int64_t now_millis) = 0;
};

/** 把真会话接成 `WifiNetworkSink`。 */
class SessionWifiNetworkSink : public WifiNetworkSink {
public:
  explicit SessionWifiNetworkSink(WirelessReceiverSession& session) : session_(&session) {}
  WirelessOutputs on_wifi_network_ready(int id, const WifiNetwork& network,
                                        std::int64_t now_millis) override;

private:
  WirelessReceiverSession* session_;
};

class WirelessPlatformDriver {
public:
  struct Applied {
    WirelessOutputs outputs;              // 起网成功后会话产出的输出
    std::vector<WirelessAction> rest;     // 非起网/收网的动作：交回给执行器
  };

  WirelessPlatformDriver(WifiNetworkPlatform& platform, WifiNetworkSink& sink);

  /** 处理一段动作里的起网/收网；失败**如实记 last_error**，且不回报"网络就绪"。 */
  Applied apply(const std::vector<WirelessAction>& actions, std::int64_t now_millis);

  bool network_up() const { return network_up_; }
  int current_id() const { return current_id_; }
  const std::string& last_error() const { return last_error_; }
  /** 起网成功但有需要提醒的事（例如"共享网地址读回值与计划值不同"）。 */
  const std::string& last_warning() const { return last_warning_; }

private:
  WifiNetworkPlatform& platform_;
  WifiNetworkSink& sink_;
  int current_id_ = -1;
  bool network_up_ = false;
  std::string last_error_;
  std::string last_warning_;
};

} // namespace hicar7::session
