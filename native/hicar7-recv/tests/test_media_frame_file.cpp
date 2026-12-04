// SPDX-License-Identifier: GPL-3.0-only
// 视频帧文件（mgu-render "Video" 契约）的测试：头字段逐字节、写序/slot 轮转、读取一致性、
// 路径与几何校验、以及"读到的帧永远是完整一帧"的并发性质。
#include "media/frame_file.h"

#include "check.h"
#include "common/bytes.h"
#include "common/error.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using hicar7::common::Bytes;
using hicar7::common::RangeError;
using hicar7::media::ColorMatrix;
using hicar7::media::ColorRange;
using hicar7::media::frame_bytes;
using hicar7::media::fits_app_limit;
using hicar7::media::is_valid_video_path;
using hicar7::media::validate_geometry;
using hicar7::media::VideoFormat;
using hicar7::media::VideoFrameReader;
using hicar7::media::VideoFrameWriter;
using hicar7::media::VideoGeometry;

namespace {

std::string temp_dir() {
  char templ[] = "/tmp/hicar7-media-XXXXXX";
  const char* dir = ::mkdtemp(templ);
  if (dir == nullptr) throw std::runtime_error("mkdtemp failed");
  return std::string(dir);
}

VideoGeometry geometry_720p(int slots = 3) {
  VideoGeometry g;
  g.width = 1280;
  g.height = 720;
  g.format = VideoFormat::NV12;
  g.matrix = ColorMatrix::BT709;
  g.range = ColorRange::Full;
  g.slots = slots;
  return g;
}

std::uint32_t read_u32_at(const std::string& path, off_t offset) {
  const int fd = ::open(path.c_str(), O_RDONLY);
  if (fd < 0) throw std::runtime_error("open failed");
  std::uint8_t buf[4] = {0};
  const ssize_t n = ::pread(fd, buf, 4, offset);
  ::close(fd);
  if (n != 4) throw std::runtime_error("pread failed");
  return static_cast<std::uint32_t>(buf[0]) | (static_cast<std::uint32_t>(buf[1]) << 8) |
         (static_cast<std::uint32_t>(buf[2]) << 16) | (static_cast<std::uint32_t>(buf[3]) << 24);
}

} // namespace

HICAR7_TEST(media_geometry_validation) {
  VideoGeometry good = geometry_720p();
  validate_geometry(good); // 不抛

  VideoGeometry odd = geometry_720p();
  odd.width = 1281;
  CHECK_THROWS(RangeError, validate_geometry(odd));

  VideoGeometry small = geometry_720p();
  small.height = 15;
  CHECK_THROWS(RangeError, validate_geometry(small));

  VideoGeometry big = geometry_720p();
  big.width = 2050;
  CHECK_THROWS(RangeError, validate_geometry(big));

  VideoGeometry no_slots = geometry_720p();
  no_slots.slots = 0;
  CHECK_THROWS(RangeError, validate_geometry(no_slots));

  VideoGeometry too_many = geometry_720p();
  too_many.slots = 5;
  CHECK_THROWS(RangeError, validate_geometry(too_many));
}

HICAR7_TEST(media_frame_sizes_and_limits) {
  CHECK_EQ(frame_bytes(geometry_720p()), std::size_t{1280 * 720 * 3 / 2});
  VideoGeometry g1080 = geometry_720p();
  g1080.width = 1920;
  g1080.height = 1080;
  CHECK_EQ(frame_bytes(g1080), std::size_t{3110400});
  CHECK_TRUE(fits_app_limit(g1080)); // 6.2 MB（按 w*h*3）< 12 MiB

  VideoGeometry max_square = geometry_720p();
  max_square.width = 2048;
  max_square.height = 2048;
  CHECK_TRUE(fits_app_limit(max_square)); // 恰好 12 MiB，属于上限内
  CHECK_TRUE(!fits_app_limit(max_square, 4 * 1024 * 1024)); // 自定义上限时拒绝
}

HICAR7_TEST(media_path_validation) {
  CHECK_TRUE(is_valid_video_path("/dev/shm/mgu-video-hicar7"));
  CHECK_TRUE(is_valid_video_path("/dev/shm/mgu-video-a.b_c-1"));
  CHECK_TRUE(!is_valid_video_path("/dev/shm/mgu-video-"));           // 没有名字
  CHECK_TRUE(!is_valid_video_path("/dev/shm/mgu-video-.hidden"));    // 以点开头
  CHECK_TRUE(!is_valid_video_path("/tmp/mgu-video-hicar7"));         // 前缀不对
  CHECK_TRUE(!is_valid_video_path("/dev/shm/mgu-video-a/b"));        // 含斜杠
  CHECK_TRUE(!is_valid_video_path("/dev/shm/mgu-video-a b"));        // 含空格
  std::string long_name = "/dev/shm/mgu-video-";
  long_name.append(65, 'a');
  CHECK_TRUE(!is_valid_video_path(long_name)); // 名字超 64 字符
}

HICAR7_TEST(media_header_layout_matches_contract) {
  const std::string dir = temp_dir();
  const std::string path = dir + "/frame.bin";
  {
    VideoFrameWriter writer(path, geometry_720p());
    Bytes frame(frame_bytes(geometry_720p()), 0x7F);
    writer.write_frame(frame);
    CHECK_EQ(writer.seq(), 1u);
    CHECK_EQ(writer.slot(), 1u); // 第一帧进 slot 1（初始 slot=0）
  }
  CHECK_EQ(read_u32_at(path, 0), 0x4656474du);          // magic "MGVF"
  CHECK_EQ(read_u32_at(path, 4), 1u);                   // version
  CHECK_EQ(read_u32_at(path, 8), 1280u);                // width
  CHECK_EQ(read_u32_at(path, 12), 720u);                // height
  CHECK_EQ(read_u32_at(path, 16), 1u);                  // seq
  CHECK_EQ(read_u32_at(path, 20), 1u);                  // slot
  CHECK_EQ(read_u32_at(path, 24), 3u);                  // nslot
  CHECK_EQ(read_u32_at(path, 28), static_cast<std::uint32_t>(ColorMatrix::BT709));
  CHECK_EQ(read_u32_at(path, 32), static_cast<std::uint32_t>(ColorRange::Full));
  CHECK_EQ(read_u32_at(path, 36), static_cast<std::uint32_t>(VideoFormat::NV12));
  for (off_t word = 10; word < 16; ++word) {
    CHECK_EQ(read_u32_at(path, word * 4), 0u); // 10..15 必须为零
  }
  // 文件大小 = 头 + nslot 帧
  struct stat st {};
  CHECK_EQ(::stat(path.c_str(), &st), 0);
  CHECK_EQ(static_cast<std::size_t>(st.st_size),
           std::size_t{64} + 3 * frame_bytes(geometry_720p()));
  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(media_slot_rotation_and_content_round_trip) {
  const std::string dir = temp_dir();
  const std::string path = dir + "/frame.bin";
  const VideoGeometry geo = geometry_720p();
  const std::size_t size = frame_bytes(geo);
  VideoFrameWriter writer(path, geo);

  const std::uint32_t expected_slots[4] = {1, 2, 0, 1}; // nslot=3 的轮转
  VideoFrameReader reader(path);
  for (std::uint32_t i = 0; i < 4; ++i) {
    Bytes frame(size, static_cast<std::uint8_t>(0x10 + i));
    writer.write_frame(frame);
    CHECK_EQ(writer.seq(), i + 1);
    CHECK_EQ(writer.slot(), expected_slots[i]);
    CHECK_TRUE(reader.read_header());
    CHECK_EQ(reader.seq(), i + 1);
    CHECK_EQ(reader.slot(), expected_slots[i]);
    Bytes back;
    CHECK_TRUE(reader.read_frame(back));
    CHECK_EQ(back.size(), size);
    CHECK_EQ(back[0], static_cast<std::uint8_t>(0x10 + i));
    CHECK_EQ(back[size - 1], static_cast<std::uint8_t>(0x10 + i));
  }
  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(media_reader_rejects_bad_header) {
  const std::string dir = temp_dir();
  const std::string path = dir + "/frame.bin";
  { VideoFrameWriter writer(path, geometry_720p()); }
  // 破坏 magic
  const int fd = ::open(path.c_str(), O_RDWR);
  CHECK_TRUE(fd >= 0);
  if (fd >= 0) {
    const std::uint8_t zero[4] = {0, 0, 0, 0};
    (void)::pwrite(fd, zero, 4, 0);
    ::close(fd);
  }
  VideoFrameReader reader(path);
  CHECK_TRUE(!reader.read_header());
  Bytes out;
  CHECK_TRUE(!reader.read_frame(out));
  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(media_writer_rejects_non_regular_and_symlink) {
  // 字符设备（/dev/null）不是普通文件
  CHECK_THROWS(RangeError, VideoFrameWriter("/dev/null", geometry_720p()));

  const std::string dir = temp_dir();
  const std::string target = dir + "/target.bin";
  const std::string link = dir + "/link.bin";
  { VideoFrameWriter writer(target, geometry_720p()); }
  CHECK_EQ(::symlink(target.c_str(), link.c_str()), 0);
  // O_NOFOLLOW：打开符号链接必须失败（渲染器同样拒绝跟随链接）
  CHECK_THROWS(RangeError, VideoFrameWriter(link, geometry_720p()));
  ::unlink(link.c_str());
  ::unlink(target.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(media_published_frame_is_complete_before_it_is_visible) {
  // 契约要的是"数据完整后才公布 slot/seq"；读者按公布的 slot 取帧就必须拿到完整一帧。
  // 这条用**交替推进**验证（写者写完一帧 → 通知 → 读者读 → 回执），因此完全不依赖时序猜测：
  // 之前那版"并发+节流"的写法会让读者手里的头变旧（写者可能已绕回同一 slot），
  // 从而误报撕裂——那是测试的问题，不是 frame_file 的问题（机制与边界见 docs/media-input-path.md §2.6）。
  const std::string dir = temp_dir();
  const std::string path = dir + "/frame.bin";
  VideoGeometry geo = geometry_720p();
  geo.width = 64;
  geo.height = 64;
  const std::size_t size = frame_bytes(geo);
  {
    const int fd = ::open(path.c_str(), O_CREAT | O_WRONLY, 0666);
    CHECK_TRUE(fd >= 0);
    if (fd >= 0) ::close(fd);
  }

  constexpr int kFrames = 200;
  std::mutex mutex;
  std::condition_variable cv;
  int published = 0;
  int acked = 0;
  int failures = 0;

  std::thread producer([&] {
    VideoFrameWriter writer(path, geo);
    for (int i = 1; i <= kFrames; ++i) {
      Bytes frame(size, static_cast<std::uint8_t>(i & 0xFF));
      writer.write_frame(frame);
      {
        std::lock_guard<std::mutex> guard(mutex);
        published = i;
      }
      cv.notify_all();
      std::unique_lock<std::mutex> guard(mutex);
      cv.wait(guard, [&] { return acked >= i; });
    }
  });

  std::thread consumer([&] {
    VideoFrameReader reader(path);
    for (int i = 1; i <= kFrames; ++i) {
      {
        std::unique_lock<std::mutex> guard(mutex);
        cv.wait(guard, [&] { return published >= i; });
      }
      int local_failures = 0;
      if (!reader.read_header()) {
        ++local_failures;
      } else {
        // 公布值必须与这一帧对应：seq = i，slot = i % nslot
        if (reader.seq() != static_cast<std::uint32_t>(i)) ++local_failures;
        if (reader.slot() != static_cast<std::uint32_t>(i % geo.slots)) ++local_failures;
        Bytes frame;
        if (!reader.read_frame(frame)) {
          ++local_failures;
        } else {
          const std::uint8_t expected = static_cast<std::uint8_t>(i & 0xFF);
          for (std::size_t k = 0; k < frame.size(); ++k) {
            if (frame[k] != expected) {
              ++local_failures;
              break;
            }
          }
        }
      }
      {
        std::lock_guard<std::mutex> guard(mutex);
        failures += local_failures;
        acked = i;
      }
      cv.notify_all();
    }
  });

  producer.join();
  consumer.join();
  CHECK_EQ(failures, 0);
  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}
