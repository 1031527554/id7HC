// SPDX-License-Identifier: GPL-3.0-only
// 车机自建热点（hostapd）配置生成的测试：**逐字节**断言 2.4G/5G 两种配置，外加各类拒绝。
#include "net/hostapd_config.h"

#include "check.h"
#include "common/error.h"

#include <string>
#include <vector>

using hicar7::net::hostapd_args;
using hicar7::net::hostapd_config;
using hicar7::net::hostapd_hw_mode;
using hicar7::net::HostapdParams;

namespace {

HostapdParams base() {
  HostapdParams params;
  params.interface = "wlan0";
  params.ssid = "HiCar-1";
  params.passphrase = "12345678";
  params.frequency_mhz = 2412;
  return params;
}

} // namespace

HICAR7_TEST(hostapd_config_2g_is_byte_exact) {
  const std::string text = hostapd_config(base());
  CHECK_EQ(text, std::string("interface=wlan0\n"
                             "driver=nl80211\n"
                             "ssid=HiCar-1\n"
                             "hw_mode=g\n"
                             "channel=1\n"
                             "ieee80211n=1\n"
                             "wpa=2\n"
                             "wpa_passphrase=12345678\n"
                             "wpa_key_mgmt=WPA-PSK\n"
                             "rsn_pairwise=CCMP\n"));
}

HICAR7_TEST(hostapd_config_5g_uses_hw_mode_a_and_no_11n_line) {
  HostapdParams params = base();
  params.frequency_mhz = 5745;          // 5 GHz，信道 149
  const std::string text = hostapd_config(params);
  CHECK_TRUE(text.find("hw_mode=a\n") != std::string::npos);
  CHECK_TRUE(text.find("channel=149\n") != std::string::npos);
  CHECK_TRUE(text.find("ieee80211n") == std::string::npos);   // 只给 2.4G 开 11n
  CHECK_TRUE(text.find("ssid=HiCar-1\n") != std::string::npos);
}

HICAR7_TEST(hostapd_config_country_code_is_optional) {
  HostapdParams params = base();
  CHECK_TRUE(hostapd_config(params).find("country_code") == std::string::npos);

  params.country_code = "DE";
  CHECK_TRUE(hostapd_config(params).find("country_code=DE\n") != std::string::npos);

  params.country_code = "de";           // 小写不合法
  CHECK_THROWS(hicar7::common::RangeError, hostapd_config(params));
  params.country_code = "DEU";
  CHECK_THROWS(hicar7::common::RangeError, hostapd_config(params));
}

HICAR7_TEST(hostapd_config_rejects_bad_fields) {
  HostapdParams empty_ssid = base();
  empty_ssid.ssid = "";
  CHECK_THROWS(hicar7::common::RangeError, hostapd_config(empty_ssid));

  HostapdParams long_ssid = base();
  long_ssid.ssid = std::string(33, 'a');
  CHECK_THROWS(hicar7::common::RangeError, hostapd_config(long_ssid));

  HostapdParams control_in_ssid = base();
  control_in_ssid.ssid = "a\nb";
  CHECK_THROWS(hicar7::common::RangeError, hostapd_config(control_in_ssid));

  HostapdParams short_pass = base();
  short_pass.passphrase = "1234567";
  CHECK_THROWS(hicar7::common::RangeError, hostapd_config(short_pass));

  HostapdParams bad_freq = base();
  bad_freq.frequency_mhz = 2400;
  CHECK_THROWS(hicar7::common::RangeError, hostapd_config(bad_freq));

  HostapdParams bad_iface = base();
  bad_iface.interface = "wl an0";
  CHECK_THROWS(hicar7::common::RangeError, hostapd_config(bad_iface));

  HostapdParams long_iface = base();
  long_iface.interface = std::string(16, 'a');
  CHECK_THROWS(hicar7::common::RangeError, hostapd_config(long_iface));
}

HICAR7_TEST(hostapd_hw_mode_follows_the_band) {
  CHECK_EQ(hostapd_hw_mode(2412), std::string("g"));
  CHECK_EQ(hostapd_hw_mode(2437), std::string("g"));
  CHECK_EQ(hostapd_hw_mode(5180), std::string("a"));
  CHECK_EQ(hostapd_hw_mode(5745), std::string("a"));
  CHECK_THROWS(hicar7::common::RangeError, hostapd_hw_mode(2400));
}

HICAR7_TEST(hostapd_args_takes_the_config_path) {
  const std::vector<std::string> args = hostapd_args("/run/hicar7-recv/hostapd.conf");
  CHECK_EQ(args.size(), std::size_t{1});
  CHECK_EQ(args[0], std::string("/run/hicar7-recv/hostapd.conf"));
  CHECK_THROWS(hicar7::common::RangeError, hostapd_args(""));
}
