// SPDX-License-Identifier: GPL-3.0-only
#include "net/interface_info.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <sys/stat.h>

#include <cctype>
#include <cstring>
#include <fstream>

namespace hicar7::net {

bool interface_exists(const std::string& iface) {
  if (iface.empty()) return false;
  struct stat info {};
  const std::string path = "/sys/class/net/" + iface;
  return ::stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
}

std::string read_interface_mac(const std::string& iface, std::string* error) {
  if (error != nullptr) error->clear();
  if (!interface_exists(iface)) {
    if (error != nullptr) *error = "网卡不存在：" + iface;
    return {};
  }
  std::ifstream in("/sys/class/net/" + iface + "/address");
  if (!in) {
    if (error != nullptr) *error = "读不到 " + iface + " 的 MAC";
    return {};
  }
  std::string text;
  std::getline(in, text);
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) {
    text.pop_back();
  }
  if (text.empty()) {
    if (error != nullptr) *error = iface + " 的 MAC 是空的";
    return {};
  }
  for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return text;
}

std::optional<std::string> ipv4_of_interface(const std::string& iface) {
  if (iface.empty()) return std::nullopt;
  struct ifaddrs* head = nullptr;
  if (::getifaddrs(&head) != 0 || head == nullptr) return std::nullopt;
  std::optional<std::string> found;
  for (struct ifaddrs* it = head; it != nullptr; it = it->ifa_next) {
    if (it->ifa_addr == nullptr || it->ifa_addr->sa_family != AF_INET) continue;
    if (it->ifa_name == nullptr || iface != it->ifa_name) continue;
    char buffer[INET_ADDRSTRLEN] = {0};
    const auto* addr = reinterpret_cast<const struct sockaddr_in*>(it->ifa_addr);
    if (::inet_ntop(AF_INET, &addr->sin_addr, buffer, sizeof(buffer)) != nullptr) {
      found = std::string(buffer);
      break;
    }
  }
  ::freeifaddrs(head);
  return found;
}

} // namespace hicar7::net
