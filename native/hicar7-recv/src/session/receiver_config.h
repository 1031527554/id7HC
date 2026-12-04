// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/session/ReceiverConfig.kt。
//
// 一次有线投屏连接的本机配置。构造时就把各层配置试建一遍（认证、设备会话、投屏），
// 参数不对立刻抛 RangeError——不要等手机连上、认证完才发现。
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "auth/hicar_auth_session.h"
#include "auth/random.h"
#include "auth/trust_store.h"
#include "common/bytes.h"
#include "common/error.h"
#include "common/identity.h"
#include "dmsdp/dmsdp_config.h"

namespace hicar7::session {

// 声明给手机的显示能力（DisplaySettings.kt）。
struct DisplaySettings {
  int width = 0;
  int height = 0;
  int fps = 0;
  int dpi = 0;
  double density = 1.0;
  std::optional<int> gop;
  std::optional<int> bitrate;

  std::string describe() const;
};

/** 请求给手机的视频流（可与"声明的屏幕"不同）。0 表示跟随面板 ✓ */
struct VideoRequest {
  int width = 0;
  int height = 0;
  int fps = 0;
};

// 请求的视频尺寸/帧率：**取屏幕参数本身**（`--video 1920 720 60` 就是这条路径 ✓）。
// 历史包袱：这里曾硬编码封顶 1280×720@30 ✗ ⇒ `--video` 设了也不生效 ✗（2026-12-02 修）。
// 现在的语义：
//   · 屏幕参数为正 ⇒ 请求就用它 ✓（**默认仍是 1280×720@30** ✓，因为 `serve.h` 的默认值没变 ✓）；
//   · 屏幕参数缺失/非正 ⇒ 退到保守默认 1280×720@30 ✓（不猜 ✗）。
// 注意：**不**在这里做"高画质"判断 —— 是否用 1920×720@60 由调用方（命令行 `--video`）决定 ✓，
// 因为实测硬解上限还没上车量过（见 docs/media-input-path.md §2.4）⇒ 默认保守、高画质显式开 ✓。
VideoRequest video_request_for(const DisplaySettings& display);

class ReceiverConfig {
public:
  static const char* WILDCARD() { return "0.0.0.0"; }

  // trust_store 与 random 由调用方持有，必须活得比会话久。pin 只在测试里指定。
  ReceiverConfig(common::IdentityAssets identity, std::optional<std::string> bluetooth_address,
                 std::string local_ip, int control_port, DisplaySettings display,
                 auth::TrustStore& trust_store, auth::RandomSource& random,
                 std::function<std::int64_t()> wall_clock = {},
                 std::optional<std::string> pin = std::nullopt, bool touch_input = false,
                 bool key_input = false, bool media_key_input = false,
                 std::string control_bind_host = WILDCARD(), bool control_local_filter = true,
                 std::string auth_envelope_version = std::string());

  const common::IdentityAssets& identity() const { return identity_; }
  const std::optional<std::string>& bluetooth_address() const { return bluetooth_address_; }
  const std::string& local_ip() const { return local_ip_; }
  int control_port() const { return control_port_; }
  const DisplaySettings& display() const { return display_; }
  const std::string& auth_envelope_version() const { return auth_envelope_version_; }
  auth::TrustStore& trust_store() const { return *trust_store_; }
  // ── 麦克风：**只在采集真的能用时才声明** ✓（声明与能力一致的原则）
  // 服务启动时先尝试打开采集设备 ✓：打开成功 ⇒ 用 `MicProfile::pcm_16k_mono().json()` 调这个 setter ⇒
  // 设备会话里才会声明 `mic1` 与属性 2102 ✓；打开失败就**不要调** ⇒ 手机侧看不到麦克风 ✓
  //（避免"宣称有麦克风却收不到声音" ✗）。用 setter 而不是构造参数：配置在启动早期就建好 ✓，
  // 而采集能否打开是之后才知道的 ✓，且不必动这个长位置参数构造函数 ✓。
  void set_mic_profile_json(std::string profile_json) {
    mic_profile_json_ = std::move(profile_json);
  }
  const std::optional<std::string>& mic_profile_json() const { return mic_profile_json_; }
  auth::RandomSource& random() const { return *random_; }
  std::int64_t wall_clock() const { return wall_clock_ ? wall_clock_() : 0; }
  const std::optional<std::string>& pin() const { return pin_; }
  bool touch_input() const { return touch_input_; }
  bool key_input() const { return key_input_; }
  bool media_key_input() const { return media_key_input_; }
  const std::string& control_bind_host() const { return control_bind_host_; }
  bool control_local_filter() const { return control_local_filter_; }

  // 本机 deviceId（64 位大写十六进制）：认证里的本机身份、设备会话里的本机标识都用它。
  std::string device_id() const;
  // 设备会话里报给手机的蓝牙地址文本：大写、冒号分隔；取不到时用 02:00:00:00:00:00。
  std::string bluetooth_text() const;
  // 91 字节 carInfo（经 USB 控制传输发给手机）。
  common::Bytes car_info() const;

  auth::HiCarAuthConfig auth_config() const;
  dmsdp::DmsdpConfig dmsdp_config(const std::string& phone_ip,
                                  const std::optional<std::string>& phone_version) const;
  // 认证握手应答里回给手机的车机信息。
  std::vector<std::pair<std::string, std::string>> auth_device_info() const;

  // ── ControlLink.wired 的三个取值
  int link_channel() const;
  const std::string& link_bind_host() const { return control_bind_host_; }
  int link_port() const { return control_port_; }
  std::optional<std::string> require_local_host() const;

  static bool is_ipv4(const std::string& text);

  std::string describe() const;

  // carInfo / deviceId / NearbySession 需要"取不到时为 nullptr"的形式。
  const std::string* bluetooth_or_null() const {
    return bluetooth_address_.has_value() ? &bluetooth_address_.value() : nullptr;
  }

private:
  common::IdentityAssets identity_;
  std::optional<std::string> bluetooth_address_;
  std::string local_ip_;
  int control_port_ = 0;
  DisplaySettings display_;
  std::string auth_envelope_version_;
  auth::TrustStore* trust_store_ = nullptr;
  auth::RandomSource* random_ = nullptr;
  std::function<std::int64_t()> wall_clock_;
  std::optional<std::string> pin_;
  bool touch_input_ = false;
  bool key_input_ = false;
  bool media_key_input_ = false;
  std::string control_bind_host_;
  bool control_local_filter_ = true;
  /** 非空 = 采集已就绪 ⇒ 声明麦克风（属性 2102 的 JSON ✓） */
  std::optional<std::string> mic_profile_json_;
};

} // namespace hicar7::session
