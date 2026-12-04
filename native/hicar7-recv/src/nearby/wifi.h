// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/：WifiChannels.kt、WifiConnectionInfo.kt（含 WifiMode、
// WifiLinkMessages）。
//
// 连接串：车机在 WiFi 组网层（外层类型 33）tag 3 里发给手机的文本，手机据此加入车机的网络、
// 再连车机的 TCP 端口。格式见 docs 或上游 WifiConnectionInfo.kt 顶部注释。
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "common/bytes.h"

namespace hicar7::nearby {

// WiFi 信道与频率的换算，以及数据通道协商里 5 GHz 信道位图的位序。
struct WifiChannels {
  // 能力串里 5 GHz 信道位图的位序：第 0 位起依次是这些信道。
  static const std::vector<int>& channels_5g();

  // 信道号换成中心频率（MHz）。不是 2.4 GHz 或 5 GHz 的信道号抛 RangeError。
  static int frequency_of(int channel);

  // 中心频率换成信道号；不是 2.4 GHz 或 5 GHz 的信道频率时返回 nullopt。
  static std::optional<int> channel_of(int frequency_mhz);

  static bool is_2g(int frequency_mhz);
  static bool is_5g(int frequency_mhz);

  // 信道位图里置位的、已知含义的 5 GHz 信道（按位序）。
  static std::vector<int> channels_of(std::uint64_t bitmap);

  // 由 5 GHz 信道组成位图；不在 channels_5g() 里的信道抛 RangeError。
  static std::uint64_t bitmap_of(const std::vector<int>& channels);
};

// 车机给手机准备 WiFi 网络的两种方式，连接串格式不同。
enum class WifiMode {
  Hotspot, // 车机开热点（WPA2-PSK），手机当普通终端加入
  Direct,  // 车机建 WiFi 直连组、自己当组主，手机作为组成员加入
};

class WifiConnectionInfo {
public:
  static constexpr int VERSION = 3;

  WifiConnectionInfo(WifiMode mode, std::string phone_ip, std::string ssid, std::string bssid,
                     std::string passphrase, int frequency_mhz, int port, std::string car_ip);

  WifiMode mode() const { return mode_; }
  const std::string& phone_ip() const { return phone_ip_; }
  const std::string& ssid() const { return ssid_; }
  const std::string& bssid() const { return bssid_; }
  const std::string& passphrase() const { return passphrase_; }
  int frequency_mhz() const { return frequency_mhz_; }
  int port() const { return port_; }
  const std::string& car_ip() const { return car_ip_; }

  // 热点格式端口后那一段的信道号（由频率换算）；直连格式没有这一段，返回 nullopt。
  std::optional<int> hotspot_channel() const;

  // 线上的连接串文本。
  std::string encode() const;

  // 解析连接串（自测和诊断用）。格式不对抛 MalformedMessage。
  static WifiConnectionInfo parse(const std::string& text);

  // 给手机挑一个地址：车机地址所在 /24 网段里，主机号 2..100 里第一个不是车机自己、也不在 taken
  // 里的。carIp 非法抛 RangeError；2..100 全被占了抛 StateError。
  static std::string pick_phone_address(const std::string& car_ip,
                                        const std::vector<std::string>& taken = {});

  std::string describe() const;

private:
  WifiMode mode_;
  std::string phone_ip_;
  std::string ssid_;
  std::string bssid_;
  std::string passphrase_;
  int frequency_mhz_;
  int port_;
  std::string car_ip_;
};

// WiFi 组网层（外层类型 33）的消息常量与解析。
struct WifiLinkMessages {
  static constexpr int OUTER_TYPE = 33;
  static constexpr int TAG_GET_PEER_MAC = 1;
  static constexpr int TAG_PEER_MAC = 2;
  static constexpr int TAG_CONNECTION_INFO = 3;
  static constexpr int TAG_CAR_MAC = 4;
  static constexpr int TAG_DISCONNECT = 5;
  static constexpr int TAG_DISCONNECT_ACK = 6;
  static const char* BUSY;

  // 手机的 tag 2：`busy` 返回 nullopt，MAC 统一成小写；别的内容抛 MalformedMessage。
  static std::optional<std::string> parse_peer_mac(const hicar7::common::Bytes& value);
};

} // namespace hicar7::nearby
