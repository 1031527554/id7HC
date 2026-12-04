// SPDX-License-Identifier: GPL-3.0-only
#include "session/wireless_config.h"

#include <cctype>
#include <string>
#include <utility>

#include "auth/hicar_auth_session.h"
#include "common/error.h"
#include "nearby/nearby_session.h"

namespace hicar7::session {
namespace {

using common::BluetoothAddress;
using common::Bytes;
using common::RangeError;

// 二维码的能力位：只支持无线填 4，同时支持 USB 填 6（逐位含义未查明）。
constexpr const char* kAbilityWireless = "4";
constexpr const char* kAbilityWirelessAndUsb = "6";
constexpr const char* kQrPrefix = "hicar://car/connect?";
constexpr const char* kUnsafe = "&=#%+?";

// 认证应答里的连接能力：只无线 1，无线和 USB 都支持 3。
constexpr const char* kConnectAbilityWireless = "1";
constexpr const char* kConnectAbilityBoth = "3";

constexpr int kUnusedControlPort = 65535;

bool is_unsafe(char c) {
  for (const char* p = kUnsafe; *p != '\0'; ++p) {
    if (c == *p) return true;
  }
  return false;
}

} // namespace

void WirelessTimeouts::validate() const {
  const std::int64_t all[] = {auth_channel_accept_millis, auth_millis, network_start_millis,
                              phone_join_millis, reconnect_auth_connect_millis,
                              reconnect_answer_millis, reconnect_confirm_millis};
  for (std::int64_t value : all) {
    if (value <= 0) throw RangeError("无线超时必须为正");
  }
}

std::string qr_display_name(const std::string& name) {
  std::string trimmed;
  for (char c : name) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f') continue;
    trimmed.push_back(c);
    (void)u;
  }
  std::string out;
  for (char c : trimmed) {
    const unsigned char u = static_cast<unsigned char>(c);
    out.push_back((is_unsafe(c) || std::isspace(u) != 0 || std::iscntrl(u) != 0) ? '_' : c);
  }
  if (out.empty()) throw RangeError("车机名不能为空");
  return out;
}

WirelessReceiverConfig::WirelessReceiverConfig(common::IdentityAssets identity,
                                               std::string bluetooth_address,
                                               DisplaySettings display,
                                               auth::TrustStore& trust_store,
                                               auth::RandomSource& random, bool supports_usb,
                                               std::string auth_envelope_version,
                                               std::function<std::int64_t()> wall_clock,
                                               int utc_offset_minutes,
                                               std::optional<std::string> pin, bool touch_input,
                                               bool key_input, bool media_key_input,
                                               WirelessTimeouts timeouts, int wifi_port)
    : identity_(std::move(identity)),
      bluetooth_address_(std::move(bluetooth_address)),
      display_(display),
      trust_store_(&trust_store),
      random_(&random),
      supports_usb_(supports_usb),
      auth_envelope_version_(auth_envelope_version.empty() ? identity_.auth_envelope_version()
                                                           : std::move(auth_envelope_version)),
      wall_clock_(std::move(wall_clock)),
      utc_offset_minutes_(utc_offset_minutes),
      wifi_port_(wifi_port),
      pin_(std::move(pin)),
      touch_input_(touch_input),
      key_input_(key_input),
      media_key_input_(media_key_input),
      timeouts_(timeouts) {
  timeouts_.validate();
  if (wifi_port_ != 0 && (wifi_port_ < 1 || wifi_port_ > 65535)) {
    throw RangeError("WiFi 控制端口必须在 1～65535 之间，或 0 表示系统分配");
  }
  // 无线连接必须用车机真实的蓝牙地址：手机按它连车机蓝牙，也用它和车型编号算「车机 ID」。
  const Bytes parsed = BluetoothAddress::parse(bluetooth_address_);
  bluetooth_address_ = BluetoothAddress::format(parsed);
  if (bluetooth_address_ == BluetoothAddress::unavailable()) {
    throw RangeError("无线连接必须用车机真实的蓝牙地址");
  }
  if (auth_envelope_version_.empty()) throw RangeError("authEnvelopeVersion 不能为空");
  if (pin_.has_value() && !auth::PinCodes::is_valid(pin_.value())) {
    throw RangeError("连接码必须是 6 位数字");
  }
  device_id_ = nearby::NearbySession::device_id(identity_.host(), &bluetooth_address_);
  // WiFi 阶段的配置在会话途中才建；这里先用占位地址试建一遍，把显示参数等错误提前到启动时。
  (void)wifi_phase_config(ReceiverConfig::WILDCARD());
}

std::string WirelessReceiverConfig::qr_code(const std::string& pin_code) const {
  if (!auth::PinCodes::is_valid(pin_code)) throw RangeError("连接码必须是 6 位数字");
  const std::string ability = supports_usb_ ? kAbilityWirelessAndUsb : kAbilityWireless;
  return std::string(kQrPrefix) + "devicename=" + qr_display_name(identity_.host().device_name) +
         "&mac=" + bluetooth_address_ + "&moduleid=" + identity_.host().model_id +
         "&submoduleid=" + identity_.host().sub_model_id + "&pin=" + pin_code +
         "&ability=" + ability;
}

ReceiverConfig WirelessReceiverConfig::wifi_phase_config(const std::string& local_ip) const {
  ReceiverConfig config(identity_, std::optional<std::string>(bluetooth_address_), local_ip,
                        kUnusedControlPort, display_, *trust_store_, *random_, wall_clock_,
                        std::nullopt, touch_input_, key_input_, media_key_input_,
                        /*control_bind_host=*/local_ip, /*control_local_filter=*/false,
                        auth_envelope_version_);
  // 麦克风：只有服务确认"采集真的打开了"才会设上 ✓ ⇒ 这里只是把同一份 2102 带进去 ✓
  //（带不进去 ⇒ 无线阶段不声明麦克风 ⇒ 手机侧看不到 mic1 ✓，不会出现"声明了却收不到" ✗）。
  if (mic_profile_json_.has_value()) config.set_mic_profile_json(*mic_profile_json_);
  return config;
}

auth::HiCarAuthConfig WirelessReceiverConfig::auth_config(const std::string& pin_code) const {
  return auth::HiCarAuthConfig::make(identity_.auth_service(), device_id_, auth_envelope_version_,
                                     pin_code, /*usb_connection=*/false);
}

std::vector<std::pair<std::string, std::string>> WirelessReceiverConfig::auth_device_info() const {
  std::vector<std::pair<std::string, std::string>> info;
  info.emplace_back("CONNECT_ABILITY_KEY",
                    supports_usb_ ? kConnectAbilityBoth : kConnectAbilityWireless);
  info.emplace_back("CAR_MODE_ID", identity_.host().model_id + identity_.host().sub_model_id);
  info.emplace_back("CAR_BRAND", identity_.host().brand);
  return info;
}

std::string WirelessReceiverConfig::describe() const {
  return "WirelessReceiverConfig(画布=" + std::to_string(display_.width) + "x" +
         std::to_string(display_.height) + "@" + std::to_string(display_.fps) + ")";
}

} // namespace hicar7::session
