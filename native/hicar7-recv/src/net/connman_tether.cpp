// SPDX-License-Identifier: GPL-3.0-only
#include "net/connman_tether.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <fstream>
#include <optional>
#include <sys/stat.h>
#include <unistd.h>

namespace hicar7::net {
namespace {

std::string lower(std::string text) {
  for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

bool contains(const std::string& haystack, const std::string& needle) {
  return lower(haystack).find(lower(needle)) != std::string::npos;
}

} // namespace

const char* default_connmanctl_path() { return "/usr/bin/connmanctl"; }

Command tether_on_command(const std::string& ssid, const std::string& passphrase,
                          const std::string& connmanctl) {
  return Command{connmanctl, {"tether", "wifi", "on", ssid, passphrase}};
}

Command tether_off_command(const std::string& connmanctl) {
  return Command{connmanctl, {"tether", "wifi", "off"}};
}

Command tether_status_command(const std::string& connmanctl) {
  return Command{connmanctl, {"tether"}};
}

bool tether_wifi_is_on(const std::string& output) {
  /* connmanctl tether 的输出形如：
       wifi: on
       ...
     我们只认 `wifi:` 这一行里的 on（其它行里的 "on" 不算）。 */
  std::size_t at = 0;
  while (at < output.size()) {
    const std::size_t end = output.find('\n', at);
    const std::string line = output.substr(at, end == std::string::npos ? std::string::npos
                                                                       : end - at);
    if (contains(line, "wifi:")) return contains(line, "on");
    if (end == std::string::npos) break;
    at = end + 1;
  }
  return false;
}

bool tether_output_reports_error(const std::string& output) {
  return contains(output, "error") || contains(output, "failed") ||
         contains(output, "not available");
}

std::optional<TetherTool> pick_tether_tool(bool connmanctl_available, bool busctl_available) {
  if (connmanctl_available) return TetherTool::Connmanctl;
  if (busctl_available) return TetherTool::Busctl;
  return std::nullopt;
}

bool connmanctl_available() {
  for (const char* path : {"/usr/bin/connmanctl", "/usr/sbin/connmanctl", "/bin/connmanctl"}) {
    if (::access(path, X_OK) == 0) return true;
  }
  return false;
}

bool busctl_available() {
  for (const char* path : {"/usr/bin/busctl", "/bin/busctl"}) {
    if (::access(path, X_OK) == 0) return true;
  }
  return false;
}

Command busctl_tether_command(bool enable, const std::string& busctl) {
  return Command{busctl,
                 {"call", "net.connman", "/net/connman/technology/wifi", "net.connman.Technology",
                  "SetProperty", "sv", "Tethering", "b", enable ? "true" : "false"}};
}

bool busctl_tethering_is_on(const std::string& output) {
  /* busctl get-property 的输出形如：
       a{sv} 3 "Tethering" b true "Powered" b true ...
     我们只在 "Tethering" 之后找第一个布尔字面量。 */
  const std::size_t at = output.find("Tethering");
  if (at == std::string::npos) return false;
  const std::string tail = output.substr(at);
  const std::size_t yes = tail.find("true");
  const std::size_t no = tail.find("false");
  if (yes == std::string::npos) return false;
  if (no != std::string::npos && no < yes) return false;
  return true;
}

ConnmanTetherBackend::Result ConnmanTetherBackend::on(const std::string& ssid,
                                                      const std::string& passphrase) {
  Result result;
  if (ssid.empty()) {
    result.reason = "网络名不能为空";
    return result;
  }
  /* 幂等：已经开着就直接成功，不重复下发（避免把正在用的热点打断） */
  if (is_on()) {
    result.ok = true;
    return result;
  }
  const CommandResult ran = (tool_ == TetherTool::Busctl)
                                ? runner_->run(busctl_tether_command(true))
                                : runner_->run(tether_on_command(ssid, passphrase));
  if (!ran.ok()) {
    result.reason = ran.error.empty()
                        ? ("connmanctl tether wifi on 失败（退出码 " +
                           std::to_string(ran.exit_code) + "）：" + ran.output)
                        : ran.error;
    return result;
  }
  if (tether_output_reports_error(ran.output)) {
    result.reason = "connman 报告失败：" + ran.output;
    return result;
  }
  result.ok = true;
  return result;
}

ConnmanTetherBackend::Result ConnmanTetherBackend::off() {
  Result result;
  const CommandResult ran = (tool_ == TetherTool::Busctl)
                                ? runner_->run(busctl_tether_command(false))
                                : runner_->run(tether_off_command());
  if (!ran.ok()) {
    result.reason = ran.error.empty()
                        ? ("connmanctl tether wifi off 失败（退出码 " +
                           std::to_string(ran.exit_code) + "）：" + ran.output)
                        : ran.error;
    return result;
  }
  result.ok = true;
  return result;
}

bool write_tether_marker(const std::string& path, std::string* error) {
  if (error != nullptr) error->clear();
  if (path.empty()) {
    if (error != nullptr) *error = "标记文件路径为空";
    return false;
  }
  std::ofstream out(path, std::ios::trunc);
  if (!out) {
    if (error != nullptr) *error = "写标记文件失败：" + path;
    return false;
  }
  out << "hicar7-recv tether ownership\n";
  return true;
}

bool remove_tether_marker(const std::string& path) {
  if (path.empty()) return false;
  return ::unlink(path.c_str()) == 0 || errno == ENOENT;
}

bool tether_marker_exists(const std::string& path) {
  if (path.empty()) return false;
  struct stat info {};
  return ::stat(path.c_str(), &info) == 0;
}

bool recover_stale_tether(CommandRunner& runner, const std::string& marker_path, TetherTool tool,
                          std::string* note) {
  if (note != nullptr) note->clear();
  if (!tether_marker_exists(marker_path)) {
    if (note != nullptr) *note = "没有我们的热点标记：不动（用户自己开的热共享绝不碰）";
    return false;
  }
  ConnmanTetherBackend backend(runner, tool);
  if (!backend.is_on()) {
    if (note != nullptr) *note = "有标记但 tether 当前不是 on：清掉标记即可";
    (void)remove_tether_marker(marker_path);
    return false;
  }
  const ConnmanTetherBackend::Result stopped = backend.off();
  if (!stopped.ok) {
    if (note != nullptr) *note = "收遗留热点失败：" + stopped.reason;
    return false;   // 标记留着：下次还会再试
  }
  (void)remove_tether_marker(marker_path);
  if (note != nullptr) *note = "收掉了上次异常退出留下的热点（原生 Wi-Fi 已交还）";
  return true;
}

bool ConnmanTetherBackend::is_on() {
  if (tool_ == TetherTool::Busctl) {
    const CommandResult ran = runner_->run(Command{"/usr/bin/busctl",
                                                   {"get-property", "net.connman",
                                                    "/net/connman/technology/wifi",
                                                    "net.connman.Technology", "Properties"}});
    if (!ran.ok()) return false;
    return busctl_tethering_is_on(ran.output);
  }
  const CommandResult ran = runner_->run(tether_status_command());
  if (!ran.ok()) return false;
  return tether_wifi_is_on(ran.output);
}

} // namespace hicar7::net
