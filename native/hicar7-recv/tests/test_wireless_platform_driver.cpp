// SPDX-License-Identifier: GPL-3.0-only
// 动作驱动器的测试：起网成功→回报会话；起网失败→如实记原因且**不回报就绪**；收网→停；其它动作原样交回。
#include "session/wireless_platform_driver.h"

#include "check.h"
#include "net/ap_process.h"

#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using hicar7::net::ApLaunchResult;
using hicar7::net::ApLauncher;
using hicar7::net::HostapdManager;
using hicar7::session::WifiNetwork;
using hicar7::session::WifiNetworkPlatform;
using hicar7::session::WifiNetworkPlan;
using hicar7::session::WifiNetworkSink;
using hicar7::session::WirelessAction;
using hicar7::session::WirelessOutputs;
using hicar7::session::WirelessPlatformDriver;
using hicar7::session::StartWifiNetwork;
using hicar7::session::StopWifiNetwork;

namespace {

struct FakeLauncher : public ApLauncher {
  int launched = 0;
  int terminate_calls = 0;
  bool is_running = false;
  int next_pid = 9000;
  ApLaunchResult launch(const std::string&, const std::string&) override {
    launched += 1;
    ApLaunchResult result;
    if (next_pid <= 0) {
      result.error = "假的起网失败";
      return result;
    }
    result.pid = next_pid;
    is_running = true;
    return result;
  }
  void terminate() override {
    terminate_calls += 1;
    is_running = false;
  }
  bool running() const override { return is_running; }
};

struct FakeSink : public WifiNetworkSink {
  int calls = 0;
  int last_id = -1;
  WifiNetwork last_network;
  WirelessOutputs on_wifi_network_ready(int id, const WifiNetwork& network,
                                        std::int64_t) override {
    calls += 1;
    last_id = id;
    last_network = network;
    return {};
  }
};

WifiNetworkPlan plan() {
  WifiNetworkPlan p;
  p.interface = "wlan0";
  p.ssid = "HiCar-1";
  p.passphrase = "12345678";
  p.frequency_mhz = 2412;
  p.local_ip = "192.168.66.1";
  p.bssid = "aa:bb:cc:dd:ee:ff";
  return p;
}

std::string make_temp_dir() {
  const std::string path =
      "/tmp/hicar7-drv-" + std::to_string(::getpid()) + "-" + std::to_string(rand());
  return std::system(("mkdir -p " + path).c_str()) == 0 ? path : std::string();
}

/** 驱动器用例只关心"动作→起网→回报"的流转，不关心护栏：给它一个**放行**的钩子
    （护栏由 test_wifi_radio_guard.cpp 与 test_wifi_network_platform.cpp 的两条用例覆盖）。 */
WifiNetworkPlatform::RadioCheck allow_radio() {
  return [](const hicar7::net::RadioFacts&) {
    hicar7::net::GuardDecision allowed;
    allowed.ok = true;
    return allowed;
  };
}

} // namespace

/* 整合用例：会话请求起网 ⇒ **真的**走 connman 共享热点（A 方案）⇒ 网络就绪；收网 ⇒ 真的 tether off。
   为什么值得单独测：起网后端从 hostapd 换成 connman 之后，"驱动 → 平台 → 外部命令"这条链
   只有在**真平台 + 假执行器**组合下才被覆盖（其余用例各层单独覆盖）。 */
struct FakeTetherRunner : public hicar7::net::CommandRunner {
  std::vector<hicar7::net::Command> seen;
  bool already_on = false;

  hicar7::net::CommandResult run(const hicar7::net::Command& command) override {
    seen.push_back(command);
    hicar7::net::CommandResult result;
    if (command.args.size() == 1 && command.args[0] == "tether") {   // 读状态
      result.exit_code = 0;
      result.output = already_on ? "wifi: on\n" : "wifi: off\n";
      return result;
    }
    result.exit_code = 0;   // on / off 都成功
    return result;
  }

  bool issued_tether_on() const {
    for (const auto& c : seen) {
      if (c.args.size() == 5 && c.args[0] == "tether" && c.args[1] == "wifi" && c.args[2] == "on") {
        return true;
      }
    }
    return false;
  }
  bool issued_tether_off() const {
    for (const auto& c : seen) {
      if (c.args.size() == 3 && c.args[0] == "tether" && c.args[2] == "off") return true;
    }
    return false;
  }
};

HICAR7_TEST(driver_uses_connman_tether_and_stops_it) {
  FakeLauncher launcher;
  FakeTetherRunner tether;
  const std::string dir = "/tmp/hicar7-driver-tether";
  HostapdManager manager(launcher, dir);
  WifiNetworkPlatform platform(manager, plan(), tether, allow_radio());
  FakeSink sink;
  WirelessPlatformDriver driver(platform, sink);

  const WirelessPlatformDriver::Applied started = driver.apply({StartWifiNetwork{21}}, 1000);
  (void)started;
  CHECK_TRUE(driver.network_up());
  CHECK_TRUE(tether.issued_tether_on());     // 真的下发了 connman 起热点命令
  CHECK_EQ(launcher.launched, 0);            // 没有去拉 hostapd

  const WirelessPlatformDriver::Applied stopped = driver.apply({StopWifiNetwork{21}}, 2000);
  (void)stopped;
  CHECK_TRUE(!driver.network_up());
  CHECK_TRUE(tether.issued_tether_off());    // 收网真的关掉了共享热点（"不弄坏" 的一环）
}

HICAR7_TEST(driver_reports_the_network_after_start_succeeds) {
  FakeLauncher launcher;
  const std::string dir = make_temp_dir();
  CHECK_TRUE(!dir.empty());
  HostapdManager manager(launcher, dir);
  WifiNetworkPlatform platform(manager, plan(), allow_radio());
  FakeSink sink;
  WirelessPlatformDriver driver(platform, sink);

  std::vector<WirelessAction> actions{StartWifiNetwork{7}};
  const WirelessPlatformDriver::Applied applied = driver.apply(actions, 1000);

  CHECK_EQ(sink.calls, 1);
  CHECK_EQ(sink.last_id, 7);
  CHECK_EQ(sink.last_network.ssid, std::string("HiCar-1"));
  CHECK_EQ(sink.last_network.local_ip, std::string("192.168.66.1"));
  CHECK_TRUE(driver.network_up());
  CHECK_EQ(driver.current_id(), 7);
  CHECK_TRUE(driver.last_error().empty());
  CHECK_EQ(applied.rest.size(), std::size_t{0});
  std::remove(platform.config_path().c_str());
}

HICAR7_TEST(driver_does_not_report_when_start_fails) {
  FakeLauncher launcher;
  launcher.next_pid = 0;                     // 起网失败
  const std::string dir = make_temp_dir();
  HostapdManager manager(launcher, dir);
  WifiNetworkPlatform platform(manager, plan(), allow_radio());
  FakeSink sink;
  WirelessPlatformDriver driver(platform, sink);

  std::vector<WirelessAction> actions{StartWifiNetwork{3}};
  driver.apply(actions, 1000);

  CHECK_EQ(sink.calls, 0);                    // **没有**回报"网络就绪"
  CHECK_TRUE(!driver.network_up());
  CHECK_EQ(driver.last_error(), std::string("假的起网失败"));
  std::remove(platform.config_path().c_str());
}

HICAR7_TEST(driver_stops_the_network_and_forwards_other_actions) {
  FakeLauncher launcher;
  const std::string dir = make_temp_dir();
  HostapdManager manager(launcher, dir);
  WifiNetworkPlatform platform(manager, plan(), allow_radio());
  FakeSink sink;
  WirelessPlatformDriver driver(platform, sink);

  driver.apply({StartWifiNetwork{5}}, 1000);
  CHECK_TRUE(driver.network_up());

  const WirelessPlatformDriver::Applied stopped = driver.apply({StopWifiNetwork{5}}, 2000);
  CHECK_EQ(launcher.terminate_calls, 1);
  CHECK_TRUE(!driver.network_up());
  CHECK_EQ(driver.current_id(), -1);
  CHECK_EQ(stopped.rest.size(), std::size_t{0});

  /* 其它动作原样交回：用一个**起网/收网之外**的动作（ConnectRfcomm 的字段由调用方填） */
  hicar7::session::ConnectRfcomm other;
  const WirelessPlatformDriver::Applied passthrough = driver.apply({WirelessAction{other}}, 3000);
  CHECK_EQ(passthrough.rest.size(), std::size_t{1});
  CHECK_TRUE(std::holds_alternative<hicar7::session::ConnectRfcomm>(passthrough.rest[0]));
  std::remove(platform.config_path().c_str());
}

/* 桥的平台回调是**逐条**输出（WirelessRunnerBridge::Platform = void(const WirelessOutput&)），
   所以驱动必须能"一次只喂一条动作"地工作。这里把这种用法钉住。 */
HICAR7_TEST(driver_works_one_action_at_a_time_like_the_bridge_callback) {
  FakeLauncher launcher;
  const std::string dir = make_temp_dir();
  CHECK_TRUE(!dir.empty());
  HostapdManager manager(launcher, dir);
  WifiNetworkPlatform platform(manager, plan(), allow_radio());
  FakeSink sink;
  WirelessPlatformDriver driver(platform, sink);

  /* 逐条喂（模拟桥回调）：起网 */
  const WirelessPlatformDriver::Applied started = driver.apply({StartWifiNetwork{11}}, 100);
  CHECK_TRUE(driver.network_up());
  CHECK_EQ(sink.calls, 1);
  CHECK_EQ(started.outputs.size(), std::size_t{0});   // 假 sink 不产出输出
  CHECK_EQ(started.rest.size(), std::size_t{0});

  /* 逐条喂：收网 */
  driver.apply({StopWifiNetwork{11}}, 200);
  CHECK_TRUE(!driver.network_up());
  CHECK_EQ(launcher.terminate_calls, 1);

  /* 逐条喂一个"不是起网/收网"的动作：应原样交回 */
  const WirelessPlatformDriver::Applied other =
      driver.apply({WirelessAction{hicar7::session::ConnectRfcomm{}}}, 300);
  CHECK_EQ(other.rest.size(), std::size_t{1});
}