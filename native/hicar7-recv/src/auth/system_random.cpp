// SPDX-License-Identifier: GPL-3.0-only
#include "auth/system_random.h"

#include <fcntl.h>
#include <sys/random.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <string>

#include "common/error.h"

namespace hicar7::auth {
namespace {

using common::RangeError;

std::string errno_text(const char* what) {
  return std::string(what) + "（" + std::strerror(errno) + "）";
}

} // namespace

SystemRandom::SystemRandom() {
  fd_ = ::open("/dev/urandom", O_RDONLY | O_CLOEXEC);
  // 打不开也不算致命：先记着，取字节时如果 getrandom 也不行就会抛错。
}

SystemRandom::~SystemRandom() {
  if (fd_ >= 0) ::close(fd_);
}

void SystemRandom::next_bytes(std::uint8_t* out, std::size_t count) {
  if (count == 0) return;
  if (out == nullptr) throw RangeError("SystemRandom：输出缓冲区为空");

  // ① 首选 getrandom(2)：内核 CSPRNG，初始化前会阻塞（正是我们要的语义）。
  std::size_t done = 0;
  bool getrandom_failed = false;
  while (done < count) {
    const ssize_t n = ::getrandom(out + done, count - done, 0);
    if (n > 0) {
      done += static_cast<std::size_t>(n);
      getrandom_calls_ += 1;
      continue;
    }
    if (n < 0 && errno == EINTR) continue;
    // ENOSYS：老内核没有这个系统调用；其他错误也不该硬扛，落到兜底。
    getrandom_failed = true;
    break;
  }
  if (!getrandom_failed && done == count) return;

  // ② 兜底 /dev/urandom（**不是**静默降级：取不到就抛）。
  if (fd_ < 0) {
    throw RangeError("SystemRandom：getrandom 不可用且 /dev/urandom 打不开");
  }
  while (done < count) {
    const ssize_t n = ::read(fd_, out + done, count - done);
    if (n > 0) {
      done += static_cast<std::size_t>(n);
      urandom_reads_ += 1;
      continue;
    }
    if (n < 0 && errno == EINTR) continue;
    if (n == 0) throw RangeError("SystemRandom：/dev/urandom 读到结尾");
    throw RangeError(errno_text("SystemRandom：读 /dev/urandom 失败"));
  }
}

} // namespace hicar7::auth
