// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/session/WirelessReceiverConfig.kt：一次无线投屏连接的本机配置。
// 构造时就把 WiFi 阶段的配置试建一遍，参数不对立刻抛错（错误提前到启动时）。
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "auth/random.h"
#include "auth/trust_store.h"
#include "common/identity.h"
#include "session/receiver_config.h"

namespace hicar7::session {

// 无线连接各步的超时（毫秒）（WirelessReceiverConfig.kt:110-136）。
struct WirelessTimeouts {
  // 认证子通道的端口回给手机之后，等手机连进来。超时就关监听、结束会话。
  std::int64_t auth_channel_accept_millis = 5000;
  // 一次认证的总时长，从认证子通道连上算起。
  std::int64_t auth_millis = 120000;
  // 开热点，从认证通过、开始开热点时算起。
  std::int64_t network_start_millis = 10000;
  // 从向手机要 MAC 起，到手机连上车机热点上的 TCP。
  std::int64_t phone_join_millis = 20000;
  // 车机主动回连：手机同意开认证子通道后，车机去连它的时限。
  std::int64_t reconnect_auth_connect_millis = 9000;
  // 车机主动回连：请手机开认证子通道之后，等手机应答。
  std::int64_t reconnect_answer_millis = 20000;
  // 车机主动回连：手机暂时拒绝之后，控制通道留着等手机上的确认。
  std::int64_t reconnect_confirm_millis = 120000;

  // 全部必须为正；否则抛 RangeError。
  void validate() const;
};

class WirelessReceiverConfig {
public:
  // auth_envelope_version 为空时取身份资产里的那个（与上游默认值一致）。
  // bluetooth_address 必须是车机经典蓝牙的真实公共地址（占位地址会被拒）。
  WirelessReceiverConfig(common::IdentityAssets identity, std::string bluetooth_address,
                         DisplaySettings display, auth::TrustStore& trust_store,
                         auth::RandomSource& random, bool supports_usb = true,
                         std::string auth_envelope_version = std::string(),
                         std::function<std::int64_t()> wall_clock = {},
                         int utc_offset_minutes = 0,
                         std::optional<std::string> pin = std::nullopt, bool touch_input = false,
                         bool key_input = false, bool media_key_input = false,
                         WirelessTimeouts timeouts = WirelessTimeouts(), int wifi_port = 0);

  const common::IdentityAssets& identity() const { return identity_; }
  const std::string& bluetooth_address() const { return bluetooth_address_; }
  const DisplaySettings& display() const { return display_; }
  auth::TrustStore& trust_store() const { return *trust_store_; }
  bool supports_usb() const { return supports_usb_; }
  const std::string& auth_envelope_version() const { return auth_envelope_version_; }
  auth::RandomSource& random() const { return *random_; }
  std::int64_t wall_clock() const { return wall_clock_ ? wall_clock_() : 0; }
  int utc_offset_minutes() const { return utc_offset_minutes_; }
  const std::optional<std::string>& pin() const { return pin_; }
  bool touch_input() const { return touch_input_; }
  bool key_input() const { return key_input_; }
  bool media_key_input() const { return media_key_input_; }
  const WirelessTimeouts& timeouts() const { return timeouts_; }
  // WiFi 阶段控制监听的端口：0 = 系统分配（上游行为）；车上固定成放行端口（如 41000）。
  int wifi_port() const { return wifi_port_; }

  // 本机 deviceId（64 位大写十六进制），与有线同一算法。
  const std::string& device_id() const { return device_id_; }

  // 二维码内容（扫码配对用），字段来自身份资产、蓝牙地址和本次的连接码。
  std::string qr_code(const std::string& pin_code) const;

  // WiFi 阶段内嵌的有线编排器用的配置：本机地址是车机在 WiFi 上的地址。
  // 它的控制监听由 ControlLink::wifi 决定（端口取 wifi_port()，0 = 系统分配）。
  ReceiverConfig wifi_phase_config(const std::string& local_ip) const;

  // ── 麦克风（车机 → 手机上行）：与有线**同一套语义** ✓ —— 只有采集真的能用时才由服务调这里 ✓
  // 无线阶段内嵌的就是有线那套 `ReceiverConfig` ✓，所以把同一份 2102 转发进去即可 ✓（声明与能力一致 ✓）。
  void set_mic_profile_json(std::string profile_json) {
    mic_profile_json_ = std::move(profile_json);
  }
  const std::optional<std::string>& mic_profile_json() const { return mic_profile_json_; }

  // 蓝牙上的认证配置：usb_connection 为 false、不下发连接码（连接码在二维码里）。
  auth::HiCarAuthConfig auth_config(const std::string& pin_code) const;

  // 认证握手应答里回给手机的车机信息。
  std::vector<std::pair<std::string, std::string>> auth_device_info() const;

  std::string describe() const;

private:
  common::IdentityAssets identity_;
  std::string bluetooth_address_;
  DisplaySettings display_;
  auth::TrustStore* trust_store_;
  auth::RandomSource* random_;
  bool supports_usb_;
  std::string auth_envelope_version_;
  std::function<std::int64_t()> wall_clock_;
  int utc_offset_minutes_;
  int wifi_port_;
  std::optional<std::string> pin_;
  /** 非空 = 采集已就绪 ⇒ 无线阶段也声明麦克风（与有线同一份 2102 ✓） */
  std::optional<std::string> mic_profile_json_;
  bool touch_input_;
  bool key_input_;
  bool media_key_input_;
  WirelessTimeouts timeouts_;
  std::string device_id_;
};

// 二维码里的车机名：会打断解析的字符（&=#%+?、空白、控制字符）换成 `_`，其余原样。
// 上游在 core:nearby 的 PairingQrCode 里；本切片按写范围把它放在会话层（见 docs/wireless-session.md）。
std::string qr_display_name(const std::string& name);

} // namespace hicar7::session
