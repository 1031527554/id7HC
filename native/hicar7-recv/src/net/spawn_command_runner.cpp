// SPDX-License-Identifier: GPL-3.0-only
#include "net/spawn_command_runner.h"

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <fstream>
#include <sstream>

extern char** environ;

namespace hicar7::net {
namespace {

constexpr std::size_t kMaxOutputBytes = 8192;

std::string read_limited(const std::string& path) {
  std::ifstream in(path);
  if (!in) return {};
  std::stringstream buffer;
  buffer << in.rdbuf();
  std::string text = buffer.str();
  if (text.size() > kMaxOutputBytes) {
    text.resize(kMaxOutputBytes);
    text += "\n（输出被截断）";
  }
  return text;
}

} // namespace

CommandResult SpawnCommandRunner::run(const Command& command) {
  CommandResult result;
  if (command.program.empty()) {
    result.error = "程序名为空";
    return result;
  }

  /* 输出落到临时文件（/tmp 由系统清；我们只读回内容） */
  char path_template[] = "/tmp/hicar7-cmd-XXXXXX";
  const int fd = ::mkstemp(path_template);
  if (fd < 0) {
    result.error = std::string("建临时文件失败：") + std::strerror(errno);
    return result;
  }
  const std::string output_path = path_template;

  std::vector<std::string> argv_text;
  argv_text.push_back(command.program);
  for (const std::string& arg : command.args) argv_text.push_back(arg);
  std::vector<char*> argv;
  argv.reserve(argv_text.size() + 1);
  for (std::string& text : argv_text) argv.push_back(const_cast<char*>(text.c_str()));
  argv.push_back(nullptr);

  posix_spawn_file_actions_t actions;
  ::posix_spawn_file_actions_init(&actions);
  ::posix_spawn_file_actions_adddup2(&actions, fd, STDOUT_FILENO);
  ::posix_spawn_file_actions_adddup2(&actions, fd, STDERR_FILENO);
  ::posix_spawn_file_actions_addclose(&actions, fd);

  pid_t pid = -1;
  const int rc = ::posix_spawn(&pid, command.program.c_str(), &actions, nullptr, argv.data(), environ);
  ::posix_spawn_file_actions_destroy(&actions);
  ::close(fd);

  if (rc != 0) {
    result.output = read_limited(output_path);
    ::unlink(output_path.c_str());
    result.error = "打不开 " + command.program + "：" + std::strerror(rc);
    return result;
  }

  int status = 0;
  if (::waitpid(pid, &status, 0) < 0) {
    result.error = std::string("等子进程失败：") + std::strerror(errno);
  }
  result.output = read_limited(output_path);
  ::unlink(output_path.c_str());
  result.exit_code = (status >= 0 && WIFEXITED(status)) ? WEXITSTATUS(status) : -1;
  return result;
}

} // namespace hicar7::net
