// SPDX-License-Identifier: GPL-3.0-only
// mgu-render 视频帧文件的写者/读者。契约见 frame_file.h 与 mgu-render 的 PROTOCOL.md "Video"。
#include "media/frame_file.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <string>

namespace hicar7::media {
namespace {

std::string errno_text(const char* what, const std::string& path) {
  return std::string(what) + "：" + path + "（" + std::strerror(errno) + "）";
}

void check_side(int value, const char* name) {
  if (value < kMinSide || value > kMaxSide) {
    throw RangeError(std::string(name) + " 必须在 " + std::to_string(kMinSide) + ".." +
                     std::to_string(kMaxSide) + "：" + std::to_string(value));
  }
  if (value % 2 != 0) {
    throw RangeError(std::string(name) + " 必须是偶数：" + std::to_string(value));
  }
}

void pwrite_all(int fd, const void* data, std::size_t size, off_t offset, const std::string& path) {
  const std::uint8_t* bytes = static_cast<const std::uint8_t*>(data);
  std::size_t written = 0;
  while (written < size) {
    const ssize_t n = ::pwrite(fd, bytes + written, size - written, offset + static_cast<off_t>(written));
    if (n <= 0) {
      if (n < 0 && errno == EINTR) continue;
      throw RangeError(errno_text("写帧文件失败", path));
    }
    written += static_cast<std::size_t>(n);
  }
}

void pread_all(int fd, void* data, std::size_t size, off_t offset, const std::string& path) {
  std::uint8_t* bytes = static_cast<std::uint8_t*>(data);
  std::size_t got = 0;
  while (got < size) {
    const ssize_t n = ::pread(fd, bytes + got, size - got, offset + static_cast<off_t>(got));
    if (n == 0) throw RangeError(errno_text("帧文件比头部声明的短", path));
    if (n < 0) {
      if (errno == EINTR) continue;
      throw RangeError(errno_text("读帧文件失败", path));
    }
    got += static_cast<std::size_t>(n);
  }
}

std::uint32_t read_word(const std::uint8_t* header, std::size_t index) {
  const std::uint8_t* p = header + index * 4;
  return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
         (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

} // namespace

void validate_geometry(const VideoGeometry& geometry) {
  check_side(geometry.width, "width");
  check_side(geometry.height, "height");
  if (geometry.slots < 1 || geometry.slots > 4) {
    throw RangeError("slots 必须在 1..4：" + std::to_string(geometry.slots));
  }
}

std::size_t frame_bytes(const VideoGeometry& geometry) {
  validate_geometry(geometry);
  return static_cast<std::size_t>(geometry.width) * static_cast<std::size_t>(geometry.height) * 3 / 2;
}

bool fits_app_limit(const VideoGeometry& geometry, std::size_t limit) {
  validate_geometry(geometry);
  const std::size_t counted =
      static_cast<std::size_t>(geometry.width) * static_cast<std::size_t>(geometry.height) * 3;
  return counted <= limit;
}

bool is_valid_video_path(const std::string& path) {
  const std::string prefix = "/dev/shm/mgu-video-";
  if (path.rfind(prefix, 0) != 0) return false;
  const std::string name = path.substr(prefix.size());
  if (name.empty() || name.size() > 64) return false;
  if (name[0] == '.') return false;
  for (char c : name) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                    c == '-' || c == '_' || c == '.';
    if (!ok) return false;
  }
  return true;
}

// ── VideoFrameWriter

VideoFrameWriter::VideoFrameWriter(const std::string& path, const VideoGeometry& geometry)
    : path_(path), geometry_(geometry) {
  validate_geometry(geometry_);
  // O_NOFOLLOW：渲染器也会拒绝符号链接；我们创建时就不跟随。
  fd_ = ::open(path_.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0666);
  if (fd_ < 0) throw RangeError(errno_text("打开帧文件失败", path_));

  struct stat st {};
  if (::fstat(fd_, &st) != 0) {
    const std::string message = errno_text("查看帧文件失败", path_);
    ::close(fd_);
    fd_ = -1;
    throw RangeError(message);
  }
  if (!S_ISREG(st.st_mode)) {
    ::close(fd_);
    fd_ = -1;
    throw RangeError("帧文件必须是普通文件：" + path_);
  }

  const off_t total = static_cast<off_t>(kHeaderBytes) +
                      static_cast<off_t>(geometry_.slots) * static_cast<off_t>(frame_bytes(geometry_));
  if (::ftruncate(fd_, total) != 0) {
    const std::string message = errno_text("设置帧文件大小失败", path_);
    ::close(fd_);
    fd_ = -1;
    throw RangeError(message);
  }

  // 头部：先写固定字段与零，再写 seq/slot（调用方随后按写序更新）。
  std::uint8_t header[kHeaderBytes] = {0};
  const std::uint32_t words[10] = {kHeaderMagic,
                                   1,
                                   static_cast<std::uint32_t>(geometry_.width),
                                   static_cast<std::uint32_t>(geometry_.height),
                                   0,
                                   0,
                                   static_cast<std::uint32_t>(geometry_.slots),
                                   static_cast<std::uint32_t>(geometry_.matrix),
                                   static_cast<std::uint32_t>(geometry_.range),
                                   static_cast<std::uint32_t>(geometry_.format)};
  for (std::size_t i = 0; i < 10; ++i) {
    header[i * 4 + 0] = static_cast<std::uint8_t>(words[i] & 0xFF);
    header[i * 4 + 1] = static_cast<std::uint8_t>((words[i] >> 8) & 0xFF);
    header[i * 4 + 2] = static_cast<std::uint8_t>((words[i] >> 16) & 0xFF);
    header[i * 4 + 3] = static_cast<std::uint8_t>((words[i] >> 24) & 0xFF);
  }
  pwrite_all(fd_, header, kHeaderBytes, 0, path_);
  // 文件刚建好（或复用）：seq/slot 归零，等价于"还没有帧"。
  seq_ = 0;
  slot_ = 0;
  write_word(4, 0);
  write_word(5, 0);
}

VideoFrameWriter::~VideoFrameWriter() {
  if (fd_ >= 0) ::close(fd_);
}

void VideoFrameWriter::write_word(std::size_t index, std::uint32_t value) {
  std::uint8_t bytes[4];
  bytes[0] = static_cast<std::uint8_t>(value & 0xFF);
  bytes[1] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
  bytes[2] = static_cast<std::uint8_t>((value >> 16) & 0xFF);
  bytes[3] = static_cast<std::uint8_t>((value >> 24) & 0xFF);
  pwrite_all(fd_, bytes, 4, static_cast<off_t>(index * 4), path_);
}

void VideoFrameWriter::write_frame(const std::uint8_t* frame) {
  const std::size_t size = frame_bytes(geometry_);
  // 契约的写序：填 (slot+1)%nslot → 更新 slot → seq+1
  const std::uint32_t next_slot = (slot_ + 1) % static_cast<std::uint32_t>(geometry_.slots);
  pwrite_all(fd_, frame, size,
             static_cast<off_t>(kHeaderBytes + next_slot * size), path_);
  write_word(5, next_slot);
  seq_ += 1;
  write_word(4, seq_);
  slot_ = next_slot;
}

// ── VideoFrameReader

VideoFrameReader::VideoFrameReader(const std::string& path) : path_(path) {
  fd_ = ::open(path_.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd_ < 0) throw RangeError(errno_text("打开帧文件失败", path_));
}

VideoFrameReader::~VideoFrameReader() {
  if (fd_ >= 0) ::close(fd_);
}

bool VideoFrameReader::read_header() {
  std::uint8_t header[kHeaderBytes] = {0};
  try {
    pread_all(fd_, header, kHeaderBytes, 0, path_);
  } catch (const RangeError&) {
    header_ok_ = false;
    return false;
  }
  if (read_word(header, 0) != kHeaderMagic || read_word(header, 1) != 1) {
    header_ok_ = false;
    return false;
  }
  VideoGeometry geometry;
  geometry.width = static_cast<int>(read_word(header, 2));
  geometry.height = static_cast<int>(read_word(header, 3));
  geometry.slots = static_cast<int>(read_word(header, 6));
  geometry.matrix = static_cast<ColorMatrix>(read_word(header, 7));
  geometry.range = static_cast<ColorRange>(read_word(header, 8));
  geometry.format = static_cast<VideoFormat>(read_word(header, 9));
  try {
    validate_geometry(geometry);
  } catch (const RangeError&) {
    header_ok_ = false;
    return false;
  }
  const std::uint32_t slot = read_word(header, 5);
  if (slot >= static_cast<std::uint32_t>(geometry.slots)) {
    header_ok_ = false;
    return false;
  }
  geometry_ = geometry;
  seq_ = read_word(header, 4);
  slot_ = slot;
  header_ok_ = true;
  return true;
}

bool VideoFrameReader::read_frame(Bytes& out) {
  if (!header_ok_ && !read_header()) return false;
  const std::size_t size = frame_bytes(geometry_);
  out.assign(size, 0);
  try {
    pread_all(fd_, out.data(), size,
              static_cast<off_t>(kHeaderBytes + slot_ * size), path_);
  } catch (const RangeError&) {
    return false;
  }
  return true;
}

} // namespace hicar7::media
