// SPDX-License-Identifier: GPL-3.0-only
// 网卡真实取值读取的测试：用**回环网卡**（每个 Linux 上都有，且取值确定）做判据；
// 不存在的网卡必须给出空值/原因，**不能编值**。
#include "net/interface_info.h"

#include "check.h"

#include <string>

using hicar7::net::interface_exists;
using hicar7::net::ipv4_of_interface;
using hicar7::net::read_interface_mac;

HICAR7_TEST(interface_exists_for_loopback_and_a_missing_one) {
  CHECK_TRUE(interface_exists("lo"));
  CHECK_TRUE(!interface_exists("hicar7-no-such-interface"));
  CHECK_TRUE(!interface_exists(""));
}

HICAR7_TEST(interface_mac_is_read_lowercase) {
  std::string error;
  const std::string mac = read_interface_mac("lo", &error);
  CHECK_TRUE(error.empty());
  /* 回环的 MAC 固定是全零（长度 17、小写、冒号分隔） */
  CHECK_EQ(mac.size(), std::size_t{17});
  CHECK_EQ(mac, std::string("00:00:00:00:00:00"));
  CHECK_TRUE(mac.find(':') != std::string::npos);
  for (const char c : mac) {
    if (c == ':') continue;
    CHECK_TRUE((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
  }
}

HICAR7_TEST(interface_mac_of_a_missing_interface_is_empty_with_a_reason) {
  std::string error;
  const std::string mac = read_interface_mac("hicar7-no-such-interface", &error);
  CHECK_TRUE(mac.empty());                       // **不编值**
  CHECK_TRUE(error.find("网卡不存在") != std::string::npos);
}

HICAR7_TEST(interface_ipv4_for_loopback_and_a_missing_one) {
  const std::optional<std::string> loopback = ipv4_of_interface("lo");
  CHECK_TRUE(loopback.has_value());
  if (loopback.has_value()) CHECK_EQ(*loopback, std::string("127.0.0.1"));

  CHECK_TRUE(!ipv4_of_interface("hicar7-no-such-interface").has_value());
  CHECK_TRUE(!ipv4_of_interface("").has_value());
}
