// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/dmsdp/DmsdpConfig.kt。
#include "dmsdp/dmsdp_config.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>

#include "common/error.h"
#include "common/ipv4_text.h"

namespace hicar7::dmsdp {
namespace {

std::string upper_ascii(std::string text) {
  for (char& c : text) {
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  }
  return text;
}

int hex_digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

void require_positive(int value, const char* name) {
  if (value <= 0) throw common::RangeError(std::string(name) + " 必须是正整数");
}

// 2102 的值（DmsdpConfig.kt:219-227）。
std::string audio_profile_of(AudioCodec codec, bool multi_bus) {
  const char* extend = multi_bus ? MULTI_BUS_EXTEND_INFO : "{}";
  if (codec == AudioCodec::PCM) {
    return std::string("{\"codecs\":[1],\"currentVolume\":{\"a\":false},\"extendInfo\":") + extend +
           ",\"profiles\":[{\"sampleRate\":48000,\"channel\":12,\"format\":1}],\"soundEffect\":0}";
  }
  return std::string("{\"codecs\":[],\"currentVolume\":{\"a\":false},\"extendInfo\":") + extend +
         ",\"profiles\":[],\"soundEffect\":0}";
}

} // namespace

std::string format_density(double value) {
  if (std::isnan(value) || std::isinf(value) || !(value > 0)) {
    throw common::RangeError("density 必须是有限正数");
  }
  char buffer[64];
  for (int precision = 1; precision <= 17; ++precision) {
    std::snprintf(buffer, sizeof buffer, "%.*g", precision, value);
    if (std::strtod(buffer, nullptr) == value) break;
  }
  std::string text(buffer);
  // 上游用 Double.toString：整数值也带小数点（2.0），这里照做。
  if (text.find('.') == std::string::npos && text.find('e') == std::string::npos &&
      text.find('E') == std::string::npos && text.find("inf") == std::string::npos &&
      text.find("nan") == std::string::npos) {
    text += ".0";
  }
  return text;
}

// ── DisplayConfig

DisplayConfig::DisplayConfig(int width, int height, double density, int dpi, int fps,
                             int video_width, int video_height, int codec, std::optional<int> gop,
                             std::optional<int> bitrate)
    : width_(width),
      height_(height),
      density_(density),
      dpi_(dpi),
      fps_(fps),
      video_width_(video_width == 0 ? width : video_width),
      video_height_(video_height == 0 ? height : video_height),
      codec_(codec),
      gop_(gop),
      bitrate_(bitrate) {
  require_positive(width_, "width");
  require_positive(height_, "height");
  require_positive(dpi_, "dpi");
  require_positive(fps_, "fps");
  require_positive(video_width_, "videoWidth");
  require_positive(video_height_, "videoHeight");
  if (std::isnan(density_) || std::isinf(density_) || !(density_ > 0)) {
    throw common::RangeError("density 必须是有限正数");
  }
  if (codec_ != CODEC_H264 && codec_ != CODEC_H265) {
    throw common::RangeError("codec 只能是 1（H.264）或 2（H.265）");
  }
  if (gop_.has_value()) require_positive(*gop_, "gop");
  if (bitrate_.has_value()) require_positive(*bitrate_, "bitrate");
}

// ── ServiceConfig

ServiceConfig::ServiceConfig(int service_type_, std::string service_id_, common::JsonValue properties_,
                             common::JsonValue status_)
    : service_type(service_type_),
      service_id(std::move(service_id_)),
      properties(std::move(properties_)),
      status(std::move(status_)) {
  validate();
}

void ServiceConfig::validate() const {
  if (service_type <= 0) throw common::RangeError("serviceType 必须是正整数");
  if (service_id.empty()) throw common::RangeError("serviceId 不能为空");
  // 上游这两项由类型保证是 JsonObject；C++ 的 JsonValue 什么都能装，所以显式校验。
  if (!properties.is_object()) throw common::RangeError("properties 必须是 JSON 对象");
  if (!status.is_object()) throw common::RangeError("status 必须是 JSON 对象");
}

// ── SpeakerConfig / MicConfig

SpeakerConfig::SpeakerConfig(AudioCodec codec, bool multi_bus)
    : codec_(codec), multi_bus_(multi_bus), audio_profile_(audio_profile_of(codec, multi_bus)) {}

MicConfig::MicConfig(std::string profile_json) {
  if (!profile_json.empty()) profile_ = std::move(profile_json);
}

// ── DmsdpConfig

bool is_bluetooth_mac(const std::string& text) {
  if (text.size() != 17) return false;
  for (std::size_t i = 0; i < 17; ++i) {
    if (i % 3 == 2) {
      if (text[i] != ':') return false;
    } else if (hex_digit(text[i]) < 0) {
      return false;
    }
  }
  return true;
}

DmsdpConfig::DmsdpConfig(common::HostIdentity host, std::string device_id, std::string bluetooth_mac,
                         std::string local_ip, std::string phone_ip, bool advertise_udp_keep_alive,
                         int keep_alive_retry, int platform, std::string phone_version,
                         std::optional<DisplayConfig> display, std::optional<SpeakerConfig> speaker,
                         std::optional<MicConfig> mic,
                         std::vector<ServiceConfig> additional_services)
    : host_(std::move(host)),
      device_id_(std::move(device_id)),
      bluetooth_mac_(upper_ascii(std::move(bluetooth_mac))),
      local_ip_(std::move(local_ip)),
      phone_ip_(std::move(phone_ip)),
      advertise_udp_keep_alive_(advertise_udp_keep_alive),
      keep_alive_retry_(keep_alive_retry),
      platform_(platform),
      phone_version_(std::move(phone_version)),
      display_(std::move(display)),
      speaker_(std::move(speaker)),
      mic_(std::move(mic)),
      additional_services_(std::move(additional_services)) {
  if (device_id_.empty() || device_id_.size() > 64) {
    throw common::RangeError("deviceId 必须是 1～64 个字符");
  }
  if (!is_bluetooth_mac(bluetooth_mac_)) {
    throw common::RangeError("bluetoothMac 格式必须是 XX:XX:XX:XX:XX:XX");
  }
  if (!common::Ipv4Text::is_canonical(local_ip_)) {
    throw common::RangeError("localIp 必须是 IPv4 地址");
  }
  if (!common::Ipv4Text::is_canonical(phone_ip_)) {
    throw common::RangeError("phoneIp 必须是 IPv4 地址");
  }
  if (keep_alive_retry_ < 1 || keep_alive_retry_ > 10000) {
    throw common::RangeError("keepAliveRetry 超出范围");
  }
  if (platform_ < 0 || platform_ > 9) {
    throw common::RangeError("platform 超出范围");
  }
  // 服务 ID 不能重复（DmsdpConfig.kt:66-70）：显示/扬声器/麦克风占掉固定 ID，扩展服务不能再用。
  std::set<std::string> ids;
  if (display_.has_value()) ids.insert(DISPLAY_SERVICE_ID);
  if (speaker_.has_value()) ids.insert(SPEAKER_SERVICE_ID);
  if (mic_.has_value()) ids.insert(MIC_SERVICE_ID);
  for (const ServiceConfig& service : additional_services_) {
    service.validate();
    if (!ids.insert(service.service_id).second) {
      throw common::RangeError("服务 ID 重复: " + service.service_id);
    }
  }
}

std::string DmsdpConfig::describe() const {
  return "DmsdpConfig(deviceId 长度 " + std::to_string(device_id_.size()) + "，本地 " + local_ip_ +
         "，手机 " + phone_ip_ + "，UdpKA=" + (advertise_udp_keep_alive_ ? "1" : "0") +
         "，KaRetry=" + std::to_string(keep_alive_retry_) + "，platform=" +
         std::to_string(platform_) + "，显示=" + (display_.has_value() ? "声明" : "不声明") +
         "，扬声器=" + (speaker_.has_value() ? "声明" : "不声明") +
         "，麦克风=" + (mic_.has_value() ? "声明" : "不声明") + "，其他服务 " +
         std::to_string(additional_services_.size()) + " 个)";
}

} // namespace hicar7::dmsdp
