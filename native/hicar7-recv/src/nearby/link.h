// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/NearbyLink.kt。
//
// 控制通道承载在什么上。三种承载上帧格式、帧加密与通道管理条目都相同，差别只有：
//   通道号、车机在握手中的角色、是否报 TLV7（车机蓝牙地址）、建 socket 请求的接受范围。
#pragma once

namespace hicar7::nearby {

enum class NearbyLink {
  USB = 6,        // 有线：手机切成 USB 网卡后连进来的第一条 TCP；车机是应答方
  BLUETOOTH = 2,  // 经典蓝牙 RFCOMM；应答方；还接受协议 0 的 RFCOMM 子通道请求
  WIFI = 3,       // WiFi 上手机连进来的第一条 TCP；车机先当一次发起方，再当应答方
};

inline int link_channel(NearbyLink link) { return static_cast<int>(link); }

inline const char* link_name(NearbyLink link) {
  switch (link) {
    case NearbyLink::USB: return "USB";
    case NearbyLink::BLUETOOTH: return "BLUETOOTH";
    case NearbyLink::WIFI: return "WIFI";
  }
  return "?";
}

} // namespace hicar7::nearby
