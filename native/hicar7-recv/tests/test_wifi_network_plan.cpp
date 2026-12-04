// SPDX-License-Identifier: GPL-3.0-only
// 起网 plan 拼装的测试：配置面错就早失败；系统面（BSSID/车机 IP）**现读**，
// 读不到就失败并给原因——绝不编值。用回环网卡做确定判据。
#include "session/wifi_network_platform.h"

#include "check.h"
#include "net/interface_info.h"

#include <string>

using hicar7::session::build_wifi_network_plan;
using hicar7::session::WifiNetworkPlatform;
using hicar7::session::WifiNetworkPlan;
using hicar7::session::WifiPlanInputs;

namespace {

WifiPlanInputs inputs_on_loopback() {
  WifiPlanInputs in;
  in.interface = "lo";                 // 回环：MAC 全零、IPv4 127.0.0.1，判据确定
  in.ssid = "HiCar-1";
  in.passphrase = "12345678";
  in.frequency_mhz = 2412;
  return in;
}

} // namespace

HICAR7_TEST(wifi_plan_reads_bssid_and_local_ip_from_the_system) {
  const WifiPlanInputs in = inputs_on_loopback();
  WifiNetworkPlan plan;
  std::string reason;
  CHECK_TRUE(build_wifi_network_plan(in, &plan, &reason));
  CHECK_TRUE(reason.empty());
  CHECK_EQ(plan.interface, std::string("lo"));
  CHECK_EQ(plan.ssid, std::string("HiCar-1"));
  CHECK_EQ(plan.bssid, std::string("00:00:00:00:00:00"));   // 现读，不是编的
  CHECK_EQ(plan.local_ip, std::string("127.0.0.1"));        // 现读
  CHECK_EQ(plan.frequency_mhz, 2412);
  CHECK_TRUE(plan.mode == hicar7::nearby::WifiMode::Hotspot);
  /* 拼出来的 plan 能直接拿去起网（起网本身会因为拿不到 hostapd 而失败，这里只验 plan 可用） */
  CHECK_TRUE(hicar7::nearby::WifiChannels::channel_of(plan.frequency_mhz).has_value());
}

HICAR7_TEST(wifi_plan_refuses_bad_config_before_touching_the_system) {
  WifiPlanInputs bad_freq = inputs_on_loopback();
  bad_freq.frequency_mhz = 2400;
  WifiNetworkPlan plan;
  std::string reason;
  CHECK_TRUE(!build_wifi_network_plan(bad_freq, &plan, &reason));
  CHECK_TRUE(reason.find("合法信道") != std::string::npos);

  WifiPlanInputs no_ssid = inputs_on_loopback();
  no_ssid.ssid = "";
  CHECK_TRUE(!build_wifi_network_plan(no_ssid, &plan, &reason));
  CHECK_TRUE(reason.find("网络名") != std::string::npos);
}

HICAR7_TEST(wifi_plan_refuses_when_system_values_are_unavailable) {
  WifiPlanInputs missing = inputs_on_loopback();
  missing.interface = "hicar7-no-such-interface";
  WifiNetworkPlan plan;
  std::string reason;
  CHECK_TRUE(!build_wifi_network_plan(missing, &plan, &reason));
  CHECK_TRUE(reason.find("网卡不存在") != std::string::npos);
  /* 关键：**没有**返回一个"看起来合法"的 plan */
  CHECK_EQ(plan.bssid, std::string(""));
  CHECK_EQ(plan.local_ip, std::string(""));
}

/* AP 场景的正路：车机 IP **由我们指定**（起网前网卡还没有地址，现读必然拿不到） */
HICAR7_TEST(wifi_plan_uses_the_configured_car_ip_over_a_live_read) {
  WifiPlanInputs in = inputs_on_loopback();     // lo 现读是 127.0.0.1
  in.local_ip = "192.168.66.1";                 // 指定值必须胜出
  WifiNetworkPlan plan;
  std::string reason;
  CHECK_TRUE(build_wifi_network_plan(in, &plan, &reason));
  CHECK_TRUE(reason.empty());
  CHECK_EQ(plan.local_ip, std::string("192.168.66.1"));
  CHECK_EQ(plan.bssid, std::string("00:00:00:00:00:00"));   // BSSID 仍走现读
}

HICAR7_TEST(wifi_plan_rejects_a_bad_configured_car_ip) {
  WifiPlanInputs in = inputs_on_loopback();
  in.local_ip = "192.168.66";                   // 不是合法 IPv4
  WifiNetworkPlan plan;
  std::string reason;
  CHECK_TRUE(!build_wifi_network_plan(in, &plan, &reason));
  CHECK_TRUE(reason.find("IPv4") != std::string::npos);
  CHECK_EQ(plan.local_ip, std::string(""));     // 不编值
}