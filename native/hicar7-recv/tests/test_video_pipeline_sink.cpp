// SPDX-License-Identifier: GPL-3.0-only
// M3 通路汇点的测试：没有解码器时"只落盘/计数"（诚实），有解码器时写帧并通知应用，
// 限流必须等应用 `frame_shown()` 才放行下一帧，且**解码失败不影响留证**（访问单元照样落盘）。
#include "service/video_pipeline_sink.h"

#include "check.h"
#include "common/bytes.h"
#include "common/error.h"
#include "media/frame_file.h"

#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

#include <fcntl.h>
#include <unistd.h>

using hicar7::common::Bytes;
using hicar7::media::VideoDecoder;
using hicar7::media::VideoFormat;
using hicar7::media::VideoFrameReader;
using hicar7::media::VideoGeometry;
using hicar7::service::PipelineVideoSink;
using hicar7::session::AccessUnit;

namespace {

std::string temp_dir() {
  char templ[] = "/tmp/hicar7-pipesink-XXXXXX";
  const char* dir = ::mkdtemp(templ);
  if (dir == nullptr) throw std::runtime_error("mkdtemp failed");
  return std::string(dir);
}

VideoGeometry geometry_64() {
  VideoGeometry geometry;
  geometry.width = 64;
  geometry.height = 64;
  geometry.format = VideoFormat::NV12;
  geometry.slots = 3;
  return geometry;
}

class FakeDecoder : public VideoDecoder {
public:
  bool decode(const Bytes& access_unit, Bytes& out_frame) override {
    ++calls;
    if (fail_next) {
      fail_next = false;
      return false;
    }
    const std::uint8_t value = access_unit.empty() ? 0 : access_unit[0];
    out_frame.assign(expected_size, value);
    return true;
  }
  std::string describe() const override { return "FakeDecoder"; }

  std::size_t expected_size = 64 * 64 * 3 / 2;
  int calls = 0;
  bool fail_next = false;
};

AccessUnit unit_of(const Bytes& bytes, bool keyframe, std::optional<std::string> gap = std::nullopt) {
  AccessUnit unit;
  unit.data = bytes.data();
  unit.size = bytes.size();
  unit.keyframe = keyframe;
  unit.gap_before = std::move(gap);
  return unit;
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

} // namespace

HICAR7_TEST(video_sink_without_decoder_only_captures) {
  const std::string dir = temp_dir();
  const std::string capture = dir + "/in.h264";
  PipelineVideoSink::Options options;
  options.capture_path = capture;
  options.frame_path = dir + "/frames.bin";
  options.geometry = geometry_64();
  PipelineVideoSink sink(options, /*decoder=*/nullptr);

  CHECK_TRUE(!sink.has_decoder());
  const Bytes first = {0x00, 0x00, 0x00, 0x01, 0x65};
  const Bytes second = {0x00, 0x00, 0x00, 0x01, 0x41};
  sink.on_access_unit(unit_of(first, true));
  sink.on_access_unit(unit_of(second, false));

  CHECK_EQ(sink.units(), 2u);
  CHECK_EQ(sink.keyframes(), 1u);
  CHECK_EQ(sink.frames_written(), 0u);
  CHECK_EQ(sink.skipped_no_decoder(), 2u);
  CHECK_EQ(sink.skipped_no_frame_path(), 0u);
  CHECK_EQ(read_file(capture).size(), first.size() + second.size()); // 码流照样留证
  ::unlink(capture.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(video_sink_with_decoder_writes_frames_and_notifies) {
  const std::string dir = temp_dir();
  const std::string frames = dir + "/frames.bin";
  FakeDecoder decoder;
  PipelineVideoSink::Options options;
  options.frame_path = frames;
  options.geometry = geometry_64();
  options.max_lead = 1;
  std::vector<std::string> notified;
  options.on_frame = [&notified](std::uint32_t seq, int width, int height, int format) {
    notified.push_back(std::to_string(seq) + ":" + std::to_string(width) + "x" +
                       std::to_string(height) + ":" + std::to_string(format));
  };
  PipelineVideoSink sink(options, &decoder);

  CHECK_TRUE(sink.has_decoder());
  const Bytes au = {0x5A, 0x00, 0x00, 0x01};
  sink.on_access_unit(unit_of(au, true));

  CHECK_EQ(sink.frames_written(), 1u);
  CHECK_EQ(sink.frames_notified(), 1u);
  CHECK_EQ(notified.size(), std::size_t{1});
  if (!notified.empty()) CHECK_EQ(notified[0], std::string("1:64x64:1")); // seq:宽x高:format(NV12=1)
  CHECK_TRUE(sink.pipeline_stats() != nullptr && sink.pipeline_stats()->last_seq == 1u);

  VideoFrameReader reader(frames);
  CHECK_TRUE(reader.read_header());
  CHECK_EQ(reader.seq(), 1u);
  CHECK_EQ(reader.geometry().width, 64);

  ::unlink(frames.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(video_sink_limits_the_lead_until_the_frame_is_shown) {
  const std::string dir = temp_dir();
  FakeDecoder decoder;
  PipelineVideoSink::Options options;
  options.frame_path = dir + "/frames.bin";
  options.geometry = geometry_64();
  options.max_lead = 1;
  PipelineVideoSink sink(options, &decoder);

  const Bytes one = {0x11, 0x00, 0x00, 0x01};
  const Bytes two = {0x22, 0x00, 0x00, 0x01};
  const Bytes three = {0x33, 0x00, 0x00, 0x01};
  sink.on_access_unit(unit_of(one, true));
  sink.on_access_unit(unit_of(two, true));   // 未显示 → 被限流丢掉
  sink.on_access_unit(unit_of(three, true)); // 同上
  CHECK_EQ(sink.frames_written(), 1u);
  CHECK_EQ(sink.frames_shown(), 0u);

  sink.on_frame_shown(); // 应用说"这一帧显示了" → 放行下一帧
  sink.on_access_unit(unit_of(two, true));
  CHECK_EQ(sink.frames_written(), 2u);
  CHECK_EQ(sink.frames_shown(), 1u);
  CHECK_TRUE(sink.pipeline_stats() != nullptr && sink.pipeline_stats()->dropped_lead >= 2u);

  ::unlink((dir + "/frames.bin").c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(video_sink_counts_decode_failures_but_still_captures) {
  const std::string dir = temp_dir();
  const std::string capture = dir + "/in.h264";
  FakeDecoder decoder;
  decoder.fail_next = true;
  PipelineVideoSink::Options options;
  options.capture_path = capture;
  options.frame_path = dir + "/frames.bin";
  options.geometry = geometry_64();
  PipelineVideoSink sink(options, &decoder);

  const Bytes au = {0x77, 0x00, 0x00, 0x01};
  sink.on_access_unit(unit_of(au, false));
  CHECK_EQ(sink.frames_written(), 0u);
  CHECK_EQ(sink.frames_notified(), 0u);
  CHECK_TRUE(sink.pipeline_stats() != nullptr && sink.pipeline_stats()->decode_failures == 1u);
  CHECK_EQ(sink.units(), 1u);                          // 回调照样计数
  CHECK_EQ(read_file(capture).size(), au.size());       // 解码失败也留了证

  ::unlink(capture.c_str());
  ::unlink((dir + "/frames.bin").c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(video_sink_reports_a_missing_frame_path_separately) {
  const std::string dir = temp_dir();
  FakeDecoder decoder;
  PipelineVideoSink::Options options;
  options.capture_path = dir + "/in.h264";
  options.frame_path = ""; // 有解码器但没有帧文件路径：应该单独计数，而不是静默什么都不做
  options.geometry = geometry_64();
  PipelineVideoSink sink(options, &decoder);

  CHECK_TRUE(sink.has_decoder());
  const Bytes au = {0x01, 0x02, 0x03};
  sink.on_access_unit(unit_of(au, false));
  CHECK_EQ(sink.frames_written(), 0u);
  CHECK_EQ(sink.skipped_no_frame_path(), 1u);
  CHECK_EQ(sink.skipped_no_decoder(), 0u);

  ::unlink((dir + "/in.h264").c_str());
  ::rmdir(dir.c_str());
}
