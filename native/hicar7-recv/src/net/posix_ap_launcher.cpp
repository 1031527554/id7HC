// SPDX-License-Identifier: GPL-3.0-only
#include "net/posix_ap_launcher.h"

#include <spawn.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <thread>

extern char** environ;

namespace hicar7::net {

PosixApLauncher::PosixApLauncher(std::string program, std::vector<std::string> extra_args)
    : program_(std::move(program)), extra_args_(std::move(extra_args)) {}

PosixApLauncher::~PosixApLauncher() {
  /* 析构时**不**静默留着子进程：先请它退，再回收。 */
  if (pid_ > 0) terminate();
}

ApLaunchResult PosixApLauncher::launch(const std::string& config_path, const std::string& interface) {
  ApLaunchResult result;
  if (pid_ > 0) {
    result.error = "已经拉起过一个了（先 terminate）";
    return result;
  }
  (void)interface;   // 网卡写在配置里；命令行不再重复传

  std::vector<std::string> argv_text;
  argv_text.push_back(program_);
  for (const std::string& extra : extra_args_) argv_text.push_back(extra);
  argv_text.push_back(config_path);   // hostapd 的约定：配置文件是最后一个位置参数

  std::vector<char*> argv;
  argv.reserve(argv_text.size() + 1);
  for (std::string& text : argv_text) argv.push_back(const_cast<char*>(text.c_str()));
  argv.push_back(nullptr);

  pid_t pid = -1;
  const int rc = ::posix_spawn(&pid, program_.c_str(), nullptr, nullptr, argv.data(), environ);
  if (rc != 0) {
    result.error = "拉起 " + program_ + " 失败：" + std::strerror(rc);
    return result;
  }
  pid_ = static_cast<int>(pid);
  last_wait_status_ = 0;
  result.pid = pid_;
  return result;
}

bool PosixApLauncher::running() const {
  if (pid_ <= 0) return false;
  int status = 0;
  const pid_t done = ::waitpid(static_cast<pid_t>(pid_), &status, WNOHANG);
  if (done == 0) return true;              // 还在跑
  if (done < 0) {                          // 没有这个子进程（已被别人回收）：如实当不在了
    pid_ = -1;
    return false;
  }
  last_wait_status_ = status;
  pid_ = -1;
  return false;
}

void PosixApLauncher::terminate() {
  if (pid_ <= 0) return;
  const pid_t pid = static_cast<pid_t>(pid_);
  ::kill(pid, SIGTERM);
  /* 宽限期：最多 2 秒，每 50 ms 看一次 */
  for (int waited = 0; waited < 2000; waited += 50) {
    int status = 0;
    const pid_t done = ::waitpid(pid, &status, WNOHANG);
    if (done == static_cast<pid_t>(pid)) {
      last_wait_status_ = status;
      pid_ = -1;
      return;
    }
    if (done < 0) {
      pid_ = -1;
      return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  ::kill(pid, SIGKILL);
  int status = 0;
  if (::waitpid(pid, &status, 0) == pid) last_wait_status_ = status;
  pid_ = -1;
}

} // namespace hicar7::net
