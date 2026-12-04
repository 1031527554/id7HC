// SPDX-License-Identifier: GPL-3.0-only
#include "auth/trust_store_file.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <string>

#include "common/error.h"

namespace hicar7::auth {
namespace {

using common::Bytes;
using common::MalformedMessage;
using common::RangeError;

// 信任库再大也不该到这个量级（每台手机几十字节），超过说明文件不对，别把内存读爆。
constexpr std::size_t kMaxTrustStoreBytes = 64 * 1024;

std::string errno_text(const char* what, const std::string& path) {
  return std::string(what) + "：" + path + "（" + std::strerror(errno) + "）";
}

std::string directory_of(const std::string& path) {
  const std::size_t slash = path.find_last_of('/');
  if (slash == std::string::npos) return ".";
  if (slash == 0) return "/";
  return path.substr(0, slash);
}

void write_all(int fd, const Bytes& bytes, const std::string& path) {
  std::size_t done = 0;
  while (done < bytes.size()) {
    const ssize_t n = ::write(fd, bytes.data() + done, bytes.size() - done);
    if (n > 0) {
      done += static_cast<std::size_t>(n);
      continue;
    }
    if (n < 0 && errno == EINTR) continue;
    throw RangeError(errno_text("写信任库失败", path));
  }
}

// 尽力而为：目录项也落盘，rename 才不会在掉电后丢掉。文件系统不支持时忽略。
void fsync_directory(const std::string& path) {
  const std::string dir = directory_of(path);
  const int fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0) return;
  (void)::fsync(fd);
  ::close(fd);
}

} // namespace

std::size_t write_snapshot_atomically(const std::string& path, const TrustStoreSnapshot& snapshot,
                                      bool fsync) {
  if (path.empty()) throw RangeError("信任库路径为空");
  const std::string temp = path + ".tmp." + std::to_string(static_cast<long>(::getpid()));
  const Bytes encoded = TrustStoreCodec::encode(snapshot);

  // 0600：里面有本机私钥种子
  const int fd = ::open(temp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
  if (fd < 0) throw RangeError(errno_text("创建信任库临时文件失败", temp));

  try {
    write_all(fd, encoded, temp);
    if (fsync && ::fsync(fd) != 0 && errno != EINVAL && errno != ENOTSUP) {
      throw RangeError(errno_text("信任库 fsync 失败", temp));
    }
  } catch (...) {
    ::close(fd);
    ::unlink(temp.c_str());
    throw; // 旧文件没动过
  }
  if (::close(fd) != 0) {
    const std::string message = errno_text("关闭信任库临时文件失败", temp);
    ::unlink(temp.c_str());
    throw RangeError(message);
  }

  // 同目录 rename 是原子的：要么旧文件，要么新文件，不会出现半个
  if (::rename(temp.c_str(), path.c_str()) != 0) {
    const std::string message = errno_text("替换信任库失败", path);
    ::unlink(temp.c_str());
    throw RangeError(message);
  }
  if (fsync) fsync_directory(path);
  return encoded.size();
}

FileTrustStore::FileTrustStore(Options options) : options_(std::move(options)) {
  if (options_.path.empty()) throw RangeError("信任库路径为空");

  Bytes content;
  const int fd = ::open(options_.path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0) {
    if (errno == ENOENT) {
      // 第一次运行：空库是对的（不是错误）
      inner_ = InMemoryTrustStore(TrustStoreSnapshot::empty());
      return;
    }
    throw RangeError(errno_text("打开信任库失败", options_.path));
  }
  struct stat status {};
  if (::fstat(fd, &status) != 0) {
    const std::string message = errno_text("查看信任库失败", options_.path);
    ::close(fd);
    throw RangeError(message);
  }
  if (status.st_size > 0) content.resize(static_cast<std::size_t>(status.st_size));
  std::size_t done = 0;
  for (;;) {
    if (done == content.size()) {
      // 读满了声明的长度；再看一眼是否还有（文件在读期间变大了）
      char probe = 0;
      const ssize_t extra = ::read(fd, &probe, 1);
      if (extra > 0) {
        ::close(fd);
        throw RangeError("信任库文件在读期间变大了：" + options_.path);
      }
      break;
    }
    if (content.size() > kMaxTrustStoreBytes) {
      ::close(fd);
      throw RangeError("信任库文件过大：" + options_.path);
    }
    const ssize_t n = ::read(fd, content.data() + done, content.size() - done);
    if (n > 0) {
      done += static_cast<std::size_t>(n);
      continue;
    }
    if (n == 0) {
      content.resize(done); // 比 stat 报的短：按实读处理
      break;
    }
    if (errno == EINTR) continue;
    const std::string message = errno_text("读信任库失败", options_.path);
    ::close(fd);
    throw RangeError(message);
  }
  ::close(fd);

  if (content.empty()) {
    inner_ = InMemoryTrustStore(TrustStoreSnapshot::empty());
    return;
  }
  // 损坏或版本不认识 → 抛 MalformedMessage（**不**静默当空库）
  inner_ = InMemoryTrustStore(TrustStoreCodec::decode(content));
}

std::optional<LocalIdentity> FileTrustStore::find_local_identity(const ServiceId& service_id,
                                                                 const Bytes& auth_id) const {
  return inner_.find_local_identity(service_id, auth_id);
}

std::optional<TrustedPeer> FileTrustStore::find_peer(const ServiceId& service_id,
                                                     const Bytes& auth_id) const {
  return inner_.find_peer(service_id, auth_id);
}

void FileTrustStore::commit_pairing(const LocalIdentity& identity, const TrustedPeer& peer) {
  // 先改内存再写盘；写盘失败就把内存也回滚——内存里有磁盘上没有的信任关系会骗过后续逻辑
  const TrustStoreSnapshot before = inner_.snapshot();
  inner_.commit_pairing(identity, peer);
  try {
    bytes_written_ += write_snapshot_atomically(options_.path, inner_.snapshot(), options_.fsync);
  } catch (...) {
    inner_ = InMemoryTrustStore(before);
    throw;
  }
  writes_ += 1;
}

bool FileTrustStore::remove_peer(const ServiceId& service_id, const Bytes& auth_id) {
  const TrustStoreSnapshot before = inner_.snapshot();
  const bool removed = inner_.remove_peer(service_id, auth_id);
  if (!removed) return false;
  try {
    bytes_written_ += write_snapshot_atomically(options_.path, inner_.snapshot(), options_.fsync);
  } catch (...) {
    inner_ = InMemoryTrustStore(before);
    throw;
  }
  writes_ += 1;
  return true;
}

} // namespace hicar7::auth
