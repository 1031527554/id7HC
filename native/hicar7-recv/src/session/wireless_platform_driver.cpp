// SPDX-License-Identifier: GPL-3.0-only
#include "session/wireless_platform_driver.h"

#include "session/wireless_session.h"

namespace hicar7::session {

WirelessOutputs SessionWifiNetworkSink::on_wifi_network_ready(int id, const WifiNetwork& network,
                                                             std::int64_t now_millis) {
  return session_->on_wifi_network_ready(id, network, now_millis);
}

WirelessPlatformDriver::WirelessPlatformDriver(WifiNetworkPlatform& platform, WifiNetworkSink& sink)
    : platform_(platform), sink_(sink) {}

WirelessPlatformDriver::Applied WirelessPlatformDriver::apply(
    const std::vector<WirelessAction>& actions, std::int64_t now_millis) {
  Applied applied;
  for (const WirelessAction& action : actions) {
    if (const auto* start = std::get_if<StartWifiNetwork>(&action)) {
      const WifiNetworkPlatform::StartOutcome outcome = platform_.start();
      if (!outcome.ok) {
        /* 起不来就如实记原因，**不**回调"网络就绪"（否则手机会拿到一张连不上的网） */
        last_error_ = outcome.reason;
        last_warning_.clear();
        current_id_ = start->id;
        network_up_ = false;
        continue;
      }
      current_id_ = start->id;
      network_up_ = true;
      last_error_.clear();
      last_warning_ = outcome.warning;   // 成功但有提醒（如地址与计划值不同）也要传出去
      WirelessOutputs outputs = sink_.on_wifi_network_ready(start->id, outcome.network, now_millis);
      for (WirelessOutput& output : outputs) applied.outputs.push_back(std::move(output));
      continue;
    }
    if (std::holds_alternative<StopWifiNetwork>(action)) {
      platform_.stop();
      network_up_ = false;
      current_id_ = -1;
      continue;
    }
    /* 其余动作（RFCOMM 的 listen/connect/write/close）交回执行器 */
    applied.rest.push_back(action);
  }
  return applied;
}

} // namespace hicar7::session
