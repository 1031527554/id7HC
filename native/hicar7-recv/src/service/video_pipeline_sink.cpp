// SPDX-License-Identifier: GPL-3.0-only
#include "service/video_pipeline_sink.h"

#include <cstdint>

namespace hicar7::service {

PipelineVideoSink::PipelineVideoSink(Options options, media::VideoDecoder* decoder)
    : options_(std::move(options)), capture_(options_.capture_path, options_.capture_limit_bytes) {
  has_decoder_ = decoder != nullptr;
  // 只有"有帧文件路径 + 有解码器"时才建写入器与通路：缺任何一半都只落盘/计数（诚实）
  if (decoder == nullptr || options_.frame_path.empty()) return;
  writer_ = std::make_unique<media::VideoFrameWriter>(options_.frame_path, options_.geometry);
  pipeline_ = std::make_unique<media::VideoPipeline>(*writer_, *decoder, options_.max_lead);
}

PipelineVideoSink::~PipelineVideoSink() = default;

void PipelineVideoSink::on_access_unit(const session::AccessUnit& unit) {
  // 访问单元永远先落盘/计数：无论有没有解码器，"码流拿到了没有、丢了多少"都要留证
  capture_.on_access_unit(unit);

  if (pipeline_ == nullptr) {
    // 两种"还没法出画面"的情况分开计数，实机排查时一眼能看出缺的是解码器还是帧文件路径
    if (!has_decoder_) {
      skipped_no_decoder_ += 1;
    } else {
      skipped_no_frame_path_ += 1;
    }
    return;
  }
  if (unit.data == nullptr || unit.size == 0) return;

  const common::Bytes access_unit(unit.data, unit.data + unit.size); // 复制：管线的接口要 Bytes
  if (!pipeline_->submit_access_unit(access_unit)) return;           // 被限流丢掉或解码失败
  frames_written_ += 1;
  const media::VideoGeometry& geometry = writer_->geometry();
  if (options_.on_frame) {
    options_.on_frame(writer_->seq(), geometry.width, geometry.height,
                      static_cast<int>(geometry.format));
    frames_notified_ += 1;
  }
}

void PipelineVideoSink::on_frame_shown() {
  frames_shown_ += 1;
  if (pipeline_ != nullptr) pipeline_->on_frame_displayed();
}

} // namespace hicar7::service
