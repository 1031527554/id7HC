// SPDX-License-Identifier: GPL-3.0-only
// connman 共享热点后端的用例：**命令形态逐字**断言 + 输出判定 + 幂等/失败如实回报。
// 全部注入假执行器，不碰真机。
#include "net/connman_tether.h"

#include "check.h"

#include <cstdlib>
#include <string>
#include <vector>

using hicar7::net::Command;
using hicar7::net::CommandResult;
using hicar7::net::CommandRunner;
using hicar7::net::ConnmanTetherBackend;

namespace {

/** 假执行器：按预设脚本依次返回结果，并记录收到的每条命令。 */
struct FakeRunner : public CommandRunner {
  std::vector<Command> seen;
  std::vector<CommandResult> script;
  std::size_t index = 0;

  CommandResult run(const Command& command) override {
    seen.push_back(command);
    if (index < script.size()) return script[index++];
    return CommandResult{0, "", ""};
  }

  bool saw(const std::string& program, const std::vector<std::string>& args) const {
    for (const Command& c : seen) {
      if (c.program == program && c.args == args) return true;
    }
    return false;
  }
};

CommandResult ok_result(const std::string& output) { return CommandResult{0, output, ""}; }

} // namespace

HICAR7_TEST(tether_commands_are_exact_and_shell_free) {
  const auto on = hicar7::net::tether_on_command("HiCar-7", "12345678", "/usr/bin/connmanctl");
  CHECK_EQ(on.program, std::string("/usr/bin/connmanctl"));
  CHECK_EQ(on.args.size(), std::size_t{5});
  CHECK_EQ(on.args[0], std::string("tether"));
  CHECK_EQ(on.args[1], std::string("wifi"));
  CHECK_EQ(on.args[2], std::string("on"));
  CHECK_EQ(on.args[3], std::string("HiCar-7"));
  CHECK_EQ(on.args[4], std::string("12345678"));

  const auto off = hicar7::net::tether_off_command();
  CHECK_EQ(off.program, std::string("/usr/bin/connmanctl"));
  CHECK_EQ(off.args.size(), std::size_t{3});
  CHECK_EQ(off.args[2], std::string("off"));

  const auto status = hicar7::net::tether_status_command();
  CHECK_EQ(status.args.size(), std::size_t{1});
  CHECK_EQ(status.args[0], std::string("tether"));
}

HICAR7_TEST(tether_status_parsing) {
  CHECK_TRUE(hicar7::net::tether_wifi_is_on("wifi: on\n"));
  CHECK_TRUE(hicar7::net::tether_wifi_is_on("WIFI: ON\n"));
  CHECK_TRUE(!hicar7::net::tether_wifi_is_on("wifi: off\n"));
  CHECK_TRUE(!hicar7::net::tether_wifi_is_on("bluetooth: on\n"));   // 别的技术的 on 不算
  CHECK_TRUE(!hicar7::net::tether_wifi_is_on(""));
  CHECK_TRUE(hicar7::net::tether_output_reports_error("Error net.connman: Not supported\n"));
  CHECK_TRUE(hicar7::net::tether_output_reports_error("Method \"Tether\" failed\n"));
  CHECK_TRUE(!hicar7::net::tether_output_reports_error("wifi: on\n"));
}

HICAR7_TEST(tether_on_is_idempotent_when_already_on) {
  FakeRunner runner;
  runner.script = {ok_result("wifi: on\n")};   // 第一次 is_on() 就读到 on
  ConnmanTetherBackend backend(runner);

  const auto result = backend.on("HiCar-7", "12345678");
  CHECK_TRUE(result.ok);
  /* 已经在开就不该再下发 on（避免打断正在用的热点） */
  CHECK_TRUE(!runner.saw("/usr/bin/connmanctl", {"tether", "wifi", "on", "HiCar-7", "12345678"}));
}

HICAR7_TEST(tether_on_reports_failure_with_reason) {
  FakeRunner runner;
  runner.script = {
      ok_result("wifi: off\n"),                                   // is_on() → off
      CommandResult{1, "Error net.connman: Not supported\n", ""},  // tether on 失败
  };
  ConnmanTetherBackend backend(runner);
  const auto result = backend.on("HiCar-7", "12345678");
  CHECK_TRUE(!result.ok);
  CHECK_TRUE(result.reason.find("退出码") != std::string::npos ||
             result.reason.find("connman") != std::string::npos);
}

HICAR7_TEST(tether_on_requires_a_network_name) {
  FakeRunner runner;
  ConnmanTetherBackend backend(runner);
  const auto result = backend.on("", "12345678");
  CHECK_TRUE(!result.ok);
  CHECK_TRUE(result.reason.find("网络名") != std::string::npos);
  CHECK_EQ(runner.seen.size(), std::size_t{0});   // 参数不对，连命令都不发
}

HICAR7_TEST(tether_tool_selection_and_busctl_path) {
  using hicar7::net::TetherTool;
  /* 有 connmanctl 就用它；没有就退到 busctl；都没有 ⇒ 明确"没工具可用"（调用方据此退回有线） */
  CHECK_TRUE(hicar7::net::pick_tether_tool(true, true) == TetherTool::Connmanctl);
  CHECK_TRUE(hicar7::net::pick_tether_tool(false, true) == TetherTool::Busctl);
  CHECK_TRUE(!hicar7::net::pick_tether_tool(false, false).has_value());

  /* busctl 的命令形态逐字断言（不写配置文件、只调 connman 的 SetProperty） */
  const auto on = hicar7::net::busctl_tether_command(true);
  CHECK_EQ(on.program, std::string("/usr/bin/busctl"));
  CHECK_EQ(on.args.size(), std::size_t{9});
  CHECK_EQ(on.args[0], std::string("call"));
  CHECK_EQ(on.args[1], std::string("net.connman"));
  CHECK_EQ(on.args[2], std::string("/net/connman/technology/wifi"));
  CHECK_EQ(on.args[3], std::string("net.connman.Technology"));
  CHECK_EQ(on.args[4], std::string("SetProperty"));
  CHECK_EQ(on.args[5], std::string("sv"));
  CHECK_EQ(on.args[6], std::string("Tethering"));
  CHECK_EQ(on.args[7], std::string("b"));       // 变体类型：布尔
  CHECK_EQ(on.args[8], std::string("true"));
  const auto off = hicar7::net::busctl_tether_command(false);
  CHECK_EQ(off.args[8], std::string("false"));

  /* 状态解析：只在 "Tethering" 之后看第一个布尔 */
  CHECK_TRUE(hicar7::net::busctl_tethering_is_on("a{sv} 2 \"Tethering\" b true \"Powered\" b true"));
  CHECK_TRUE(!hicar7::net::busctl_tethering_is_on("a{sv} 2 \"Tethering\" b false \"Powered\" b true"));
  CHECK_TRUE(!hicar7::net::busctl_tethering_is_on(""));
}

HICAR7_TEST(busctl_backend_drives_on_and_status) {
  FakeRunner runner;
  runner.script = {
      ok_result("a{sv} 1 \"Tethering\" b false"),   // is_on → false
      ok_result(""),                                 // SetProperty Tethering=true
  };
  ConnmanTetherBackend backend(runner, hicar7::net::TetherTool::Busctl);
  CHECK_TRUE(backend.on("HiCar-7", "12345678").ok);
  CHECK_TRUE(runner.saw("/usr/bin/busctl",
                        {"call", "net.connman", "/net/connman/technology/wifi",
                         "net.connman.Technology", "SetProperty", "sv", "Tethering", "b", "true"}));
}

HICAR7_TEST(stale_tether_recovery_only_touches_our_own_marker) {
  /* 自己造一个临时目录（不依赖别的测试文件里的辅助函数） */
  char dir_template[] = "/tmp/hicar7-tether-marker-XXXXXX";
  const char* made = ::mkdtemp(dir_template);
  const std::string dir = made != nullptr ? std::string(made) : std::string("/tmp");
  const std::string marker = dir + "/tether-owned";

  /* ① 没标记 + tether 是 on（用户自己开的热共享）⇒ **绝不动它** */
  {
    FakeRunner runner;
    runner.script = {ok_result("wifi: on\n")};
    std::string note;
    CHECK_TRUE(!hicar7::net::recover_stale_tether(runner, marker, hicar7::net::TetherTool::Connmanctl, &note));
    CHECK_TRUE(note.find("绝不碰") != std::string::npos);
    CHECK_TRUE(!runner.saw("/usr/bin/connmanctl", {"tether", "wifi", "off"}));
  }

  /* ② 有我们的标记 + tether 是 on（上次异常退出留下的）⇒ 收掉并清标记 */
  {
    FakeRunner runner;
    runner.script = {ok_result("wifi: on\n"), ok_result("")};   // is_on → on；off 成功
    std::string error;
    CHECK_TRUE(hicar7::net::write_tether_marker(marker, &error));
    CHECK_TRUE(hicar7::net::tether_marker_exists(marker));
    std::string note;
    CHECK_TRUE(hicar7::net::recover_stale_tether(runner, marker, hicar7::net::TetherTool::Connmanctl, &note));
    CHECK_TRUE(note.find("交还") != std::string::npos);
    CHECK_TRUE(runner.saw("/usr/bin/connmanctl", {"tether", "wifi", "off"}));
    CHECK_TRUE(!hicar7::net::tether_marker_exists(marker));   // 收干净了
  }

  /* ③ 有标记但当前不是 on ⇒ 只清标记，不发命令 */
  {
    FakeRunner runner;
    runner.script = {ok_result("wifi: off\n")};
    std::string error;
    CHECK_TRUE(hicar7::net::write_tether_marker(marker, &error));
    std::string note;
    CHECK_TRUE(!hicar7::net::recover_stale_tether(runner, marker, hicar7::net::TetherTool::Connmanctl, &note));
    CHECK_TRUE(!runner.saw("/usr/bin/connmanctl", {"tether", "wifi", "off"}));
    CHECK_TRUE(!hicar7::net::tether_marker_exists(marker));
  }
}

HICAR7_TEST(tether_off_sends_off_and_reports_exec_failure) {
  {
    FakeRunner runner;
    runner.script = {ok_result("")};
    ConnmanTetherBackend backend(runner);
    CHECK_TRUE(backend.off().ok);
    CHECK_TRUE(runner.saw("/usr/bin/connmanctl", {"tether", "wifi", "off"}));
  }
  {
    FakeRunner runner;
    runner.script = {CommandResult{-1, "", "打不开 /usr/bin/connmanctl：No such file"}};
    ConnmanTetherBackend backend(runner);
    const auto result = backend.off();
    CHECK_TRUE(!result.ok);
    CHECK_TRUE(result.reason.find("connmanctl") != std::string::npos);
  }
}
