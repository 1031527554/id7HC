// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/：WifiChannels.kt、WifiConnectionInfo.kt。
#include "nearby/wifi.h"

#include "common/error.h"
#include "common/ipv4_text.h"

#include <algorithm>
#include <cctype>
#include <string>

namespace hicar7::nearby {

using hicar7::common::Ipv4Text;
using hicar7::common::MalformedMessage;
using hicar7::common::RangeError;
using hicar7::common::StateError;

namespace {

const char kSeparator[] = "##";
const char kVersionPrefix[] = "version:";
const char kCarIpPrefix[] = "hicarApIp:";
const char kHotspotJoinMark[] = "1";

// 线程/时序无关的小工具：按分隔符切分，保留空段（与 Kotlin 的 split 一致）。
std::vector<std::string> split_keep_empty(const std::string& text, const std::string& sep) {
  std::vector<std::string> out;
  std::size_t pos = 0;
  while (true) {
    const std::size_t found = text.find(sep, pos);
    if (found == std::string::npos) {
      out.push_back(text.substr(pos));
      return out;
    }
    out.push_back(text.substr(pos, found - pos));
    pos = found + sep.size();
  }
}

std::string strip_quotes(const std::string& text) {
  if (text.size() >= 2 && text.front() == '"' && text.back() == '"') {
    return text.substr(1, text.size() - 2);
  }
  return text;
}

bool is_wpa2_passphrase(const std::string& text) {
  if (text.size() >= 8 && text.size() <= 63) {
    return std::all_of(text.begin(), text.end(),
                       [](unsigned char c) { return c >= 0x20 && c <= 0x7E; });
  }
  if (text.size() == 64) {
    return std::all_of(text.begin(), text.end(), [](unsigned char c) {
      return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    });
  }
  return false;
}

bool is_lower_mac(const std::string& text) {
  if (text.size() != 17) return false;
  for (std::size_t i = 0; i < 17; ++i) {
    const char c = text[i];
    if (i % 3 == 2) {
      if (c != ':') return false;
    } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
      return false;
    }
  }
  return true;
}

bool is_any_case_mac(const std::string& text) {
  if (text.size() != 17) return false;
  for (std::size_t i = 0; i < 17; ++i) {
    const char c = text[i];
    if (i % 3 == 2) {
      if (c != ':') return false;
    } else if (!std::isxdigit(static_cast<unsigned char>(c))) {
      return false;
    }
  }
  return true;
}

int decimal(const std::string& text, const char* name) {
  if (text.empty() || text.size() > 9) {
    throw MalformedMessage(std::string(name) + " 不是十进制数");
  }
  for (char c : text) {
    if (c < '0' || c > '9') throw MalformedMessage(std::string(name) + " 不是十进制数");
  }
  return std::stoi(text);
}

// 反斜杠成对出现：`\\` 还原成 `\`，落单的反斜杠算格式错误。
std::string unescape(const std::string& text) {
  std::string out;
  out.reserve(text.size());
  std::size_t i = 0;
  while (i < text.size()) {
    const char c = text[i];
    if (c == '\\') {
      if (i + 1 >= text.size() || text[i + 1] != '\\') {
        throw MalformedMessage("网络名里有落单的反斜杠");
      }
      ++i;
    }
    out.push_back(c);
    ++i;
  }
  return out;
}

} // namespace

const std::vector<int>& WifiChannels::channels_5g() {
  static const std::vector<int> channels = {36, 40, 44, 48, 149, 153, 157, 161, 165};
  return channels;
}

int WifiChannels::frequency_of(int channel) {
  if (channel >= 1 && channel <= 13) return 2407 + 5 * channel;
  if (channel == 14) return 2484;
  if (channel >= 32 && channel <= 177) return 5000 + 5 * channel;
  throw RangeError("不是 2.4 GHz 或 5 GHz 的信道号: " + std::to_string(channel));
}

std::optional<int> WifiChannels::channel_of(int frequency_mhz) {
  if (frequency_mhz == 2484) return 14;
  if (frequency_mhz >= 2412 && frequency_mhz <= 2472 && (frequency_mhz - 2407) % 5 == 0) {
    return (frequency_mhz - 2407) / 5;
  }
  if (frequency_mhz >= 5160 && frequency_mhz <= 5885 && frequency_mhz % 5 == 0) {
    return (frequency_mhz - 5000) / 5;
  }
  return std::nullopt;
}

bool WifiChannels::is_2g(int frequency_mhz) {
  return frequency_mhz >= 2412 && frequency_mhz <= 2484 && channel_of(frequency_mhz).has_value();
}

bool WifiChannels::is_5g(int frequency_mhz) {
  return frequency_mhz >= 5160 && frequency_mhz <= 5885 && channel_of(frequency_mhz).has_value();
}

std::vector<int> WifiChannels::channels_of(std::uint64_t bitmap) {
  std::vector<int> out;
  const std::vector<int>& known = channels_5g();
  for (std::size_t bit = 0; bit < known.size(); ++bit) {
    if ((bitmap & (1ULL << bit)) != 0) out.push_back(known[bit]);
  }
  return out;
}

std::uint64_t WifiChannels::bitmap_of(const std::vector<int>& channels) {
  std::uint64_t bitmap = 0;
  const std::vector<int>& known = channels_5g();
  for (int channel : channels) {
    const auto it = std::find(known.begin(), known.end(), channel);
    if (it == known.end()) {
      throw RangeError("信道 " + std::to_string(channel) + " 不在协商位图的位序里");
    }
    bitmap |= (1ULL << static_cast<std::size_t>(it - known.begin()));
  }
  return bitmap;
}

WifiConnectionInfo::WifiConnectionInfo(WifiMode mode, std::string phone_ip, std::string ssid,
                                       std::string bssid, std::string passphrase, int frequency_mhz,
                                       int port, std::string car_ip)
    : mode_(mode),
      phone_ip_(std::move(phone_ip)),
      bssid_(std::move(bssid)),
      passphrase_(std::move(passphrase)),
      frequency_mhz_(frequency_mhz),
      port_(port),
      car_ip_(std::move(car_ip)) {
  ssid_ = strip_quotes(ssid);
  std::transform(bssid_.begin(), bssid_.end(), bssid_.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

  if (!Ipv4Text::is_canonical(phone_ip_)) throw RangeError("手机 IP 不是 IPv4 地址");
  if (!Ipv4Text::is_canonical(car_ip_)) throw RangeError("车机 IP 不是 IPv4 地址");
  if (phone_ip_ == car_ip_) throw RangeError("手机 IP 不能和车机 IP 相同");
  if (ssid_.empty()) throw RangeError("网络名不能为空");
  for (char c : ssid_) {
    if (static_cast<unsigned char>(c) < ' ' || c == '\u007F') {
      throw RangeError("网络名不能含换行等控制字符");
    }
  }
  if (ssid_.find(kSeparator) != std::string::npos) {
    throw RangeError(std::string("网络名不能含 ") + kSeparator);
  }
  if (!is_lower_mac(bssid_)) throw RangeError("BSSID 应为 aa:bb:cc:dd:ee:ff");
  if (!is_wpa2_passphrase(passphrase_)) {
    throw RangeError("密码应为 8～63 个可打印 ASCII 字符，或 64 位十六进制");
  }
  if (passphrase_.find(kSeparator) != std::string::npos) {
    throw RangeError(std::string("密码不能含 ") + kSeparator);
  }
  if (!WifiChannels::channel_of(frequency_mhz_).has_value()) {
    throw RangeError("频率不是 2.4 GHz 或 5 GHz 的信道: " + std::to_string(frequency_mhz_));
  }
  if (port_ < 1 || port_ > 65535) {
    throw RangeError("端口必须在 1～65535 之间: " + std::to_string(port_));
  }
}

std::optional<int> WifiConnectionInfo::hotspot_channel() const {
  if (mode_ != WifiMode::Hotspot) return std::nullopt;
  return WifiChannels::channel_of(frequency_mhz_);
}

std::string WifiConnectionInfo::encode() const {
  std::string out;
  out.reserve(128);
  out += phone_ip_;
  out += kSeparator;
  for (char c : ssid_) {
    if (c == '\\') out += "\\\\";
    else out.push_back(c);
  }
  out.push_back('\n');
  out += bssid_;
  out.push_back('\n');
  out += passphrase_;
  out.push_back('\n');
  out += std::to_string(frequency_mhz_);
  if (mode_ == WifiMode::Hotspot) {
    out.push_back('\n');
    out += kHotspotJoinMark;
  }
  out += kSeparator;
  out += kVersionPrefix;
  out += std::to_string(VERSION);
  out += kSeparator;
  out += std::to_string(port_);
  if (mode_ == WifiMode::Hotspot) {
    out += kSeparator;
    out += std::to_string(hotspot_channel().value_or(0));
  }
  out += kSeparator;
  out += kCarIpPrefix;
  out += car_ip_;
  return out;
}

WifiConnectionInfo WifiConnectionInfo::parse(const std::string& text) {
  const std::vector<std::string> parts = split_keep_empty(text, kSeparator);
  WifiMode mode;
  if (parts.size() == 6) {
    mode = WifiMode::Hotspot;
  } else if (parts.size() == 5) {
    mode = WifiMode::Direct;
  } else {
    throw MalformedMessage("连接串应有 5 段（直连）或 6 段（热点），实际 " +
                           std::to_string(parts.size()) + " 段");
  }
  const std::vector<std::string> lines = split_keep_empty(parts[1], "\n");
  const std::size_t expected_lines = mode == WifiMode::Hotspot ? 5 : 4;
  if (lines.size() != expected_lines) {
    throw MalformedMessage("网络段应有 " + std::to_string(expected_lines) + " 行，实际 " +
                           std::to_string(lines.size()) + " 行");
  }
  if (mode == WifiMode::Hotspot && lines[4] != kHotspotJoinMark) {
    throw MalformedMessage("热点格式缺少加入标记");
  }
  if (parts[2] != std::string(kVersionPrefix) + std::to_string(VERSION)) {
    throw MalformedMessage("不支持的连接串版本");
  }
  const std::string& last = parts.back();
  if (last.rfind(kCarIpPrefix, 0) != 0) throw MalformedMessage("连接串末段不是车机地址");

  WifiConnectionInfo info = [&]() {
    try {
      return WifiConnectionInfo(mode, parts[0], unescape(lines[0]), lines[1], lines[2],
                                decimal(lines[3], "频率"), decimal(parts[3], "端口"),
                                last.substr(std::string(kCarIpPrefix).size()));
    } catch (const RangeError& e) {
      throw MalformedMessage(std::string("连接串字段不合法：") + e.what());
    }
  }();

  if (mode == WifiMode::Hotspot) {
    const int channel = decimal(parts[4], "热点格式的信道号");
    if (channel != info.hotspot_channel().value_or(-1)) {
      throw MalformedMessage("热点格式的信道号 " + std::to_string(channel) + " 和频率 " +
                             std::to_string(info.frequency_mhz()) + " MHz 对不上");
    }
  }
  return info;
}

std::string WifiConnectionInfo::pick_phone_address(const std::string& car_ip,
                                                   const std::vector<std::string>& taken) {
  if (!Ipv4Text::is_canonical(car_ip)) throw RangeError("车机 IP 不是 IPv4 地址");
  const std::string prefix = car_ip.substr(0, car_ip.rfind('.') + 1);
  for (int host = 2; host <= 100; ++host) {
    const std::string candidate = prefix + std::to_string(host);
    if (candidate == car_ip) continue;
    if (std::find(taken.begin(), taken.end(), candidate) != taken.end()) continue;
    return candidate;
  }
  throw StateError("网段里 .2～.100 都被占了");
}

std::string WifiConnectionInfo::describe() const {
  const char* mode_text = mode_ == WifiMode::Hotspot ? "HOTSPOT" : "DIRECT";
  return std::string("WifiConnectionInfo(") + mode_text + ", " + std::to_string(frequency_mhz_) +
         " MHz, 车机 " + car_ip_ + ":" + std::to_string(port_) + "，网络名与密码不显示)";
}

const char* WifiLinkMessages::BUSY = "busy";

std::optional<std::string> WifiLinkMessages::parse_peer_mac(const hicar7::common::Bytes& value) {
  for (std::uint8_t b : value) {
    if (b < 0x20 || b > 0x7E) throw MalformedMessage("手机 MAC 不是可打印 ASCII");
  }
  const std::string text(value.begin(), value.end());
  if (text == BUSY) return std::nullopt;
  if (!is_any_case_mac(text)) {
    throw MalformedMessage("手机 MAC 格式不对（" + std::to_string(text.size()) + " 个字符）");
  }
  std::string out = text;
  std::transform(out.begin(), out.end(), out.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

} // namespace hicar7::nearby
