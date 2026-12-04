// SPDX-License-Identifier: GPL-3.0-only
// 车机自建热点（AP）的 hostapd 配置生成。
//
// 为什么是 hostapd：M0 实测这台 MGU 上 **hostapd 是可激活的系统服务**（`fi.epitest.hostap.WPASupplicant.service`
// 存在、`p2p-wlan0-0/1` 已建、`wlan0` 由 brcmfmac 驱动），而 **BlueZ/HCI 不存在** —— 所以无线走
// "车机开网、手机连车机"（见 docs/wireless-session.md），起网这一步用 hostapd。
// 其他两条备选：`wpa_supplicant`（P2P 组主）与 `connman`（D-Bus 上层），都在系统 D-Bus 上，留作后续。
//
// 本文件**只生成文本与参数**（纯函数，离车可测）；真正拉起进程、看它的控制口、回报 `WifiNetwork`
// 属于平台 I/O，需要上车迭代（见 docs/wireless-session.md 的"平台侧"三条）。
#pragma once

#include <string>
#include <vector>

namespace hicar7::net {

struct HostapdParams {
  std::string interface = "wlan0";   // 热点用的网卡
  std::string ssid;                  // 网络名（1..32 字节）
  std::string passphrase;            // WPA2-PSK：8..63 个可打印 ASCII，或 64 位十六进制
  int frequency_mhz = 2412;          // 真实中心频率（决定 hw_mode 与 channel）
  bool ieee80211n = true;            // 2.4 GHz 上打开 802.11n
  std::string country_code;          // 空 = 不写 country_code
};

/** 频率对应的 hostapd `hw_mode`：2.4 GHz → "g"，5 GHz → "a"。 */
std::string hostapd_hw_mode(int frequency_mhz);

/** 生成 hostapd 配置文本。字段不合法抛 RangeError（网络名/密码/频率/网卡名）。 */
std::string hostapd_config(const HostapdParams& params);

/** 拉起 hostapd 的参数：`-d` 之外不加花活，配置走最后一个位置参数（hostapd 的约定）。 */
std::vector<std::string> hostapd_args(const std::string& config_path);

} // namespace hicar7::net
