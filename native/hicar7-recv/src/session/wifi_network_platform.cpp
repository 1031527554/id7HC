// SPDX-License-Identifier: GPL-3.0-only
#include "session/wifi_network_platform.h"

#include <utility>

#include "net/interface_info.h"

#include "net/interface_info.h"
#include "common/ipv4_text.h"

namespace hicar7::session {

bool build_wifi_network_plan(const WifiPlanInputs& inputs, WifiNetworkPlan* out, std::string* reason) {
  if (out == nullptr) return false;
  if (reason != nullptr) reason->clear();

  /* 配置面先做静态校验：这些错了没必要去读系统 */
  if (!hicar7::nearby::WifiChannels::channel_of(inputs.frequency_mhz).has_value()) {
    if (reason != nullptr) {
      *reason = "频率不是 2.4 GHz 或 5 GHz 的合法信道：" + std::to_string(inputs.frequency_mhz);
    }
    return false;
  }
  if (inputs.ssid.empty()) {
    if (reason != nullptr) *reason = "网络名不能为空";
    return false;
  }

  /* 系统面：BSSID 是热点网卡自己的 MAC（起网前就存在，可以现读） */
  std::string mac_error;
  const std::string mac = hicar7::net::read_interface_mac(inputs.interface, &mac_error);
  if (mac.empty()) {
    if (reason != nullptr) *reason = mac_error.empty() ? "读不到热点网卡的 MAC" : mac_error;
    return false;
  }

  /* 车机 IP：**优先用指定的**。AP 场景下起网前网卡还没有地址，现读必然拿不到。 */
  std::string local_ip;
  if (!inputs.local_ip.empty()) {
    if (!hicar7::common::Ipv4Text::is_canonical(inputs.local_ip)) {
      if (reason != nullptr) *reason = "车机 IP 不是 IPv4 地址：" + inputs.local_ip;
      return false;
    }
    local_ip = inputs.local_ip;
  } else {
    const std::optional<std::string> live = hicar7::net::ipv4_of_interface(inputs.interface);
    if (!live.has_value()) {
      if (reason != nullptr) {
        *reason = "网卡 " + inputs.interface + " 上还没有 IPv4，且没有指定 --wifi-local-ip";
      }
      return false;
    }
    local_ip = *live;
  }

  WifiNetworkPlan plan;
  plan.interface = inputs.interface;
  plan.ssid = inputs.ssid;
  plan.passphrase = inputs.passphrase;
  plan.frequency_mhz = inputs.frequency_mhz;
  plan.country_code = inputs.country_code;
  plan.mode = inputs.mode;
  plan.takeover_allowed = inputs.takeover_allowed;
  plan.bssid = mac;        // 小写冒号分隔（read_interface_mac 已归一）
  plan.local_ip = local_ip;
  *out = std::move(plan);
  return true;
}

WifiNetworkPlatform::WifiNetworkPlatform(net::HostapdManager& manager, WifiNetworkPlan plan,
                                         RadioCheck radio_check)
    : manager_(manager), plan_(std::move(plan)), radio_check_(std::move(radio_check)) {}

WifiNetworkPlatform::WifiNetworkPlatform(net::HostapdManager& manager, WifiNetworkPlan plan,
                                         net::CommandRunner& tether_runner, RadioCheck radio_check)
    : manager_(manager),
      plan_(std::move(plan)),
      radio_check_(std::move(radio_check)),
      tether_runner_(&tether_runner) {}

WifiNetworkPlatform::StartOutcome WifiNetworkPlatform::start() {
  StartOutcome outcome;

  /* **先过护栏**：不与原生 Wi-Fi / 无线 CarPlay 抢无线电（见 net/wifi_radio_guard.h）。
     拒绝时**绝不拉起 hostapd** —— 宁可不做，也不拆掉车机原生的 AP/CarPlay。 */
  const net::RadioFacts facts = net::read_radio_facts(plan_.interface, plan_.local_ip);
  net::RadioFacts facts_with_intent = facts;
  facts_with_intent.takeover_allowed = plan_.takeover_allowed;
  const net::GuardDecision guard =
      radio_check_ ? radio_check_(facts) : net::check_wifi_radio(facts_with_intent);
  if (!guard.ok) {
    outcome.reason = "不在 " + plan_.interface + " 上开热点：" + guard.reason;
    return outcome;
  }

  /* 网络起来了才回报：这几个值会被原样写进给手机的连接串 */
  if (tether_runner_ != nullptr) {
    /* A 方案：让 connman 开共享热点（它自己管 AP 模式与驱动，我们只开关它的 tether） */
    net::ConnmanTetherBackend tether(*tether_runner_, plan_.tether_tool);
    const net::ConnmanTetherBackend::Result started = tether.on(plan_.ssid, plan_.passphrase);
    if (!started.ok) {
      outcome.reason = started.reason.empty() ? "connman 起热点失败（没有给出原因）" : started.reason;
      return outcome;
    }
  } else {
    net::HostapdParams params;
    params.interface = plan_.interface;
    params.ssid = plan_.ssid;
    params.passphrase = plan_.passphrase;
    params.frequency_mhz = plan_.frequency_mhz;
    params.country_code = plan_.country_code;

    const net::HostapdManager::StartResult started = manager_.start(params);
    if (!started.ok) {
      outcome.reason = started.reason.empty() ? "起网失败（没有给出原因）" : started.reason;
      return outcome;
    }
  }

  outcome.network.local_ip = plan_.local_ip;
  if (tether_runner_ != nullptr) {
    /* **connman 自己决定共享网的网段与车机地址** ⇒ 起网后必须**读回真实地址**：
       写进给手机的连接串、并且监听要绑它；用计划值蒙对是运气，蒙错手机就连不上。 */
    const std::optional<std::string> observed = hicar7::net::ipv4_of_interface(plan_.interface);
    if (observed.has_value() && !observed->empty()) {
      outcome.network.local_ip = *observed;
      if (*observed != plan_.local_ip) {
        outcome.warning = "共享网里车机的实际地址是 " + *observed + "（与计划值 " + plan_.local_ip +
                          " 不同）：以实际地址为准写进连接串与监听绑定";
      }
    } else {
      outcome.warning = "没能读回共享网里车机的地址，先用计划值 " + plan_.local_ip +
                        "（手机连不上时先查这里）";
    }
  }
  outcome.network.ssid = plan_.ssid;
  outcome.network.bssid = plan_.bssid;
  outcome.network.passphrase = plan_.passphrase;
  outcome.network.frequency_mhz = plan_.frequency_mhz;
  outcome.network.mode = plan_.mode;
  outcome.ok = true;
  return outcome;
}

void WifiNetworkPlatform::stop() {
  if (tether_runner_ != nullptr) {
    net::ConnmanTetherBackend tether(*tether_runner_, plan_.tether_tool);
    (void)tether.off();   // 收网失败也不抛：调用方按"已尽力收网"处理，日志里会有原因
    return;
  }
  manager_.stop();
}

} // namespace hicar7::session
