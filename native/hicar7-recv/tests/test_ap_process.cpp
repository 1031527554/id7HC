// SPDX-License-Identifier: GPL-3.0-only
// 热点进程生命周期的测试：**先写配置再拉起**、幂等、失败如实报原因、停止后可重来。
// 用假进程端口 + 真实临时目录（配置真的写下去再读回比较）。
#include "net/ap_process.h"
#include "net/posix_ap_launcher.h"

#include "check.h"
#include "common/error.h"

#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using hicar7::net::ApLaunchResult;
using hicar7::net::ApLauncher;
using hicar7::net::HostapdManager;
using hicar7::net::HostapdParams;

namespace {

struct FakeLauncher : public ApLauncher {
  std::vector<std::string> launched;      // 每次拉起记下 config 路径
  int terminate_calls = 0;
  bool is_running = false;
  int next_pid = 4242;
  std::string launch_error = "假的拉起失败";

  ApLaunchResult launch(const std::string& config_path, const std::string& /*interface*/) override {
    launched.push_back(config_path);
    ApLaunchResult result;
    if (next_pid <= 0) {
      result.error = launch_error;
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

HostapdParams params() {
  HostapdParams p;
  p.interface = "wlan0";
  p.ssid = "HiCar-1";
  p.passphrase = "12345678";
  p.frequency_mhz = 2412;
  return p;
}

std::string read_file(const std::string& path) {
  std::ifstream in(path);
  std::stringstream buffer;
  buffer << in.rdbuf();
  return buffer.str();
}

/** 每个用例一个临时目录（避免互相干扰）。 */
std::string make_temp_dir() {
  const std::string path = "/tmp/hicar7-ap-test-" + std::to_string(::getpid()) + "-" +
                           std::to_string(rand());
  const std::string command = "mkdir -p " + path;
  if (std::system(command.c_str()) != 0) return "";
  return path;
}

} // namespace

HICAR7_TEST(hostapd_manager_writes_config_then_launches) {
  FakeLauncher launcher;
  const std::string dir = make_temp_dir();
  CHECK_TRUE(!dir.empty());
  HostapdManager manager(launcher, dir);

  const HostapdManager::StartResult result = manager.start(params());
  CHECK_TRUE(result.ok);
  CHECK_EQ(result.reason, std::string(""));
  CHECK_EQ(result.config_path, dir + "/hostapd.conf");
  CHECK_EQ(launcher.launched.size(), std::size_t{1});
  CHECK_EQ(launcher.launched[0], result.config_path);
  /* 配置真的写下去了，内容与生成器一致 */
  CHECK_EQ(read_file(result.config_path), hicar7::net::hostapd_config(params()));
  CHECK_TRUE(manager.running());
  std::remove(result.config_path.c_str());
}

HICAR7_TEST(hostapd_manager_is_idempotent_while_running) {
  FakeLauncher launcher;
  const std::string dir = make_temp_dir();
  HostapdManager manager(launcher, dir);
  CHECK_TRUE(manager.start(params()).ok);
  const HostapdManager::StartResult again = manager.start(params());
  CHECK_TRUE(again.ok);
  CHECK_EQ(launcher.launched.size(), std::size_t{1});   // 不重复拉起
  std::remove((dir + "/hostapd.conf").c_str());
}

HICAR7_TEST(hostapd_manager_reports_launch_failure_without_pretending) {
  FakeLauncher launcher;
  launcher.next_pid = 0;                                // 拉起失败
  const std::string dir = make_temp_dir();
  HostapdManager manager(launcher, dir);

  const HostapdManager::StartResult result = manager.start(params());
  CHECK_TRUE(!result.ok);
  CHECK_EQ(result.reason, std::string("假的拉起失败"));
  CHECK_TRUE(!manager.running());
  /* 配置已经写出去了（先写后拉），但**没有假装网起来了** */
  CHECK_EQ(launcher.launched.size(), std::size_t{1});
  CHECK_TRUE(!read_file(result.config_path).empty());
  std::remove(result.config_path.c_str());
}

HICAR7_TEST(hostapd_manager_stop_terminates_and_allows_restart) {
  FakeLauncher launcher;
  const std::string dir = make_temp_dir();
  HostapdManager manager(launcher, dir);
  CHECK_TRUE(manager.start(params()).ok);

  manager.stop();
  CHECK_EQ(launcher.terminate_calls, 1);
  CHECK_TRUE(!manager.running());
  manager.stop();                                       // 再停一次安全
  CHECK_EQ(launcher.terminate_calls, 1);

  CHECK_TRUE(manager.start(params()).ok);               // 停掉后可以重来
  CHECK_EQ(launcher.launched.size(), std::size_t{2});
  std::remove((dir + "/hostapd.conf").c_str());
}

HICAR7_TEST(hostapd_manager_reports_write_failure_and_does_not_launch) {
  FakeLauncher launcher;
  /* /proc 下建不了文件（这个目录不存在，也不允许建） */
  HostapdManager manager(launcher, "/proc/hicar7-does-not-exist");
  const HostapdManager::StartResult result = manager.start(params());
  CHECK_TRUE(!result.ok);
  CHECK_TRUE(result.reason.find("打不开") != std::string::npos);
  CHECK_EQ(launcher.launched.size(), std::size_t{0});    // 配置没写成，就不该拉起
}

HICAR7_TEST(hostapd_config_path_rules) {
  CHECK_EQ(hicar7::net::hostapd_config_path("/run/hicar7-recv"), std::string("/run/hicar7-recv/hostapd.conf"));
  CHECK_EQ(hicar7::net::hostapd_config_path("/run/hicar7-recv/"), std::string("/run/hicar7-recv/hostapd.conf"));
  CHECK_THROWS(hicar7::common::RangeError, hicar7::net::hostapd_config_path(""));
}

/* ── 进程实现（真实子进程；与车上同一条 posix_spawn 路径） ── */

HICAR7_TEST(posix_launcher_reports_spawn_failure_without_pretending) {
  hicar7::net::PosixApLauncher missing("/nonexistent/program-hicar7", {});
  const ApLaunchResult result = missing.launch("/tmp/hicar7-no.conf", "wlan0");
  CHECK_TRUE(result.pid <= 0);
  CHECK_TRUE(result.error.find("拉起") != std::string::npos);
  CHECK_TRUE(!missing.running());
}

HICAR7_TEST(posix_launcher_reaps_a_short_lived_child) {
  hicar7::net::PosixApLauncher quick("/bin/sh", {"-c", "exit 0"});
  const ApLaunchResult started = quick.launch("/tmp/hicar7-no.conf", "wlan0");
  CHECK_TRUE(started.pid > 0);
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  CHECK_TRUE(!quick.running());            // 已退出并被回收
  CHECK_EQ(quick.pid(), -1);
}

HICAR7_TEST(posix_launcher_terminates_a_long_lived_child_and_refuses_twice) {
  hicar7::net::PosixApLauncher longrun("/bin/sh", {"-c", "sleep 30"});
  CHECK_TRUE(longrun.launch("/tmp/hicar7-no.conf", "wlan0").pid > 0);
  CHECK_TRUE(longrun.running());

  /* 同一个 launcher 不允许同时拉两个 */
  const ApLaunchResult second = longrun.launch("/tmp/hicar7-no.conf", "wlan0");
  CHECK_TRUE(second.pid <= 0);
  CHECK_TRUE(second.error.find("已经拉起过") != std::string::npos);

  longrun.terminate();
  CHECK_TRUE(!longrun.running());
  CHECK_EQ(longrun.pid(), -1);
  longrun.terminate();                     // 再停一次安全
  CHECK_TRUE(!longrun.running());
}

HICAR7_TEST(hostapd_manager_drives_the_posix_launcher_end_to_end) {
  /* 配置写进临时目录，进程用 /bin/sh 假装 hostapd（真 fork/exec + 真回收） */
  const std::string dir = make_temp_dir();
  CHECK_TRUE(!dir.empty());
  hicar7::net::PosixApLauncher launcher("/bin/sh", {"-c", "sleep 30"});
  HostapdManager manager(launcher, dir);

  const HostapdManager::StartResult started = manager.start(params());
  CHECK_TRUE(started.ok);
  CHECK_TRUE(manager.running());
  CHECK_EQ(read_file(started.config_path), hicar7::net::hostapd_config(params()));

  /* 幂等：第二次 start 不再拉起（pid 不变） */
  const int pid = launcher.pid();
  CHECK_TRUE(manager.start(params()).ok);
  CHECK_EQ(launcher.pid(), pid);

  manager.stop();
  CHECK_TRUE(!manager.running());
  std::remove(started.config_path.c_str());
}