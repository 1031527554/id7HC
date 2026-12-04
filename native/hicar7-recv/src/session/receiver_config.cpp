// SPDX-License-Identifier: GPL-3.0-only
#include "session/receiver_config.h"

#include <algorithm>
#include <cctype>
#include <string>

#include "nearby/nearby_session.h"

namespace hicar7::session {
namespace {

const char* kUnavailableBluetooth = "02:00:00:00:00:00";

std::string upper(std::string text) {
  for (char& c : text) {
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  }
  return text;
}

} // namespace

VideoRequest video_request_for(const DisplaySettings& display) {
  const int kDefaultWidth = 1280;
  const int kDefaultHeight = 720;
  const int kDefaultFps = 30;
  VideoRequest request;
  request.width = display.width > 0 ? display.width : kDefaultWidth;
  request.height = display.height > 0 ? display.height : kDefaultHeight;
  request.fps = display.fps > 0 ? display.fps : kDefaultFps;
  return request;
}

std::string DisplaySettings::describe() const {  return std::to_string(width) + "x" + std::to_string(height) + "@" + std::to_string(fps) +
         ", dpi=" + std::to_string(dpi);
}

bool ReceiverConfig::is_ipv4(const std::string& text) {
  std::size_t start = 0;
  int parts = 0;
  while (true) {
    const std::size_t dot = text.find('.', start);
    const std::string part =
        dot == std::string::npos ? text.substr(start) : text.substr(start, dot - start);
    if (part.empty() || part.size() > 3) return false;
    for (char c : part) {
      if (c < '0' || c > '9') return false;
    }
    if (part.size() > 1 && part[0] == '0') return false;
    if (std::stoi(part) > 255) return false;
    ++parts;
    if (dot == std::string::npos) break;
    start = dot + 1;
  }
  return parts == 4;
}

ReceiverConfig::ReceiverConfig(common::IdentityAssets identity,
                               std::optional<std::string> bluetooth_address, std::string local_ip,
                               int control_port, DisplaySettings display,
                               auth::TrustStore& trust_store, auth::RandomSource& random,
                               std::function<std::int64_t()> wall_clock, std::optional<std::string> pin,
                               bool touch_input, bool key_input, bool media_key_input,
                               std::string control_bind_host, bool control_local_filter,
                               std::string auth_envelope_version)
    : identity_(std::move(identity)),
      bluetooth_address_(std::move(bluetooth_address)),
      local_ip_(std::move(local_ip)),
      control_port_(control_port),
      display_(display),
      auth_envelope_version_(auth_envelope_version.empty() ? identity_.auth_envelope_version()
                                                          : std::move(auth_envelope_version)),
      trust_store_(&trust_store),
      random_(&random),
      wall_clock_(std::move(wall_clock)),
      pin_(std::move(pin)),
      touch_input_(touch_input),
      key_input_(key_input),
      media_key_input_(media_key_input),
      control_bind_host_(std::move(control_bind_host)),
      control_local_filter_(control_local_filter) {
  if (control_port_ < 1 || control_port_ > 65535) {
    throw common::RangeError("控制端口必须在 1～65535 之间，实际 " + std::to_string(control_port_));
  }
  if (!is_ipv4(local_ip_)) throw common::RangeError("localIp 必须是 IPv4 地址: " + local_ip_);
  if (!is_ipv4(control_bind_host_)) {
    throw common::RangeError("controlBindHost 必须是 IPv4 地址: " + control_bind_host_);
  }
  if (auth_envelope_version_.empty()) throw common::RangeError("authEnvelopeVersion 不能为空");
  if (bluetooth_address_.has_value()) {
    const std::string& address = bluetooth_address_.value();
    if (address.size() != 17) {
      throw common::RangeError("蓝牙地址格式应为 AA:BB:CC:DD:EE:FF，实际 " + address);
    }
  }
  // 各层配置在会话途中才创建；这里先用同样的参数试建一遍，把配置错误提前到启动时。
  (void)auth_config();
  (void)dmsdp_config(local_ip_, std::nullopt);
}

std::string ReceiverConfig::device_id() const {
  return nearby::NearbySession::device_id(identity_.host(), bluetooth_or_null());
}

std::string ReceiverConfig::bluetooth_text() const {
  if (!bluetooth_address_.has_value()) return kUnavailableBluetooth;
  std::string text = upper(bluetooth_address_.value());
  std::replace(text.begin(), text.end(), '-', ':');
  return text;
}

common::Bytes ReceiverConfig::car_info() const {
  return nearby::NearbySession::car_info(identity_.host(), bluetooth_or_null(), local_ip_,
                                         control_port_);
}

auth::HiCarAuthConfig ReceiverConfig::auth_config() const {
  return auth::HiCarAuthConfig::make(identity_.auth_service(), device_id(), auth_envelope_version_,
                                     pin_, /*usb_connection=*/true);
}

dmsdp::DmsdpConfig ReceiverConfig::dmsdp_config(
    const std::string& phone_ip, const std::optional<std::string>& phone_version) const {
  dmsdp::DisplayConfig display(display_.width, display_.height, display_.density, display_.dpi,
                               display_.fps, display_.width, display_.height,
                               dmsdp::CODEC_H264, display_.gop, display_.bitrate);
  return dmsdp::DmsdpConfig(identity_.host(), device_id(), bluetooth_text(), local_ip_, phone_ip,
                            /*advertise_udp_keep_alive=*/true, /*keep_alive_retry=*/160,
                            /*platform=*/0, phone_version.value_or(std::string()),
                            std::move(display), /*speaker=*/std::nullopt,
                            /*mic=*/mic_profile_json_.has_value()
                                ? std::optional<dmsdp::MicConfig>(dmsdp::MicConfig(*mic_profile_json_))
                                : std::optional<dmsdp::MicConfig>(std::nullopt));
}

std::vector<std::pair<std::string, std::string>> ReceiverConfig::auth_device_info() const {
  std::vector<std::pair<std::string, std::string>> info;
  // 有线连接时认证握手应答里声明的连接能力取值。
  info.emplace_back("CONNECT_ABILITY_KEY", "2");
  info.emplace_back("CAR_MODE_ID", identity_.host().model_id + identity_.host().sub_model_id);
  info.emplace_back("CAR_BRAND", identity_.host().brand);
  return info;
}

int ReceiverConfig::link_channel() const { return nearby::NearbySession::CHANNEL_USB; }

std::optional<std::string> ReceiverConfig::require_local_host() const {
  const bool filter = control_bind_host_ == WILDCARD() && control_local_filter_;
  if (!filter) return std::nullopt;
  return local_ip_;
}

std::string ReceiverConfig::describe() const {
  return "ReceiverConfig(" + local_ip_ + ":" + std::to_string(control_port_) + ", 监听=" +
         control_bind_host_ + ", 画布=" + display_.describe() + ")";
}

} // namespace hicar7::session
