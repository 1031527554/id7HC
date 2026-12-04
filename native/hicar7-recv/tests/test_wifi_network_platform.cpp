// SPDX-License-Identifier: GPL-3.0-only
// 起网适配器的测试：成功时把网络信息**原样**交回会话；失败时**如实给理由**且不回报"就绪"。
#include "session/wifi_network_platform.h"

#include "check.h"
#include "net/ap_process.h"
#include "net/hostapd_config.h"

#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using hicar7::net::ApLaunchResult;
using hicar7::net::ApLauncher;
using hicar7::net::HostapdManager;
using hicar7::session::WifiNetworkPlatform;
using hicar7::session::WifiNetworkPlan;

namespace {

struct FakeLauncher : public ApLauncher {
  int launched = 0;
  int terminate_calls = 0;
  bool is_running = false;
  int next_pid = 7000;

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

/** 这些用例只关心"起网/回报/停止"的逻辑，不关心护栏：给它一个**放行**的钩子。
    （护栏本身由 test_wifi_radio_guard.cpp 与本文件的两条专门用例覆盖：
      "拒绝时不拉起 hostapd" 与 "允许时才起"。） */
WifiNetworkPlatform::RadioCheck allow_radio() {
  return [](const hicar7::net::RadioFacts&) {
    hicar7::net::GuardDecision allowed;
    allowed.ok = true;
    return allowed;
  };
}

std::string make_temp_dir() {
  const std::string path = "/tmp/hicar7-net-" + std::to_string(::getpid()) + "-" +
                           std::to_string(rand());
  return std::system(("mkdir -p " + path).c_str()) == 0 ? path : std::string();
}

std::string read_file(const std::string& path) {
  std::ifstream in(path);
  std::stringstream buffer;
  buffer << in.rdbuf();
  return buffer.str();
}

} // namespace

HICAR7_TEST(wifi_platform_reports_the_network_only_after_it_is_up) {
  FakeLauncher launcher;
  const std::string dir = make_temp_dir();
  CHECK_TRUE(!dir.empty());
  HostapdManager manager(launcher, dir);
  WifiNetworkPlatform platform(manager, plan(), allow_radio());

  const WifiNetworkPlatform::StartOutcome outcome = platform.start();
  CHECK_TRUE(outcome.ok);
  CHECK_EQ(outcome.reason, std::string(""));
  /* 这几个值会被原样写进给手机的连接串 */
  CHECK_EQ(outcome.network.local_ip, std::string("192.168.66.1"));
  CHECK_EQ(outcome.network.ssid, std::string("HiCar-1"));
  CHECK_EQ(outcome.network.bssid, std::string("aa:bb:cc:dd:ee:ff"));
  CHECK_EQ(outcome.network.passphrase, std::string("12345678"));
  CHECK_EQ(outcome.network.frequency_mhz, 2412);
  CHECK_TRUE(platform.running());
  CHECK_EQ(launcher.launched, 1);
  /* 配置真的写下去了 */
  CHECK_TRUE(read_file(platform.config_path()).find("ssid=HiCar-1\n") != std::string::npos);
  std::remove(platform.config_path().c_str());
}

HICAR7_TEST(wifi_platform_refuses_to_pretend_when_start_fails) {
  FakeLauncher launcher;
  launcher.next_pid = 0;                       // 进程起不来
  const std::string dir = make_temp_dir();
  HostapdManager manager(launcher, dir);
  WifiNetworkPlatform platform(manager, plan(), allow_radio());

  const WifiNetworkPlatform::StartOutcome outcome = platform.start();
  CHECK_TRUE(!outcome.ok);
  CHECK_EQ(outcome.reason, std::string("假的起网失败"));
  /* 关键：**没有**回报一个"就绪"的网络（否则手机会拿到一张连不上的网） */
  CHECK_EQ(outcome.network.local_ip, std::string(""));
  CHECK_EQ(outcome.network.ssid, std::string(""));
  CHECK_TRUE(!platform.running());
  std::remove(platform.config_path().c_str());
}

HICAR7_TEST(wifi_platform_rejects_bad_plan_without_launching) {
  FakeLauncher launcher;
  const std::string dir = make_temp_dir();
  HostapdManager manager(launcher, dir);
  WifiNetworkPlan bad = plan();
  bad.ssid = "";                               // 网络名不能为空
  WifiNetworkPlatform platform(manager, bad, allow_radio());

  const WifiNetworkPlatform::StartOutcome outcome = platform.start();
  CHECK_TRUE(!outcome.ok);
  CHECK_TRUE(outcome.reason.find("网络名") != std::string::npos);
  CHECK_EQ(launcher.launched, 0);              // 参数不合法就不该拉起进程
}

HICAR7_TEST(wifi_platform_refuses_to_touch_a_busy_radio) {
  /* 护栏拒绝时：**绝不拉起 hostapd**（宁可这一轮不做，也不破坏原生 Wi-Fi/CarPlay） */
  FakeLauncher launcher;
  const std::string dir = make_temp_dir();
  HostapdManager manager(launcher, dir);
  WifiNetworkPlatform platform(manager, plan(), [](const hicar7::net::RadioFacts&) {
    hicar7::net::GuardDecision denied;
    denied.reason = "这块网卡是桥的成员（测试注入）";
    return denied;
  });

  const WifiNetworkPlatform::StartOutcome outcome = platform.start();
  CHECK_TRUE(!outcome.ok);
  CHECK_TRUE(outcome.reason.find("桥的成员") != std::string::npos);
  CHECK_EQ(launcher.launched, 0);              // 没有拉起进程
  CHECK_TRUE(!platform.running());
}

HICAR7_TEST(wifi_platform_starts_when_the_guard_allows_it) {
  FakeLauncher launcher;
  const std::string dir = make_temp_dir();
  HostapdManager manager(launcher, dir);
  WifiNetworkPlatform platform(manager, plan(), [](const hicar7::net::RadioFacts&) {
    hicar7::net::GuardDecision allowed;
    allowed.ok = true;
    return allowed;
  });

  const WifiNetworkPlatform::StartOutcome outcome = platform.start();
  CHECK_TRUE(outcome.ok);
  CHECK_EQ(launcher.launched, 1);
  std::remove(platform.config_path().c_str());
}

/* ── A 方案：借 connman 的共享热点起网（hostapd 不存在时的正路）── */

struct FakeTetherRunner : public hicar7::net::CommandRunner {
  std::vector<hicar7::net::Command> seen;
  std::string on_output = "";        // tether on 的输出（空 = 成功）
  int on_exit = 0;
  bool already_on = false;

  hicar7::net::CommandResult run(const hicar7::net::Command& command) override {
    seen.push_back(command);
    hicar7::net::CommandResult result;
    if (command.args.size() >= 1 && command.args[0] == "tether" && command.args.size() == 1) {
      result.exit_code = 0;
      result.output = already_on ? "wifi: on\n" : "wifi: off\n";
      return result;
    }
    if (command.args.size() >= 3 && command.args[2] == "on") {
      result.exit_code = on_exit;
      result.output = on_output;
      return result;
    }
    result.exit_code = 0;   // tether wifi off
    return result;
  }

  bool issued_on(const std::string& ssid, const std::string& psk) const {
    for (const auto& c : seen) {
      if (c.args.size() == 5 && c.args[0] == "tether" && c.args[1] == "wifi" &&
          c.args[2] == "on" && c.args[3] == ssid && c.args[4] == psk) {
        return true;
      }
    }
    return false;
  }
  bool issued_off() const {
    for (const auto& c : seen) {
      if (c.args.size() == 3 && c.args[2] == "off") return true;
    }
    return false;
  }
};

/* 自动重连的关键前提：**每一次**起网都要重新过护栏。
   为什么单独测：热点常驻 + `--relisten` 时，同一块网卡会被**反复**起网（第一次、手机走后、手机回来…）。
   如果哪天有人"优化"成只在启动时查一次护栏 ✗，第二次就可能拿着**已经不成立**的判据去起网
   （例如我们已经把热点起来了、或原生栈状态变了）—— 那正是"自动重连名存实亡"的形态 ✗。 */
HICAR7_TEST(wifi_platform_consults_the_guard_on_every_start_with_the_same_interface) {
  FakeLauncher launcher;
  FakeTetherRunner tether;
  std::vector<hicar7::net::RadioFacts> seen;
  auto check = [&seen](const hicar7::net::RadioFacts& facts) {
    seen.push_back(facts);
    hicar7::net::GuardDecision allow;
    allow.ok = true;
    return allow;
  };
  const std::string dir = make_temp_dir();
  HostapdManager manager(launcher, dir);
  WifiNetworkPlatform platform(manager, plan(), tether, check);

  CHECK_TRUE(platform.start().ok);
  CHECK_TRUE(platform.start().ok);          // 第二次（手机回来 / relisten 再进无线）
  CHECK_EQ(seen.size(), std::size_t{2});    // 两次都问过护栏
  CHECK_EQ(seen[0].interface, seen[1].interface);   // 看的还是同一块网卡 ⇒ 判据一致
  CHECK_EQ(seen[0].planned_car_ip, seen[1].planned_car_ip);
}

HICAR7_TEST(wifi_platform_uses_connman_tether_when_hostapd_is_unavailable) {
  FakeLauncher launcher;
  FakeTetherRunner tether;
  const std::string dir = make_temp_dir();
  HostapdManager manager(launcher, dir);
  WifiNetworkPlatform platform(manager, plan(), tether, allow_radio());

  const auto outcome = platform.start();
  CHECK_TRUE(outcome.ok);
  /* 真的下发了 connman 的起热点命令，参数就是 plan 里的 SSID/密码（手机侧要一致） */
  CHECK_TRUE(tether.issued_on("HiCar-1", "12345678"));
  CHECK_EQ(launcher.launched, 0);                 // 没有去拉 hostapd
  CHECK_EQ(outcome.network.ssid, std::string("HiCar-1"));
  CHECK_EQ(outcome.network.passphrase, std::string("12345678"));
  CHECK_EQ(outcome.network.local_ip, std::string("192.168.66.1"));

  platform.stop();
  CHECK_TRUE(tether.issued_off());                // 收网走 tether off（用完恢复原生状态）
}

HICAR7_TEST(wifi_platform_tether_reports_failure_and_guard_blocks_it) {
  {
    FakeLauncher launcher;
    FakeTetherRunner tether;
    tether.on_exit = 1;
    tether.on_output = "Error net.connman: Not supported\n";
    const std::string dir = make_temp_dir();
    HostapdManager manager(launcher, dir);
    WifiNetworkPlatform platform(manager, plan(), tether, allow_radio());
    const auto outcome = platform.start();
    CHECK_TRUE(!outcome.ok);
    CHECK_TRUE(outcome.reason.find("connman") != std::string::npos);
  }
  {
    /* 护栏拒绝 ⇒ 连 connman 命令都不该发 */
    FakeLauncher launcher;
    FakeTetherRunner tether;
    const std::string dir = make_temp_dir();
    HostapdManager manager(launcher, dir);
    WifiNetworkPlatform platform(manager, plan(), tether, [](const hicar7::net::RadioFacts&) {
      hicar7::net::GuardDecision denied;
      denied.reason = "这块网卡是桥的成员（测试注入）";
      return denied;
    });
    const auto outcome = platform.start();
    CHECK_TRUE(!outcome.ok);
    CHECK_EQ(tether.seen.size(), std::size_t{0});
  }
}

HICAR7_TEST(wifi_platform_tether_reads_back_the_real_car_address) {
  /* connman 决定共享网地址 ⇒ 必须读回真实值（这里用 lo 做确定判据：它的地址是 127.0.0.1）*/
  FakeLauncher launcher;
  FakeTetherRunner tether;
  const std::string dir = make_temp_dir();
  HostapdManager manager(launcher, dir);
  WifiNetworkPlan plan_with_loopback = plan();
  plan_with_loopback.interface = "lo";
  plan_with_loopback.local_ip = "192.168.66.1";   // 计划值：与真实值**不同**
  WifiNetworkPlatform platform(manager, plan_with_loopback, tether, allow_radio());

  const auto outcome = platform.start();
  CHECK_TRUE(outcome.ok);
  CHECK_EQ(outcome.network.local_ip, std::string("127.0.0.1"));   // 以系统实际地址为准
  CHECK_TRUE(outcome.warning.find("127.0.0.1") != std::string::npos);
  CHECK_TRUE(tether.issued_on("HiCar-1", "12345678"));
}

HICAR7_TEST(wifi_platform_stop_is_safe_and_idempotent) {
  FakeLauncher launcher;
  const std::string dir = make_temp_dir();
  HostapdManager manager(launcher, dir);
  WifiNetworkPlatform platform(manager, plan(), allow_radio());
  CHECK_TRUE(platform.start().ok);

  platform.stop();
  CHECK_EQ(launcher.terminate_calls, 1);
  CHECK_TRUE(!platform.running());
  platform.stop();                             // 再停一次安全
  CHECK_EQ(launcher.terminate_calls, 1);
  std::remove(platform.config_path().c_str());
}
