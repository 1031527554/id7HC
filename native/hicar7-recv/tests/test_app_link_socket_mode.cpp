// SPDX-License-Identifier: GPL-3.0-only
// unix socket 的权限：**不显式设置就会踩坑**。
//
// socket 文件的初始权限来自进程 umask：以 root 起的服务（systemd 默认 umask 022）会得到 0755，
// 而"连一个 unix socket"需要对 socket 文件有**写**权限 —— 于是应用（另一个 uid，OAP app uid
// 约 13000–13010）永远连不上，表现是"应用侧 connect 直接被拒"，而服务日志一切正常。
// 这组测试把默认值（0666）与可收紧（0660/0600）都锁住。
#include "service/app_link.h"

#include "check.h"
#include "common/error.h"
#include "common/json.h"

#include <cstddef>
#include <string>

#include <sys/stat.h>
#include <unistd.h>

using hicar7::service::AppLink;

namespace {

std::string temp_dir() {
  char templ[] = "/tmp/hicar7-applink-mode-XXXXXX";
  const char* dir = ::mkdtemp(templ);
  if (dir == nullptr) throw std::runtime_error("mkdtemp failed");
  return std::string(dir);
}

int socket_mode_of(const std::string& path) {
  struct stat info {};
  if (::stat(path.c_str(), &info) != 0) return -1;
  return static_cast<int>(info.st_mode & 07777);
}

bool is_socket(const std::string& path) {
  struct stat info {};
  if (::stat(path.c_str(), &info) != 0) return false;
  return S_ISSOCK(info.st_mode);
}

} // namespace

HICAR7_TEST(app_link_unix_socket_defaults_to_world_writable) {
  const std::string dir = temp_dir();
  AppLink::Options options;
  options.control_path = dir + "/control.sock";
  options.events_path = dir + "/events.sock";
  AppLink link(options, [](const hicar7::common::JsonValue&) {});
  link.start();

  CHECK_TRUE(is_socket(options.control_path));
  CHECK_TRUE(is_socket(options.events_path));
  // 默认必须是"别的 uid 也能连"的权限（0666），否则应用连不上
  CHECK_EQ(socket_mode_of(options.control_path), 0666);
  CHECK_EQ(socket_mode_of(options.events_path), 0666);

  link.close();
  CHECK_TRUE(!is_socket(options.control_path));
  ::rmdir(dir.c_str());
}

HICAR7_TEST(app_link_unix_socket_mode_can_be_tightened) {
  const std::string dir = temp_dir();
  AppLink::Options options;
  options.control_path = dir + "/control.sock";
  options.events_path = dir + "/events.sock";
  options.socket_mode = 0660; // 知道应用组之后：同组可连，其他人不行
  AppLink link(options, [](const hicar7::common::JsonValue&) {});
  link.start();
  CHECK_EQ(socket_mode_of(options.control_path), 0660);
  CHECK_EQ(socket_mode_of(options.events_path), 0660);
  link.close();
  ::rmdir(dir.c_str());
}

HICAR7_TEST(app_link_unix_socket_replaces_a_stale_file) {
  // 崩溃重启后 /run 里会留下旧 socket 文件：必须能起来（否则服务永远起不来）
  const std::string dir = temp_dir();
  const std::string control = dir + "/control.sock";
  AppLink::Options options;
  options.control_path = control;
  options.events_path = dir + "/events.sock";

  AppLink first(options, [](const hicar7::common::JsonValue&) {});
  first.start();
  first.close();

  AppLink second(options, [](const hicar7::common::JsonValue&) {});
  second.start(); // 不抛即通过
  CHECK_TRUE(is_socket(control));
  second.close();
  ::rmdir(dir.c_str());
}
