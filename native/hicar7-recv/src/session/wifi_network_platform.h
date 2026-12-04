// SPDX-License-Identifier: GPL-3.0-only
// 无线起网适配器：把无线会话的动作落到 hostapd，并把**实际网络信息**回报给会话。
//
// 平台契约（已在会话里实现，见 docs/wireless-session.md）：会话发出 `StartWifiNetwork{id}` /
// `StopWifiNetwork{id}`，平台起网后回调 `on_wifi_network_ready(id, WifiNetwork)`；
// 会话再用 `WifiNetwork` 生成给手机的连接串（`PHONE_JOIN` 步）。本文件就是"动作 ↔ hostapd"这一环。
//
// 原则：**起不来就如实说**（给理由），绝不在网络没起来的时候回报一个"就绪"的网络——
// 那会让手机拿到一张连不上的网，排查起来比直接失败难得多。
#pragma once

#include <functional>
#include <string>

#include "net/ap_process.h"
#include "net/connman_tether.h"
#include "net/wifi_radio_guard.h"
#include "nearby/wifi.h"
#include "session/wireless_output.h"

namespace hicar7::session {

/** 车机侧起网要用的取值（由配置/状态提供）。 */
struct WifiNetworkPlan {
  std::string interface = "wlan0";
  std::string ssid;
  std::string passphrase;
  int frequency_mhz = 2412;
  std::string local_ip;                       // 车机在这个网络上的 IPv4（手机连它）
  std::string bssid;                          // 热点网卡的 MAC（读 /sys/class/net/<if>/address）
  std::string country_code;
  nearby::WifiMode mode = nearby::WifiMode::Hotspot;
  bool takeover_allowed = false;   // 与 WifiPlanInputs 同义：显式接管无线电
  /** 起网工具：优先 connmanctl，没有就用 busctl 直接调 connman 的 D-Bus（serve 自动判断）。 */
  net::TetherTool tether_tool = net::TetherTool::Connmanctl;
};

/** 起网输入的"配置面"：这些来自配置/命令行；**系统面**只现读 BSSID（网卡 MAC）。
    车机 IP **必须由我们指定**：无线是我们让车机开热点，起网前那块网卡还没有地址
    （协议里 carIp 本来就由车机决定，见 docs/wireless-session.md）。 */
struct WifiPlanInputs {
  std::string interface = "wlan0";
  std::string ssid;
  std::string passphrase;
  int frequency_mhz = 2412;
  std::string country_code;
  std::string local_ip;      // 车机在该网络上的地址（如 192.168.66.1）；空则回退现读
  /** 显式要求**接管无线电**（用户选择"现在用 Wi-Fi 版的 HiCar"）。
      允许互斥、但不能弄坏原生功能：软条件在接管时放行（并警告），硬条件永远拒绝。 */
  bool takeover_allowed = false;
  nearby::WifiMode mode = nearby::WifiMode::Hotspot;
};

/** 把配置面 + 系统面拼成 plan。**指定了 local_ip 就用它**（AP 场景的正路）；没指定才现读。
    任一取值拿不到就返回 false 并填 reason，绝不编造 BSSID（编出来的手机连不上）。 */
bool build_wifi_network_plan(const WifiPlanInputs& inputs, WifiNetworkPlan* out, std::string* reason);

class WifiNetworkPlatform {
public:
  /** 护栏钩子：默认用真护栏（`net::check_wifi_radio`）；测试可注入以验证"拒绝时不拉起 hostapd"。 */
  using RadioCheck = std::function<net::GuardDecision(const net::RadioFacts&)>;

  struct StartOutcome {
    bool ok = false;
    std::string reason;      // 失败原因（可直接记日志/上报）
    std::string warning;     // 成功但有需要提醒的事（例如"地址没能读回，先用计划值"）
    WifiNetwork network;     // ok=true 时有效
  };

  WifiNetworkPlatform(net::HostapdManager& manager, WifiNetworkPlan plan, RadioCheck radio_check = {});

  /** A 方案：**借用车机已有的 Wi-Fi 栈**（connman 的共享热点）起网，而不是自己拉 hostapd。
      真车实测 hostapd 不存在、connmand 常驻 ⇒ 这条路才走得通，而且收网后原生栈照旧工作。 */
  WifiNetworkPlatform(net::HostapdManager& manager, WifiNetworkPlan plan,
                      net::CommandRunner& tether_runner, RadioCheck radio_check = {});

  /** 起网。成功时 network 填好，供会话回调 on_wifi_network_ready。 */
  StartOutcome start();
  /** 收网（没起也安全）。 */
  void stop();
  bool running() const { return manager_.running(); }
  const std::string& config_path() const { return manager_.config_path(); }
  const WifiNetworkPlan& plan() const { return plan_; }

private:
  net::HostapdManager& manager_;
  WifiNetworkPlan plan_;
  RadioCheck radio_check_;
  net::CommandRunner* tether_runner_ = nullptr;   // 非空 ⇒ 走 connman 共享热点（A 方案）
};

} // namespace hicar7::session
