// SPDX-License-Identifier: GPL-3.0-only
#include "media/video_pipeline.h"

#include <string>

namespace hicar7::media {

VideoPipeline::VideoPipeline(VideoFrameWriter& writer, VideoDecoder& decoder, std::uint32_t max_lead)
    : writer_(writer), decoder_(decoder), max_lead_(max_lead) {
  const std::uint32_t slots = static_cast<std::uint32_t>(writer_.geometry().slots);
  if (max_lead_ < 1) {
    throw RangeError("max_lead 必须至少为 1（0 会让每帧都被丢）");
  }
  if (max_lead_ > slots - 1) {
    throw RangeError("max_lead 最多为 slots-1（" + std::to_string(slots - 1) +
                     "）：超过就会套圈，读者可能看到撕裂帧");
  }
}

bool VideoPipeline::submit_access_unit(const Bytes& access_unit) {
  stats_.access_units += 1;
  if (outstanding_ >= max_lead_) {
    // 丢比撕裂好：写者只能领先 nslot-1 帧，超了就会回到读者正在读的 slot。
    stats_.dropped_lead += 1;
    return false;
  }

  Bytes frame;
  if (!decoder_.decode(access_unit, frame)) {
    stats_.decode_failures += 1;
    return false;
  }
  const std::size_t expected = frame_bytes(writer_.geometry());
  if (frame.size() != expected) {
    stats_.decode_failures += 1;
    return false;
  }

  writer_.write_frame(frame);
  stats_.frames_written += 1;
  stats_.last_seq = writer_.seq();
  outstanding_ += 1;
  if (outstanding_ > stats_.max_lead_seen) stats_.max_lead_seen = outstanding_;
  return true;
}

std::uint32_t VideoPipeline::on_frame_displayed() {
  if (outstanding_ > 0) outstanding_ -= 1;
  return outstanding_;
}

} // namespace hicar7::media
