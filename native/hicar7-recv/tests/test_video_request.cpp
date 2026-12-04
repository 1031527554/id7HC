// 请求给手机的视频流：**默认保守、高画质显式开**。
//
// 背景（2026-12-02）：`--video <w> <h> <fps>` 这个旗标一直存在，但 `layers.cpp` 里硬编码封顶
// 1280×720@30 ✗ ⇒ 设了也不生效 ✗。用户要的档是 **1920×720@60**（面板整屏 60fps ✓）⇒ 去掉封顶，
// 让请求跟随屏幕参数；**默认值（serve.h：1280 720 30）没动** ✓ ⇒ 不开这个旗标时行为与以前完全一致 ✓。
//
// 为什么默认仍保守：1920×720 NV12 单帧 4.15 MiB，60fps ≈ **249 MB/s** 的 /dev/shm 写 + 纹理上传
// （对比：720p30 ≈ 83 MB/s）—— 硬解与渲染器在 MGU 上能不能扛住**还没上车量过** ✗（见
// docs/media-input-path.md §2.4）⇒ 默认 720p30、高画质档留给愿意试的人 ✓。
#include "check.h"
#include "session/receiver_config.h"

using hicar7::session::DisplaySettings;
using hicar7::session::video_request_for;

HICAR7_TEST(video_request_follows_display_settings_with_conservative_fallback) {
  /* ① 服务默认（serve.h：1280×720@30）⇒ 请求就是它，**与以前完全一致** ✓ */
  DisplaySettings standard;
  standard.width = 1280;
  standard.height = 720;
  standard.fps = 30;
  const auto base = video_request_for(standard);
  CHECK_EQ(base.width, 1280);
  CHECK_EQ(base.height, 720);
  CHECK_EQ(base.fps, 30);

  /* ② 用户要的档：`--video 1920 720 60` ⇒ 请求就是 1920×720@60 ✓（旧的硬封顶已删 ✓） */
  DisplaySettings high;
  high.width = 1920;
  high.height = 720;
  high.fps = 60;
  const auto fast = video_request_for(high);
  CHECK_EQ(fast.width, 1920);
  CHECK_EQ(fast.height, 720);
  CHECK_EQ(fast.fps, 60);

  /* ③ 屏幕参数缺失/非正 ⇒ 各项独立退到保守默认 ✓（不猜 ✗） */
  const DisplaySettings none;
  const auto fallback = video_request_for(none);
  CHECK_EQ(fallback.width, 1280);
  CHECK_EQ(fallback.height, 720);
  CHECK_EQ(fallback.fps, 30);

  /* ④ 只缺一项时，只有那一项回退 ✓ */
  DisplaySettings partial;
  partial.width = 1920;
  partial.height = 0;
  partial.fps = 60;
  const auto mixed = video_request_for(partial);
  CHECK_EQ(mixed.width, 1920);
  CHECK_EQ(mixed.height, 720);
  CHECK_EQ(mixed.fps, 60);
}
