// SPDX-License-Identifier: GPL-3.0-only
// M3 视频通路骨架：访问单元 → 解码 → 帧文件。
//
// 为什么单独一层：解码本身依赖 M0 的硬解结论（MSDK/VAAPI/平台 SDK），但"拿到访问单元之后
// 怎么安全地写进 mgu-render 的帧文件"与解码器无关，可以先把策略与边界锁死并用假解码器验证。
//
// **写者不能套圈**：帧文件是 nslot 槽环形缓冲，读者读一帧期间写者若写满 nslot 帧就会覆盖它
// （见 docs/media-input-path.md §2.6）。因此本层用 max_lead（"已写但未被应用消费的帧数"）限流：
// 达到上限时**丢弃**新到的访问单元（丢比撕裂好：撕裂会花屏，丢帧只是少一帧）。
#pragma once

#include <cstdint>
#include <string>

#include "common/bytes.h"
#include "common/error.h"
#include "media/frame_file.h"

namespace hicar7::media {

using common::Bytes;
using common::RangeError;

// 解码器接口：输入一个访问单元（H.264 AU），输出恰好 frame_bytes(geometry) 字节的一帧。
// 真解码器在 M0 确认接口后接入；测试用假解码器。
class VideoDecoder {
public:
  virtual ~VideoDecoder() = default;
  // 返回 false 表示这个访问单元解不出帧（参数集、损坏、不支持的 profile…），调用方只计数。
  virtual bool decode(const Bytes& access_unit, Bytes& out_frame) = 0;
  virtual std::string describe() const = 0;
};

struct PipelineStats {
  std::uint64_t access_units = 0;    // 收到的访问单元
  std::uint64_t frames_written = 0;  // 真正写进帧文件的帧
  std::uint64_t dropped_lead = 0;    // 因为写者会套圈而主动丢掉的
  std::uint64_t decode_failures = 0; // 解码失败（含输出长度不对）
  std::uint32_t max_lead_seen = 0;   // 观察到的最大未消费帧数
  std::uint32_t last_seq = 0;        // 帧文件里最后一帧的 seq
};

class VideoPipeline {
public:
  // max_lead 必须 ≥1 且 ≤ slots-1（契约只给了 slots-1 帧余量）。默认 1：最保守，绝不套圈。
  VideoPipeline(VideoFrameWriter& writer, VideoDecoder& decoder, std::uint32_t max_lead = 1);

  // 提交一个访问单元：超限则丢弃；否则解码 → 写帧。返回是否真的写了帧。
  bool submit_access_unit(const Bytes& access_unit);

  // 应用侧报"这一帧已经显示/读走"（对应协议里的帧通知被消费）。返回剩余未消费帧数。
  std::uint32_t on_frame_displayed();

  std::uint32_t outstanding() const { return outstanding_; }
  std::uint32_t max_lead() const { return max_lead_; }
  const PipelineStats& stats() const { return stats_; }
  const VideoGeometry& geometry() const { return writer_.geometry(); }

private:
  VideoFrameWriter& writer_;
  VideoDecoder& decoder_;
  std::uint32_t max_lead_;
  std::uint32_t outstanding_ = 0;
  PipelineStats stats_;
};

} // namespace hicar7::media
