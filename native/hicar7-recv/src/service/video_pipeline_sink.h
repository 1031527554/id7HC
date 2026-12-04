// SPDX-License-Identifier: GPL-3.0-only
// 投屏访问单元 → M3 通路：可选解码 → 写 mgu-render 的帧文件 → 通知应用。
//
// **没有解码器时只落盘/计数，并明确报告"没有解码器"**——不假装出画面（硬解接口要等 M0 结论）。
// 一旦 M0 给出结论，只需要实现一个 `media::VideoDecoder` 并在这里注入即可，通路其余部分都已就位。
//
// 限流：帧文件是 nslot 环形缓冲，写者不能套圈（见 docs/media-input-path.md §2.6）。这里复用
// `media::VideoPipeline` 的 `max_lead`（默认 1），并由应用回 `{"op":"frameShown","seq":N}` 放行。
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "media/frame_file.h"
#include "media/video_pipeline.h"
#include "service/access_unit_file.h"
#include "session/layers.h"

namespace hicar7::service {

class PipelineVideoSink : public session::VideoSink {
public:
  struct Options {
    std::string capture_path;                     // 访问单元落盘（空 = 不落盘，只计数）
    std::size_t capture_limit_bytes = 0;          // 0 = 不限
    std::string frame_path;                       // 帧文件路径（空 = 不写帧）
    media::VideoGeometry geometry;                // 协商出的画面尺寸/格式
    std::uint32_t max_lead = 1;                   // 允许"已写未被应用显示"的帧数
    // 每写出一帧通知应用（在协议线程上调用；实现方负责投递到应用侧）
    std::function<void(std::uint32_t seq, int width, int height, int format)> on_frame;
  };

  // decoder 可以为 nullptr：那就只落盘/计数（`has_decoder()` 为 false）。
  // 不持有 decoder 的所有权。
  PipelineVideoSink(Options options, media::VideoDecoder* decoder);
  ~PipelineVideoSink() override;

  PipelineVideoSink(const PipelineVideoSink&) = delete;
  PipelineVideoSink& operator=(const PipelineVideoSink&) = delete;

  void on_access_unit(const session::AccessUnit& unit) override;

  // 应用报"这一帧已经显示"：放行下一帧（限流窗口前移）。
  void on_frame_shown();

  bool has_decoder() const { return has_decoder_; }        // 是否**注入了**解码器（不代表一定能出画面）
  bool can_write_frames() const { return pipeline_ != nullptr; } // 解码器与帧文件路径都具备
  std::uint64_t units() const { return capture_.units(); }
  std::uint64_t bytes() const { return capture_.bytes(); }
  std::uint64_t keyframes() const { return capture_.keyframes(); }
  std::uint64_t gaps() const { return capture_.gaps(); }
  std::uint64_t frames_written() const { return frames_written_; }
  std::uint64_t frames_notified() const { return frames_notified_; }
  std::uint64_t frames_shown() const { return frames_shown_; }
  std::uint64_t skipped_no_decoder() const { return skipped_no_decoder_; }
  std::uint64_t skipped_no_frame_path() const { return skipped_no_frame_path_; }
  const media::PipelineStats* pipeline_stats() const {
    return pipeline_ ? &pipeline_->stats() : nullptr;
  }
  RecordingSink& capture() { return capture_; }

private:
  Options options_;
  RecordingSink capture_;
  std::unique_ptr<media::VideoFrameWriter> writer_;
  std::unique_ptr<media::VideoPipeline> pipeline_;
  bool has_decoder_ = false;
  std::uint64_t frames_written_ = 0;
  std::uint64_t frames_notified_ = 0;
  std::uint64_t frames_shown_ = 0;
  std::uint64_t skipped_no_decoder_ = 0;
  std::uint64_t skipped_no_frame_path_ = 0;
};

} // namespace hicar7::service
