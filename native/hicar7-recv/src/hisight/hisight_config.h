// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/hisight/HiSightConfig.kt。
//
// 车机向手机声明的投屏能力（GET_PARAMETER 应答的内容），只用 H.264。
//
// 只声明这里明确配置的项；没配置的（GOP、码率）不发，音频、VTP、扩展媒体一律不声明。
// 输入能力默认全关：只有打开的开关才会出现在 `his_uibc_capability` 里，且手机必须完整选回，
// 否则协商失败，不会悄悄降级。唯一的例外是 media_key_input：它是可选的，手机不选回只是这次没有媒体键。
#pragma once

#include <optional>
#include <string>

#include "common/error.h"

namespace hicar7::hisight {

class HiSightConfig {
public:
  // screen_width/screen_height：车机屏幕（scr-w/scr-h）；video_width/video_height：允许手机编码的最大尺寸；
  // fps：帧率上限；dpi。gop/bitrate 为 nullopt 表示不声明。device_type 只能是 4 或 5。
  HiSightConfig(int screen_width, int screen_height, int video_width, int video_height, int fps, int dpi,
                std::optional<int> gop = std::nullopt, std::optional<int> bitrate = std::nullopt,
                bool touch_input = false, bool key_input = false, bool media_key_input = false,
                bool text_input = false, int device_type = 4)
      : screen_width_(screen_width),
        screen_height_(screen_height),
        video_width_(video_width),
        video_height_(video_height),
        fps_(fps),
        dpi_(dpi),
        gop_(gop),
        bitrate_(bitrate),
        touch_input_(touch_input),
        key_input_(key_input),
        media_key_input_(media_key_input),
        text_input_(text_input),
        device_type_(device_type) {
    const std::pair<const char*, int> positives[] = {{"screenWidth", screen_width},
                                                     {"screenHeight", screen_height},
                                                     {"videoWidth", video_width},
                                                     {"videoHeight", video_height},
                                                     {"fps", fps},
                                                     {"dpi", dpi}};
    for (const auto& entry : positives) {
      if (entry.second <= 0) {
        throw common::RangeError(std::string(entry.first) + " 必须是正整数");
      }
    }
    if (gop_.has_value() && *gop_ <= 0) throw common::RangeError("gop 必须是正整数");
    if (bitrate_.has_value() && *bitrate_ <= 0) throw common::RangeError("bitrate 必须是正整数");
    if (text_input_ && !key_input_) throw common::RangeError("textInput 需要同时打开 keyInput");
    if (device_type_ != 4 && device_type_ != 5) throw common::RangeError("deviceType 只能是 4 或 5");
  }

  int screen_width() const { return screen_width_; }
  int screen_height() const { return screen_height_; }
  int video_width() const { return video_width_; }
  int video_height() const { return video_height_; }
  int fps() const { return fps_; }
  int dpi() const { return dpi_; }
  const std::optional<int>& gop() const { return gop_; }
  const std::optional<int>& bitrate() const { return bitrate_; }
  bool touch_input() const { return touch_input_; }
  bool key_input() const { return key_input_; }
  bool media_key_input() const { return media_key_input_; }
  bool text_input() const { return text_input_; }
  int device_type() const { return device_type_; }

private:
  int screen_width_;
  int screen_height_;
  int video_width_;
  int video_height_;
  int fps_;
  int dpi_;
  std::optional<int> gop_;
  std::optional<int> bitrate_;
  bool touch_input_;
  bool key_input_;
  bool media_key_input_;
  bool text_input_;
  int device_type_;
};

} // namespace hicar7::hisight
