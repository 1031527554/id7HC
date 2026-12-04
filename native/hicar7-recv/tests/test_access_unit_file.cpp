// SPDX-License-Identifier: GPL-3.0-only
// 访问单元落盘与视频回调计数的测试：逐字节追加、上限丢弃可观测、符号链接拒开、
// 以及"丢数据后第一段"这类 M3 排查要用的计数。
#include "service/access_unit_file.h"

#include "check.h"
#include "common/bytes.h"
#include "common/error.h"

#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using hicar7::common::Bytes;
using hicar7::common::RangeError;
using hicar7::service::AccessUnitFile;
using hicar7::service::RecordingSink;
using hicar7::session::AccessUnit;

namespace {

std::string temp_dir() {
  char templ[] = "/tmp/hicar7-aufile-XXXXXX";
  const char* dir = ::mkdtemp(templ);
  if (dir == nullptr) throw std::runtime_error("mkdtemp failed");
  return std::string(dir);
}

std::string read_file(const std::string& path) {
  const int fd = ::open(path.c_str(), O_RDONLY);
  if (fd < 0) return std::string();
  std::string out;
  char buffer[512];
  ssize_t n;
  while ((n = ::read(fd, buffer, sizeof(buffer))) > 0) out.append(buffer, static_cast<std::size_t>(n));
  ::close(fd);
  return out;
}

AccessUnit unit_of(const Bytes& bytes, bool keyframe, std::optional<std::string> gap = std::nullopt) {
  AccessUnit unit;
  unit.data = bytes.data();
  unit.size = bytes.size();
  unit.keyframe = keyframe;
  unit.gap_before = std::move(gap);
  return unit;
}

} // namespace

HICAR7_TEST(access_unit_file_appends_byte_for_byte) {
  const std::string dir = temp_dir();
  const std::string path = dir + "/out.h264";
  {
    AccessUnitFile file(path, 0);
    CHECK_TRUE(file.is_open());
    const Bytes first = {0x00, 0x00, 0x00, 0x01, 0x67, 0x42};
    const Bytes second = {0x00, 0x00, 0x00, 0x01, 0x68, 0xCE};
    CHECK_TRUE(file.write(first.data(), first.size()));
    CHECK_TRUE(file.write(second.data(), second.size()));
    CHECK_EQ(file.writes(), 2u);
    CHECK_EQ(file.written_bytes(), first.size() + second.size());
    CHECK_EQ(file.dropped_writes(), 0u);
  }
  const std::string content = read_file(path);
  CHECK_EQ(content.size(), std::size_t{12});
  CHECK_EQ(static_cast<std::uint8_t>(content[4]), std::uint8_t{0x67});
  CHECK_EQ(static_cast<std::uint8_t>(content[10]), std::uint8_t{0x68});
  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(access_unit_file_stops_at_the_limit_and_counts) {
  const std::string dir = temp_dir();
  const std::string path = dir + "/out.h264";
  const Bytes sixty(60, 0xAB);
  const Bytes one(1, 0xCD);
  {
    AccessUnitFile file(path, 60);
    CHECK_TRUE(file.write(sixty.data(), sixty.size()));   // 正好到上限
    CHECK_TRUE(!file.write(one.data(), one.size()));      // 再写就超了 → 丢并计数
    CHECK_TRUE(!file.write(sixty.data(), sixty.size()));
    CHECK_EQ(file.writes(), 1u);
    CHECK_EQ(file.written_bytes(), std::size_t{60});
    CHECK_EQ(file.dropped_writes(), 2u);
    CHECK_EQ(file.dropped_bytes(), std::uint64_t{61});
  }
  CHECK_EQ(read_file(path).size(), std::size_t{60}); // 文件没有被写坏/写超
  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(access_unit_file_without_a_path_only_counts) {
  AccessUnitFile file("", 0);
  CHECK_TRUE(!file.is_open());
  const Bytes bytes(16, 1);
  CHECK_TRUE(!file.write(bytes.data(), bytes.size()));
  CHECK_EQ(file.writes(), 0u);
  CHECK_EQ(file.dropped_writes(), 1u);
  CHECK_EQ(file.dropped_bytes(), std::uint64_t{16});
}

HICAR7_TEST(access_unit_file_rejects_a_symlink) {
  const std::string dir = temp_dir();
  const std::string target = dir + "/target.bin";
  const std::string link = dir + "/link.bin";
  {
    AccessUnitFile file(target, 0);
    const Bytes bytes(4, 0x11);
    file.write(bytes.data(), bytes.size());
  }
  CHECK_EQ(::symlink(target.c_str(), link.c_str()), 0);
  CHECK_THROWS(RangeError, AccessUnitFile(link, 0)); // O_NOFOLLOW
  ::unlink(link.c_str());
  ::unlink(target.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(recording_sink_counts_and_captures) {
  const std::string dir = temp_dir();
  const std::string path = dir + "/capture.h264";
  RecordingSink sink(path, 0);

  const Bytes first = {0x00, 0x00, 0x00, 0x01, 0x65, 0x88};   // 关键帧
  const Bytes second = {0x00, 0x00, 0x00, 0x01, 0x41, 0x9A};  // 非关键帧
  const Bytes third = {0x00, 0x00, 0x00, 0x01, 0x41, 0x9B};

  sink.on_access_unit(unit_of(first, true));
  sink.on_access_unit(unit_of(second, false, std::string("前面的片丢了"))); // 丢数据后的第一段
  sink.on_access_unit(unit_of(third, false));

  CHECK_EQ(sink.units(), 3u);
  CHECK_EQ(sink.bytes(), static_cast<std::uint64_t>(first.size() + second.size() + third.size()));
  CHECK_EQ(sink.keyframes(), 1u);
  CHECK_EQ(sink.gaps(), 1u);
  CHECK_EQ(sink.gap_units(), 1u); // 只有紧跟 gap 的那一段算"丢数据后的第一段"

  const std::string content = read_file(path);
  CHECK_EQ(content.size(), first.size() + second.size() + third.size());
  CHECK_EQ(static_cast<std::uint8_t>(content[4]), std::uint8_t{0x65});
  CHECK_EQ(static_cast<std::uint8_t>(content[4 + first.size()]), std::uint8_t{0x41});
  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(recording_sink_with_no_capture_still_counts) {
  RecordingSink sink("", 0);
  const Bytes bytes(8, 0x7F);
  sink.on_access_unit(unit_of(bytes, false));
  CHECK_EQ(sink.units(), 1u);
  CHECK_EQ(sink.bytes(), std::uint64_t{8});
  CHECK_EQ(sink.file().dropped_writes(), 1u); // 没给路径：只计数不写
}
