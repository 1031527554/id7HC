// SPDX-License-Identifier: GPL-3.0-only
// VA-API H.264 解码器：把访问单元解成 NV12 帧。
//
// 分层：`media::VideoDecoder` 是通路层的接口（decode(au, out_frame)），本文件实现它。
// VA 调用全部走**可注入的函数表**（`media::va_api.h`）——于是解码逻辑能在没有 GPU、
// 没有 libva 的机器上被假表测到。
//
// 本实现的范围与已知限制（都写进 docs/vaapi-decoder.md）：
//   · 支持 Baseline/Main/High、4:2:0、8 bit、帧编码（不支持场编码/加权预测/FMO/独立色平面）；
//   · DPB 简化：P 帧只参考**上一帧**（低延迟 IPPP 流，典型投屏流）；不做长期参考与 B 帧重排；
//   · 解码失败一律返回 false 并给出**带 VAStatus 文本**的原因。
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "common/bytes.h"
#include "media/h264_nal.h"
#include "media/va_api.h"
#include "media/video_pipeline.h"

namespace hicar7::media {

/** 解码器配置。 */
struct VaapiDecoderConfig {
  int drm_fd = -1;                     // 打开 /dev/dri/renderD128 的 fd
  std::string va_library = "libva.so.1";
  std::string va_drm_library = "libva-drm.so.1";
  std::uint32_t surface_count = 4;     // 表面池大小（≥2）
};

class VaapiDecoder : public VideoDecoder {
public:
  /** 生产构造：内部 dlopen + vaInitialize（失败时 record 里给出原因）。 */
  static std::unique_ptr<VaapiDecoder> create(const VaapiDecoderConfig& config, std::string* error);

  /** 测试构造：注入已就绪的 VaApi（假表），不碰 dlopen。 */
  VaapiDecoder(VaApi api);
  ~VaapiDecoder() override;

  VaapiDecoder(const VaapiDecoder&) = delete;
  VaapiDecoder& operator=(const VaapiDecoder&) = delete;

  bool decode(const common::Bytes& access_unit, common::Bytes& out_frame) override;
  std::string describe() const override;

  /** 最近一次失败的原因（不含码流内容）。 */
  const std::string& last_error() const { return last_error_; }
  bool initialized() const { return context_created_; }

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  VaApi api_;
  std::string last_error_;
  bool context_created_ = false;
};

} // namespace hicar7::media
