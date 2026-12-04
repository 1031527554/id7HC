// SPDX-License-Identifier: GPL-3.0-only
#include "net/hostapd_config.h"

#include <cctype>

#include "common/error.h"
#include "nearby/wifi.h"

namespace hicar7::net {
namespace {

void require(bool condition, const char* message) {
  if (!condition) throw common::RangeError(message);
}

bool valid_interface(const std::string& name) {
  if (name.empty() || name.size() > 15) return false;   // Linux IFNAMSIZ-1
  for (const char c : name) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                    c == '_' || c == '-' || c == '.' || c == ':';
    if (!ok) return false;
  }
  return true;
}

bool valid_country(const std::string& code) {
  if (code.size() != 2) return false;
  for (const char c : code) {
    if (c < 'A' || c > 'Z') return false;
  }
  return true;
}

/** WPA2-PSK 密码规则：8..63 个可打印 ASCII，或 64 位十六进制。
    说明：`nearby::WifiConnectionInfo` 里对同一个规则做了校验（在它的 encode/构造里），但**没有公开**
    该判断，所以这里独立实现一份——两处必须保持一致（改动其一就要改其二）。 */
bool valid_wpa2_passphrase(const std::string& text) {
  if (text.size() >= 8 && text.size() <= 63) {
    for (const char c : text) {
      const unsigned char value = static_cast<unsigned char>(c);
      if (value < 0x20 || value > 0x7E) return false;
    }
    return true;
  }
  if (text.size() == 64) {
    for (const char c : text) {
      const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
      if (!hex) return false;
    }
    return true;
  }
  return false;
}

} // namespace

std::string hostapd_hw_mode(int frequency_mhz) {
  const std::optional<int> channel = hicar7::nearby::WifiChannels::channel_of(frequency_mhz);
  if (!channel.has_value()) throw common::RangeError("频率不是 2.4 GHz 或 5 GHz 的合法信道");
  return hicar7::nearby::WifiChannels::is_5g(frequency_mhz) ? "a" : "g";
}

std::string hostapd_config(const HostapdParams& params) {
  require(valid_interface(params.interface), "热点用的网卡名不合法");
  require(!params.ssid.empty(), "网络名不能为空");
  require(params.ssid.size() <= 32, "网络名不能超过 32 字节");
  for (const char c : params.ssid) {
    const unsigned char value = static_cast<unsigned char>(c);
    require(value >= 0x20 && value != 0x7F, "网络名不能含换行等控制字符");
  }
  /* 密码规则与连接参数层是同一个标准（那边校验在 encode 里，未公开，见上面的说明） */
  require(valid_wpa2_passphrase(params.passphrase),
          "密码应为 8～63 个可打印 ASCII 字符，或 64 位十六进制");
  const std::optional<int> channel = hicar7::nearby::WifiChannels::channel_of(params.frequency_mhz);
  require(channel.has_value(), "频率不是 2.4 GHz 或 5 GHz 的合法信道");
  require(params.country_code.empty() || valid_country(params.country_code),
          "国家码应是两个大写字母");

  const std::string hw_mode = hicar7::nearby::WifiChannels::is_5g(params.frequency_mhz) ? "a" : "g";
  std::string text;
  text += "interface=" + params.interface + "\n";
  text += "driver=nl80211\n";
  text += "ssid=" + params.ssid + "\n";
  text += "hw_mode=" + hw_mode + "\n";
  text += "channel=" + std::to_string(*channel) + "\n";
  if (!params.country_code.empty()) text += "country_code=" + params.country_code + "\n";
  if (params.ieee80211n && hw_mode == "g") text += "ieee80211n=1\n";
  text += "wpa=2\n";
  text += "wpa_passphrase=" + params.passphrase + "\n";
  text += "wpa_key_mgmt=WPA-PSK\n";
  text += "rsn_pairwise=CCMP\n";
  return text;
}

std::vector<std::string> hostapd_args(const std::string& config_path) {
  require(!config_path.empty(), "配置文件路径不能为空");
  return {config_path};
}

} // namespace hicar7::net
