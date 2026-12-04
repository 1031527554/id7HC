// SPDX-License-Identifier: GPL-3.0-only
// `ApLauncher` 的**进程实现**：posix_spawn 拉起 hostapd，持 pid 做退出检测与优雅终止。
//
// 为什么用 posix_spawn 而不是 fork+exec：exec 失败能在**调用处**拿到 errno（返回值），
// 不用在子进程里绕一圈。为什么坚持持 pid：**只终止我们自己拉起的那个进程**——
// 绝不做 `pkill -f hostapd` 这类按名字杀的事（车机上还有别的服务）。
#pragma once

#include <string>
#include <vector>

#include "net/ap_process.h"

namespace hicar7::net {

class PosixApLauncher : public ApLauncher {
public:
  /** program 默认 `hostapd`；extra_args 放在配置路径之前（测试时可换成 `/bin/sh -c …`）。 */
  explicit PosixApLauncher(std::string program = "hostapd",
                           std::vector<std::string> extra_args = {});
  ~PosixApLauncher() override;

  ApLaunchResult launch(const std::string& config_path, const std::string& interface) override;
  /** 先 SIGTERM，宽限期内不退再 SIGKILL；之后 waitpid 回收。 */
  void terminate() override;
  /** 顺带回收已退出的子进程（WNOHANG），所以它是 const + mutable 状态。 */
  bool running() const override;

  int pid() const { return pid_; }
  /** 进程退化时收到的状态（调试用；0 = 还在跑或还没起来）。 */
  int last_wait_status() const { return last_wait_status_; }

private:
  std::string program_;
  std::vector<std::string> extra_args_;
  mutable int pid_ = -1;
  mutable int last_wait_status_ = 0;
};

} // namespace hicar7::net
