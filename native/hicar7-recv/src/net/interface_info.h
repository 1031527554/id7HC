// SPDX-License-Identifier: GPL-3.0-only
// 网卡真实取值读取：MAC（`/sys/class/net/<if>/address`）与 IPv4（`getifaddrs`）。
//
// 为什么需要：无线起网要交给会话的 `WifiNetwork` 里，`bssid` 是**热点网卡的 MAC**、
// `local_ip` 是**车机在这个网络上的地址**——这两个值只能从系统读，不能编（编出来的手机连不上）。
// 读不到就返回空/空原因，**绝不编一个看起来合法的值**。
#pragma once

#include <optional>
#include <string>

namespace hicar7::net {

/** 网卡是否存在（`/sys/class/net/<iface>` 存在）。 */
bool interface_exists(const std::string& iface);

/** 读网卡 MAC，返回**小写冒号分隔**（与 `WifiNetwork.bssid` 的约定一致）。
    读不到时返回空串并填 error。 */
std::string read_interface_mac(const std::string& iface, std::string* error);

/** 该网卡上的第一个 IPv4（点分十进制）。没有就是 nullopt（例如只有 IPv6 或网卡不存在）。 */
std::optional<std::string> ipv4_of_interface(const std::string& iface);

} // namespace hicar7::net
