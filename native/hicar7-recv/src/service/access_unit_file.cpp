// SPDX-License-Identifier: GPL-3.0-only
#include "service/access_unit_file.h"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

#include "common/error.h"

namespace hicar7::service {
namespace {

std::string errno_text(const char* what, const std::string& path) {
  return std::string(what) + "：" + path + "（" + std::strerror(errno) + "）";
}

} // namespace

AccessUnitFile::AccessUnitFile(std::string path, std::size_t limit_bytes)
    : path_(std::move(path)), limit_bytes_(limit_bytes) {
  if (path_.empty()) return; // 不落盘：只计数
  fd_ = ::open(path_.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW, 0644);
  if (fd_ < 0) throw common::RangeError(errno_text("打开访问单元文件失败", path_));
}

AccessUnitFile::~AccessUnitFile() {
  if (fd_ >= 0) ::close(fd_);
}

bool AccessUnitFile::write(const std::uint8_t* data, std::size_t size) {
  if (size == 0) return false;
  if (fd_ < 0) {
    dropped_writes_ += 1;
    dropped_bytes_ += size;
    return false;
  }
  if (limit_bytes_ != 0 && written_bytes_ + size > limit_bytes_) {
    dropped_writes_ += 1;
    dropped_bytes_ += size;
    return false;
  }
  std::size_t done = 0;
  while (done < size) {
    const ssize_t n = ::write(fd_, data + done, size - done);
    if (n > 0) {
      done += static_cast<std::size_t>(n);
      continue;
    }
    if (n < 0 && errno == EINTR) continue;
    dropped_writes_ += 1;
    dropped_bytes_ += size - done;
    return false;
  }
  written_bytes_ += size;
  writes_ += 1;
  return true;
}

RecordingSink::RecordingSink(std::string capture_path, std::size_t limit_bytes)
    : file_(std::move(capture_path), limit_bytes) {}

void RecordingSink::on_access_unit(const session::AccessUnit& unit) {
  units_ += 1;
  bytes_ += unit.size;
  if (unit.keyframe) keyframes_ += 1;
  if (unit.gap_before.has_value()) {
    gaps_ += 1;
    gap_pending_ = true;
  } else if (gap_pending_) {
    gap_units_ += 1;
    gap_pending_ = false;
  }
  if (unit.size > 0 && unit.data != nullptr) {
    file_.write(unit.data, unit.size);
  }
}

} // namespace hicar7::service
