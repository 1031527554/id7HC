// SPDX-License-Identifier: GPL-3.0-only
// M3 视频通路的策略测试：限流（宁可丢帧也不让写者套圈）、统计、以及"读者永远看到完整一帧"。
// 解码器是假的（真解码器等 M0 硬解结论），被测的是策略与边界。
#include "media/video_pipeline.h"

#include "check.h"
#include "common/bytes.h"
#include "common/error.h"
#include "media/frame_file.h"

#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>

#include <unistd.h>

using hicar7::common::Bytes;
using hicar7::common::RangeError;
using hicar7::media::frame_bytes;
using hicar7::media::VideoDecoder;
using hicar7::media::VideoFormat;
using hicar7::media::VideoFrameReader;
using hicar7::media::VideoFrameWriter;
using hicar7::media::VideoGeometry;
using hicar7::media::VideoPipeline;

namespace {

std::string temp_dir() {
  char templ[] = "/tmp/hicar7-pipeline-XXXXXX";
  const char* dir = ::mkdtemp(templ);
  if (dir == nullptr) throw std::runtime_error("mkdtemp failed");
  return std::string(dir);
}

VideoGeometry geometry_720p(int slots = 3) {
  VideoGeometry g;
  g.width = 1280;
  g.height = 720;
  g.format = VideoFormat::NV12;
  g.slots = slots;
  return g;
}

// 假解码器：把访问单元的首字节铺满整帧（喂什么一眼能看出来）。
class FakeDecoder : public VideoDecoder {
public:
  explicit FakeDecoder(std::size_t frame_size) : frame_size_(frame_size) {}

  bool decode(const Bytes& access_unit, Bytes& out_frame) override {
    ++calls;
    if (fail_next) {
      fail_next = false;
      return false;
    }
    if (wrong_size_next) {
      wrong_size_next = false;
      out_frame.assign(frame_size_ - 1, 0xAA);
      return true;
    }
    const std::uint8_t value = access_unit.empty() ? 0 : access_unit[0];
    out_frame.assign(frame_size_, value);
    return true;
  }

  std::string describe() const override { return "FakeDecoder"; }

  int calls = 0;
  bool fail_next = false;
  bool wrong_size_next = false;

private:
  std::size_t frame_size_;
};

Bytes access_unit(std::uint8_t value) { return Bytes{value, 0x00, 0x00, 0x01}; }

} // namespace

HICAR7_TEST(media_pipeline_max_lead_is_bounded_by_slots) {
  const std::string dir = temp_dir();
  const std::string path = dir + "/frame.bin";
  VideoGeometry geo = geometry_720p();
  FakeDecoder decoder(frame_bytes(geo));
  VideoFrameWriter writer(path, geo);

  // 0 会让每帧都被丢；slots(=3) 及以上会套圈：两者都必须拒绝
  CHECK_THROWS(RangeError, VideoPipeline(writer, decoder, 0));
  CHECK_THROWS(RangeError, VideoPipeline(writer, decoder, 3));
  CHECK_THROWS(RangeError, VideoPipeline(writer, decoder, 4));
  VideoPipeline one(writer, decoder, 1);
  CHECK_EQ(one.max_lead(), 1u);
  VideoPipeline two(writer, decoder, 2);
  CHECK_EQ(two.max_lead(), 2u);

  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(media_pipeline_writes_frames_when_consumed) {
  const std::string dir = temp_dir();
  const std::string path = dir + "/frame.bin";
  VideoGeometry geo = geometry_720p();
  FakeDecoder decoder(frame_bytes(geo));
  VideoFrameWriter writer(path, geo);
  VideoPipeline pipeline(writer, decoder, 1);

  for (std::uint8_t i = 1; i <= 3; ++i) {
    CHECK_TRUE(pipeline.submit_access_unit(access_unit(0x10 + i)));
    CHECK_EQ(pipeline.outstanding(), 1u);
    pipeline.on_frame_displayed();
    CHECK_EQ(pipeline.outstanding(), 0u);
  }
  CHECK_EQ(pipeline.stats().access_units, 3u);
  CHECK_EQ(pipeline.stats().frames_written, 3u);
  CHECK_EQ(pipeline.stats().dropped_lead, 0u);
  CHECK_EQ(pipeline.stats().decode_failures, 0u);
  CHECK_EQ(pipeline.stats().max_lead_seen, 1u);
  CHECK_EQ(pipeline.stats().last_seq, 3u);
  CHECK_EQ(writer.seq(), 3u);

  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(media_pipeline_drops_instead_of_lapping) {
  const std::string dir = temp_dir();
  const std::string path = dir + "/frame.bin";
  VideoGeometry geo = geometry_720p();
  FakeDecoder decoder(frame_bytes(geo));
  VideoFrameWriter writer(path, geo);
  VideoPipeline pipeline(writer, decoder, 1);

  CHECK_TRUE(pipeline.submit_access_unit(access_unit(0x21)));
  CHECK_TRUE(!pipeline.submit_access_unit(access_unit(0x22))); // 未消费 → 丢
  CHECK_TRUE(!pipeline.submit_access_unit(access_unit(0x23)));
  CHECK_EQ(pipeline.stats().access_units, 3u);
  CHECK_EQ(pipeline.stats().frames_written, 1u);
  CHECK_EQ(pipeline.stats().dropped_lead, 2u);
  CHECK_EQ(pipeline.stats().max_lead_seen, 1u);

  // 消费一帧后又能写一帧
  pipeline.on_frame_displayed();
  CHECK_TRUE(pipeline.submit_access_unit(access_unit(0x24)));
  CHECK_EQ(pipeline.stats().frames_written, 2u);
  CHECK_EQ(pipeline.stats().dropped_lead, 2u);

  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(media_pipeline_allows_two_in_flight_when_configured) {
  const std::string dir = temp_dir();
  const std::string path = dir + "/frame.bin";
  VideoGeometry geo = geometry_720p();
  FakeDecoder decoder(frame_bytes(geo));
  VideoFrameWriter writer(path, geo);
  VideoPipeline pipeline(writer, decoder, 2); // slots=3 → 余量 2，允许

  CHECK_TRUE(pipeline.submit_access_unit(access_unit(0x31)));
  CHECK_TRUE(pipeline.submit_access_unit(access_unit(0x32)));
  CHECK_TRUE(!pipeline.submit_access_unit(access_unit(0x33))); // 第三帧必须丢
  CHECK_EQ(pipeline.stats().frames_written, 2u);
  CHECK_EQ(pipeline.stats().dropped_lead, 1u);
  CHECK_EQ(pipeline.stats().max_lead_seen, 2u);

  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(media_pipeline_counts_decode_failures_and_bad_sizes) {
  const std::string dir = temp_dir();
  const std::string path = dir + "/frame.bin";
  VideoGeometry geo = geometry_720p();
  FakeDecoder decoder(frame_bytes(geo));
  VideoFrameWriter writer(path, geo);
  VideoPipeline pipeline(writer, decoder, 1);

  decoder.fail_next = true;
  CHECK_TRUE(!pipeline.submit_access_unit(access_unit(0x41)));
  CHECK_EQ(pipeline.stats().decode_failures, 1u);
  CHECK_EQ(pipeline.stats().frames_written, 0u);
  CHECK_EQ(pipeline.outstanding(), 0u); // 解码失败不占限流额度

  decoder.wrong_size_next = true;
  CHECK_TRUE(!pipeline.submit_access_unit(access_unit(0x42)));
  CHECK_EQ(pipeline.stats().decode_failures, 2u);
  CHECK_EQ(pipeline.stats().frames_written, 0u);

  CHECK_TRUE(pipeline.submit_access_unit(access_unit(0x43)));
  CHECK_EQ(pipeline.stats().frames_written, 1u);
  CHECK_EQ(decoder.calls, 3);

  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(media_pipeline_on_frame_displayed_does_not_underflow) {
  const std::string dir = temp_dir();
  const std::string path = dir + "/frame.bin";
  VideoGeometry geo = geometry_720p();
  FakeDecoder decoder(frame_bytes(geo));
  VideoFrameWriter writer(path, geo);
  VideoPipeline pipeline(writer, decoder, 1);

  for (int i = 0; i < 5; ++i) CHECK_EQ(pipeline.on_frame_displayed(), 0u);
  CHECK_EQ(pipeline.outstanding(), 0u);

  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(media_pipeline_written_frames_are_readable) {
  const std::string dir = temp_dir();
  const std::string path = dir + "/frame.bin";
  const VideoGeometry geo = geometry_720p();
  FakeDecoder decoder(frame_bytes(geo));
  VideoFrameWriter writer(path, geo);
  VideoPipeline pipeline(writer, decoder, 1);

  for (std::uint8_t i = 1; i <= 5; ++i) {
    pipeline.submit_access_unit(access_unit(0x50 + i));
    pipeline.on_frame_displayed();
  }
  VideoFrameReader reader(path);
  CHECK_TRUE(reader.read_header());
  CHECK_EQ(reader.seq(), pipeline.stats().last_seq);
  Bytes frame;
  CHECK_TRUE(reader.read_frame(frame));
  CHECK_EQ(frame.size(), frame_bytes(geo));
  CHECK_EQ(frame[0], std::uint8_t{0x55}); // 最后一帧 = 最后一个访问单元
  CHECK_EQ(frame.back(), std::uint8_t{0x55});

  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(media_pipeline_reader_never_sees_a_torn_frame) {
  // 交替推进（写一帧 → 读一帧 → 消费）：在 max_lead ≤ slots-1 下，读者必须永远拿到完整帧。
  const std::string dir = temp_dir();
  const std::string path = dir + "/frame.bin";
  VideoGeometry geo = geometry_720p();
  geo.width = 64;
  geo.height = 64;
  FakeDecoder decoder(frame_bytes(geo));
  VideoFrameWriter writer(path, geo);
  VideoPipeline pipeline(writer, decoder, 1);
  VideoFrameReader reader(path);

  int torn = 0;
  int read = 0;
  for (std::uint8_t i = 1; i <= 120; ++i) {
    const std::uint8_t value = static_cast<std::uint8_t>(0x60 + (i % 32));
    CHECK_TRUE(pipeline.submit_access_unit(access_unit(value)));
    if (!reader.read_header()) {
      ++torn;
      continue;
    }
    Bytes frame;
    if (!reader.read_frame(frame)) {
      ++torn;
      continue;
    }
    const std::uint8_t first = frame[0];
    for (std::size_t k = 1; k < frame.size(); ++k) {
      if (frame[k] != first) {
        ++torn;
        break;
      }
    }
    if (first != value) ++torn; // 头公布的 slot 必须正好是刚写的那一帧
    ++read;
    pipeline.on_frame_displayed();
  }
  CHECK_EQ(read, 120);
  CHECK_EQ(torn, 0);
  CHECK_EQ(pipeline.stats().dropped_lead, 0u);

  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}
