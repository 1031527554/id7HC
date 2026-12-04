// SPDX-License-Identifier: GPL-3.0-only
// 开热点护栏的用例：**每一条拒绝理由都要有**（宁可这一轮不做，也不破坏原生 Wi-Fi/CarPlay），
// 以及"确实空着"时允许开。事实全部注入，不依赖真机。
#include "net/wifi_radio_guard.h"

#include "check.h"

#include <string>

using hicar7::net::check_wifi_radio;
using hicar7::net::RadioFacts;
using hicar7::net::wifi_start_error_code;

namespace {

RadioFacts clean() {
  RadioFacts facts;
  facts.interface = "wlan1";          // 一块"空着"的网卡
  facts.interface_exists = true;
  facts.planned_car_ip = "192.168.77.1";
  facts.uplink_ip = "192.168.43.6";   // 车机上行在别的网段（M0 实测那次是 192.168.43.6）
  return facts;
}

} // namespace

HICAR7_TEST(radio_guard_allows_a_free_interface) {
  const auto decision = check_wifi_radio(clean());
  CHECK_TRUE(decision.ok);
  CHECK_TRUE(decision.reason.empty());
}

HICAR7_TEST(radio_guard_refuses_a_missing_interface) {
  RadioFacts facts = clean();
  facts.interface_exists = false;
  CHECK_TRUE(!check_wifi_radio(facts).ok);

  RadioFacts empty = clean();
  empty.interface.clear();
  CHECK_TRUE(!check_wifi_radio(empty).ok);
}

HICAR7_TEST(radio_guard_refuses_the_bridge_member) {
  /* 车机的 Wi-Fi 栈把网卡接进 wlan_bridge —— 这是最该拒绝的一种 */
  RadioFacts facts = clean();
  facts.is_bridge_member = true;
  const auto decision = check_wifi_radio(facts);
  CHECK_TRUE(!decision.ok);
  CHECK_TRUE(decision.reason.find("桥") != std::string::npos);
}

HICAR7_TEST(radio_guard_refuses_the_default_uplink) {
  RadioFacts facts = clean();
  facts.is_default_uplink = true;
  const auto decision = check_wifi_radio(facts);
  CHECK_TRUE(!decision.ok);
  CHECK_TRUE(decision.reason.find("默认上行") != std::string::npos);
}

HICAR7_TEST(radio_guard_refuses_when_a_foreign_hostapd_runs) {
  RadioFacts facts = clean();
  facts.foreign_hostapd = true;
  const auto decision = check_wifi_radio(facts);
  CHECK_TRUE(!decision.ok);
  CHECK_TRUE(decision.reason.find("hostapd") != std::string::npos);
}

HICAR7_TEST(radio_guard_refuses_while_carplay_runs) {
  RadioFacts facts = clean();
  facts.carplay_process = true;
  const auto decision = check_wifi_radio(facts);
  CHECK_TRUE(!decision.ok);
  CHECK_TRUE(decision.reason.find("carplay") != std::string::npos);
}

HICAR7_TEST(radio_guard_refuses_a_subnet_collision_with_the_uplink) {
  RadioFacts facts = clean();
  facts.planned_car_ip = "192.168.43.1";   // 与上行 192.168.43.6 同网段
  const auto decision = check_wifi_radio(facts);
  CHECK_TRUE(!decision.ok);
  CHECK_TRUE(decision.reason.find("撞车") != std::string::npos);
}

HICAR7_TEST(wifi_start_error_code_maps_each_family) {
  using hicar7::net::wifi_start_error_code;
  /* 无线电被别人占着 —— 这一族必须都归成 WIFI BUSY（屏幕只画 ASCII，中文原因进日志） */
  CHECK_EQ(std::string(wifi_start_error_code("不在 wlan0 上开热点：这块网卡是桥的成员（…）")),
           std::string("WIFI BUSY"));
  CHECK_EQ(std::string(wifi_start_error_code("不在 wlan0 上开热点：这块网卡是车机当前的默认上行：…")),
           std::string("WIFI BUSY"));
  CHECK_EQ(std::string(wifi_start_error_code("不在 wlan0 上开热点：车机上已经有别的 hostapd 在跑…")),
           std::string("WIFI BUSY"));
  CHECK_EQ(std::string(wifi_start_error_code("不在 wlan0 上开热点：车机上有 carplay 进程在跑…")),
           std::string("WIFI BUSY"));
  /* 其它族 */
  CHECK_EQ(std::string(wifi_start_error_code("不在 wlan0 上开热点：网卡不存在（或没指定）：wlan0")),
           std::string("WIFI IFACE"));
  CHECK_EQ(std::string(wifi_start_error_code("我们打算用的网段 192.168.43.0/24 与车机上行…撞车")),
           std::string("WIFI SUBNET"));
  CHECK_EQ(std::string(wifi_start_error_code("网络名不能为空")), std::string("WIFI CONFIG"));
  CHECK_EQ(std::string(wifi_start_error_code("假的起网失败")), std::string("WIFI FAILED"));
}

HICAR7_TEST(radio_guard_refuses_a_native_p2p_interface) {
  /* 车上实测有 p2p-wlan0-0/1（原生 Wi-Fi 栈创建的组接口）：默认不碰 */
  RadioFacts facts = clean();
  facts.interface = "p2p-wlan0-0";
  facts.is_p2p_interface = true;
  const auto decision = check_wifi_radio(facts);
  CHECK_TRUE(!decision.ok);
  CHECK_TRUE(decision.reason.find("p2p") != std::string::npos);
}

HICAR7_TEST(every_guard_refusal_is_recognized_by_the_code_mapping) {
  /* 把**护栏真实产出的拒绝原因**喂给短码映射：每条都必须归到预期短码。
     这样"改了护栏文案却忘了改映射"（`carplay` 大小写那次）会被自动抓住，而不是等上车才发现。 */
  struct Case {
    RadioFacts facts;
    const char* expected;
  };
  std::vector<Case> cases;
  {
    RadioFacts f = clean();
    f.interface_exists = false;
    cases.push_back({f, "WIFI IFACE"});
  }
  {
    RadioFacts f = clean();
    f.is_bridge_member = true;
    cases.push_back({f, "WIFI BUSY"});
  }
  {
    RadioFacts f = clean();
    f.is_default_uplink = true;
    cases.push_back({f, "WIFI BUSY"});
  }
  {
    RadioFacts f = clean();
    f.interface = "p2p-wlan0-0";
    f.is_p2p_interface = true;
    cases.push_back({f, "WIFI BUSY"});
  }
  {
    RadioFacts f = clean();
    f.foreign_hostapd = true;
    cases.push_back({f, "WIFI BUSY"});
  }
  {
    RadioFacts f = clean();
    f.carplay_process = true;
    cases.push_back({f, "WIFI BUSY"});
  }
  {
    RadioFacts f = clean();
    f.planned_car_ip = "192.168.43.1";
    cases.push_back({f, "WIFI SUBNET"});
  }

  for (const Case& item : cases) {
    const auto decision = check_wifi_radio(item.facts);
    CHECK_TRUE(!decision.ok);
    const std::string code = wifi_start_error_code(decision.reason);
    CHECK_TRUE(code != "WIFI FAILED");          // 兜底码 = 映射没认出护栏的话
    CHECK_EQ(code, std::string(item.expected));
  }
}

HICAR7_TEST(radio_guard_refuses_when_carplay_is_detected_without_a_process_name) {
  /* 真车实测：`systemctl is-active carplay` = active，但 `ps` 里没有 carplay 进程名
     ⇒ 必须靠 cgroup 标记兜住这个漏判 */
  RadioFacts facts = clean();
  facts.carplay_unit_marker = true;
  const auto decision = check_wifi_radio(facts);
  CHECK_TRUE(!decision.ok);
  CHECK_TRUE(decision.reason.find("carplay") != std::string::npos);
  CHECK_EQ(std::string(wifi_start_error_code(decision.reason)), std::string("WIFI BUSY"));
}

HICAR7_TEST(radio_guard_refuses_a_dormant_interface) {
  /* 真车实测 wlan0 的 operstate 是 dormant（无线电正被原生栈占着） */
  RadioFacts facts = clean();
  facts.interface_dormant = true;
  const auto decision = check_wifi_radio(facts);
  CHECK_TRUE(!decision.ok);
  CHECK_TRUE(decision.reason.find("dormant") != std::string::npos);
  CHECK_EQ(std::string(wifi_start_error_code(decision.reason)), std::string("WIFI BUSY"));
}

HICAR7_TEST(radio_guard_hard_conditions_stay_hard_even_with_takeover) {
  /* 车主的要求是"允许互斥，但**不能弄坏** CarPlay" ⇒ 真会拆掉原生栈的条件**永远**拒绝 */
  {
    RadioFacts f = clean();
    f.is_bridge_member = true;
    f.takeover_allowed = true;
    CHECK_TRUE(!check_wifi_radio(f).ok);
  }
  {
    RadioFacts f = clean();
    f.is_default_uplink = true;
    f.takeover_allowed = true;
    CHECK_TRUE(!check_wifi_radio(f).ok);
  }
  {
    RadioFacts f = clean();
    f.planned_car_ip = "192.168.43.1";   // 与上行同网段
    f.takeover_allowed = true;
    CHECK_TRUE(!check_wifi_radio(f).ok);
  }
}

HICAR7_TEST(radio_guard_soft_conditions_pass_with_takeover_and_warn) {
  /* 软条件（CarPlay 守护进程 / dormant / 外部 hostapd / p2p）：显式接管时放行，但要留一条警告 */
  RadioFacts f = clean();
  f.carplay_unit_marker = true;
  f.interface_dormant = true;
  f.foreign_hostapd = true;
  f.takeover_allowed = true;
  const auto decision = check_wifi_radio(f);
  CHECK_TRUE(decision.ok);
  CHECK_TRUE(decision.reason.empty());
  CHECK_TRUE(decision.warning.find("接管") != std::string::npos);
  CHECK_TRUE(decision.warning.find("恢复") != std::string::npos);   // 用完要恢复
}

HICAR7_TEST(radio_guard_refuses_while_a_phone_session_is_live) {
  /* 有手机正连着（mgu-uplink 有 device）：默认不抢；显式接管才放行，并再提醒一次 */
  RadioFacts f = clean();
  f.phone_session_live = true;
  CHECK_TRUE(!check_wifi_radio(f).ok);

  RadioFacts g = clean();
  g.phone_session_live = true;
  g.takeover_allowed = true;
  const auto decision = check_wifi_radio(g);
  CHECK_TRUE(decision.ok);
  CHECK_TRUE(decision.warning.find("打断") != std::string::npos);
}

HICAR7_TEST(radio_guard_bridge_and_uplink_take_priority_over_later_rules) {
  /* 规则顺序固定：桥成员先于"外部 hostapd"报出来，便于一眼看出真正原因 */
  RadioFacts facts = clean();
  facts.is_bridge_member = true;
  facts.foreign_hostapd = true;
  facts.carplay_process = true;
  const auto decision = check_wifi_radio(facts);
  CHECK_TRUE(!decision.ok);
  CHECK_TRUE(decision.reason.find("桥") != std::string::npos);
}
