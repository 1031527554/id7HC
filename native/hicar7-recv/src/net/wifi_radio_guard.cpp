// SPDX-License-Identifier: GPL-3.0-only
#include "net/wifi_radio_guard.h"

#include <dirent.h>
#include <sys/stat.h>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <vector>

#include "net/interface_info.h"

namespace hicar7::net {
namespace {

bool path_exists(const std::string& path) {
  struct stat info {};
  return ::stat(path.c_str(), &info) == 0;
}

/** 默认路由（/proc/net/route 里 Destination=00000000）的网卡名。 */
std::string default_route_interface() {
  std::ifstream in("/proc/net/route");
  if (!in) return {};
  std::string line;
  std::getline(in, line);   // 表头
  while (std::getline(in, line)) {
    std::istringstream parts(line);
    std::string iface;
    std::string destination;
    if (!(parts >> iface >> destination)) continue;
    if (destination != "00000000") continue;
    return iface;   // 第一条即默认路由
  }
  return {};
}

/** 扫 /proc/<pid>/comm 找进程名里含 needle 的（只读；进程数很少，开销可忽略）。 */
bool any_process_named(const std::string& needle) {
  DIR* proc = ::opendir("/proc");
  if (proc == nullptr) return false;
  bool found = false;
  while (struct dirent* entry = ::readdir(proc)) {
    const std::string name = entry->d_name;
    if (name.empty() || name[0] < '0' || name[0] > '9') continue;
    std::ifstream in("/proc/" + name + "/comm");
    if (!in) continue;
    std::string comm;
    std::getline(in, comm);
    if (comm.find(needle) != std::string::npos) {
      found = true;
      break;
    }
  }
  ::closedir(proc);
  return found;
}

/** 扫 /proc/<pid>/cmdline（真车实测：carplay 的 **comm 名扫不到**，但它的可执行文件是 /usr/bin/carplay
    ⇒ 必须连命令一起看，否则会在真车上漏判 CarPlay）。只读。 */
bool any_process_command_contains(const std::string& needle) {
  DIR* proc = ::opendir("/proc");
  if (proc == nullptr) return false;
  bool found = false;
  while (struct dirent* entry = ::readdir(proc)) {
    const std::string name = entry->d_name;
    if (name.empty() || name[0] < '0' || name[0] > '9') continue;
    std::ifstream in("/proc/" + name + "/cmdline");
    if (!in) continue;
    std::string line;
    std::getline(in, line, '\0');   // 只要第一个参数（可执行路径）就够
    if (line.find(needle) != std::string::npos) {
      found = true;
      break;
    }
  }
  ::closedir(proc);
  return found;
}

/** 读网卡的 operstate（只读；读不到返回空）。 */
std::string read_operstate(const std::string& interface) {
  std::ifstream in("/sys/class/net/" + interface + "/operstate");
  if (!in) return {};
  std::string state;
  std::getline(in, state);
  while (!state.empty() && (state.back() == '\n' || state.back() == '\r')) state.pop_back();
  return state;
}

/** 某个 systemd 单元是否在跑：看 cgroup 标记（两种布局都试）。只读。 */
bool systemd_unit_running(const std::string& unit) {
  return path_exists("/sys/fs/cgroup/systemd/system.slice/" + unit) ||
         path_exists("/sys/fs/cgroup/system.slice/" + unit);
}

/** 有手机正连着车机吗：读 `/run/mgu-uplink/status.json`，看 `"device"` 是不是 null。
    只做**保守的文本判断**（不引 JSON 依赖）：找到 `"device"` 后，同一行里若出现 null 就算没有。 */
bool mgu_uplink_has_a_device() {
  std::ifstream in("/run/mgu-uplink/status.json");
  if (!in) return false;
  std::string line;
  while (std::getline(in, line)) {
    const std::size_t at = line.find("\"device\"");
    if (at == std::string::npos) continue;
    const std::size_t colon = line.find(':', at);
    if (colon == std::string::npos) return false;
    const std::string value = line.substr(colon + 1);
    return value.find("null") == std::string::npos;   // 非 null ⇒ 有手机
  }
  return false;
}

/** 前三个八位组（/24 判定；与协议里"热点与直连组都是 /24"的假设一致）。 */
std::string subnet24(const std::string& ip) {
  std::size_t at = 0;
  for (int i = 0; i < 3; ++i) {
    at = ip.find('.', at);
    if (at == std::string::npos) return {};
    ++at;
  }
  return ip.substr(0, at);   // 含最后那个点，如 "192.168.43."
}

} // namespace

RadioFacts read_radio_facts(const std::string& interface, const std::string& planned_car_ip) {
  RadioFacts facts;
  facts.interface = interface;
  facts.planned_car_ip = planned_car_ip;
  if (interface.empty()) return facts;

  facts.interface_exists = interface_exists(interface);
  facts.is_bridge_member = path_exists("/sys/class/net/" + interface + "/brport");
  const std::string uplink = default_route_interface();
  facts.is_default_uplink = !uplink.empty() && uplink == interface;
  facts.foreign_hostapd = any_process_named("hostapd");
  /* 真车实测：`ps -eo comm` 里没有 carplay（但 /usr/bin/carplay 确实存在、单元 active）
     ⇒ 进程名 + 命令 + systemd cgroup 三种信号一起看，别只靠一种。 */
  facts.carplay_process = any_process_named("carplay") || any_process_command_contains("carplay");
  facts.carplay_unit_marker = systemd_unit_running("carplay.service");
  facts.interface_dormant = read_operstate(interface) == "dormant";
  facts.phone_session_live = mgu_uplink_has_a_device();
  facts.is_p2p_interface = interface.rfind("p2p-", 0) == 0;   // 以 "p2p-" 开头
  if (!uplink.empty()) {
    const std::optional<std::string> ip = ipv4_of_interface(uplink);
    if (ip.has_value()) facts.uplink_ip = *ip;
  }
  return facts;
}

GuardDecision check_wifi_radio(const RadioFacts& facts) {
  GuardDecision decision;

  /* ── 硬条件：碰了就会**弄坏原生栈**（车主说"不能破坏功能"）⇒ 无论是否接管都拒绝 ── */
  if (facts.interface.empty() || !facts.interface_exists) {
    decision.reason = "网卡不存在（或没指定）：" + facts.interface;
    return decision;
  }
  if (facts.is_bridge_member) {
    decision.reason = "这块网卡是桥的成员（车机 Wi-Fi 栈在用，如 wlan_bridge）："
                      "在它上面开热点会拆掉车机原生联网，拒绝";
    return decision;
  }
  if (facts.is_default_uplink) {
    decision.reason = "这块网卡是车机当前的默认上行：开热点会把车机自己的网弄断，拒绝";
    return decision;
  }
  if (!facts.uplink_ip.empty() && !facts.planned_car_ip.empty()) {
    const std::string ours = subnet24(facts.planned_car_ip);
    const std::string theirs = subnet24(facts.uplink_ip);
    if (!ours.empty() && ours == theirs) {
      decision.reason = "我们打算用的网段 " + ours + "0/24 与车机上行 " + facts.uplink_ip +
                        " 撞车：会抢路由、可能断掉车机联网，请换一个网段";
      return decision;
    }
  }

  /* ── 软条件：会**暂时**让原生功能不可用，但不会弄坏它 ⇒ 只有显式接管才放行 ── */
  std::string soft;
  if (facts.is_p2p_interface) {
    soft = "这块网卡是 p2p-* 原生 P2P 组接口（车机 Wi-Fi 栈在用）";
  } else if (facts.interface_dormant) {
    soft = "这块网卡的 operstate 是 dormant：无线电正被原生 Wi-Fi（如 CarPlay 热点）占着";
  } else if (facts.foreign_hostapd) {
    soft = "车机上已经有别的 hostapd 在跑（可能是原生无线 CarPlay 的热点）";
  } else if (facts.carplay_process || facts.carplay_unit_marker) {
    soft = "车机上的 carplay 单元/进程在跑";
  }
  if (!soft.empty()) {
    if (!facts.takeover_allowed) {
      decision.reason = soft + "：默认不抢（要现在用 Wi-Fi 就显式选择接管无线电）";
      return decision;
    }
    decision.warning = soft + "；已按你的选择接管无线电：期间 CarPlay 等原生 Wi-Fi 功能不可用，用完即恢复";
  }
  if (facts.phone_session_live && !facts.takeover_allowed) {
    decision.reason = "有手机正连着车机（mgu-uplink 有 device）：抢无线电等于当场打断它，拒绝";
    return decision;
  }
  if (facts.phone_session_live) {
    decision.warning += (decision.warning.empty() ? "" : "；");
    decision.warning += "注意：当前有手机连着车机，接管会打断它";
  }

  decision.ok = true;
  return decision;
}

const char* wifi_start_error_code(const std::string& reason) {
  const auto has = [&reason](const char* needle) { return reason.find(needle) != std::string::npos; };
  if (has("网卡不存在") || has("没指定")) return "WIFI IFACE";
  /* 注意大小写：护栏的真实文案里有 "carplay"（小写），别只匹配 "CarPlay"；
     也别漏了 p2p 那条（新加规则时最容易忘，这个一致性检查就是为它写的）。 */
  if (has("桥") || has("默认上行") || has("hostapd") || has("CarPlay") || has("carplay") ||
      has("p2p") || has("dormant")) {
    return "WIFI BUSY";
  }
  if (has("撞车")) return "WIFI SUBNET";
  if (has("网络名") || has("密码") || has("频率") || has("端口")) return "WIFI CONFIG";
  return "WIFI FAILED";
}

} // namespace hicar7::net
