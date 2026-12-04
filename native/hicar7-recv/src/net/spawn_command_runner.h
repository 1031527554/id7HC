// SPDX-License-Identifier: GPL-3.0-only
// 生产用的命令执行器：**不经 shell**，posix_spawn + 把输出重定向到临时文件再读回。
//
// 为什么不 popen/system：那要经过 shell（引号、注入、路径解析都是坑），而我们的命令参数里
// 带 SSID/密码；这里全部走 argv 数组，shell 完全不参与。
#pragma once

#include <string>

#include "net/connman_tether.h"

namespace hicar7::net {

class SpawnCommandRunner : public CommandRunner {
public:
  CommandResult run(const Command& command) override;
};

} // namespace hicar7::net
