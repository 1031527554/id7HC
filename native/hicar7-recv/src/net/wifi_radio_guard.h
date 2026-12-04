// SPDX-License-Identifier: GPL-3.0-only
// 开热点前的护栏：**不与原生 Wi-Fi / 无线 CarPlay 抢无线电**。
//
// 为什么必须有这么一道闸：MGU 上有原生的 `carplay.service`（M0 实测；`recmgr` 白名单里
// `carplay`、`aapd` 旁写着"不要碰"），而无线 CarPlay 与我们的无线 HiCar **都要车机开 AP**，
// 车机只有**一块 Wi-Fi 芯片** ⇒ 两者不能同时跑：我们一开热点，原生 AP 就会被拆掉/抢信道。
//
// 所以默认策略是**严格**：只要看出这块网卡属于车机自己的 Wi-Fi 栈（桥成员、当前上行）、
// 或者车机上已经有别的 hostapd / carplay 在跑，就**拒绝**并给出确切原因；宁可这一轮不做，
// 也不破坏原有 CarPlay。判据全部是只读事实（可注入，离车可测）。
#pragma once

#include <string>

namespace hicar7::net {

/** 现读到的车机事实（只读）。 */
struct RadioFacts {
  std::string interface;              // 打算开热点的网卡
  bool interface_exists = false;
  bool is_bridge_member = false;      // /sys/class/net/<if>/brport 存在 ⇒ 它被桥接着用
  bool is_default_uplink = false;     // 默认路由走的就是它
  bool foreign_hostapd = false;       // 车机上已有别的 hostapd 在跑（可能是原生 CarPlay 热点）
  bool carplay_process = false;       // 有 carplay 进程（原生 CarPlay 会话/服务）
  /** 原生 CarPlay 的 systemd 单元在跑（看 cgroup 标记）。
      **为什么需要**：真车实测 `systemctl is-active carplay` = active，但 `ps` 里**没有**叫 carplay 的进程名
      ⇒ 只靠进程名会漏判。 */
  bool carplay_unit_marker = false;
  /** 目标网卡 `operstate` 是 `dormant`（真车实测 wlan0 就是）
      —— 说明这块无线电正被别的东西占着（如原生 AP）。**软条件**：允许显式接管。 */
  bool interface_dormant = false;
  /** 有手机正连着车机（看 `/run/mgu-uplink/status.json` 的 `device` 是否非空）。
      **软条件但会强烈提示**：抢一个正在用的会话等于当场打断它。 */
  bool phone_session_live = false;
  /** 调用方**显式**要求接管无线电（= 用户选择"现在用 HiCar"）。
      车主的原话：允许互斥，但不能把 CarPlay 弄坏 ⇒ 软条件在接管时放行，硬条件永远拒绝。 */
  bool takeover_allowed = false;
  bool is_p2p_interface = false;      // 名字像 p2p-*（原生 P2P 组接口，属于车机 Wi-Fi 栈）
  std::string uplink_ip;              // 上行网卡的 IPv4（读到才有）
  std::string planned_car_ip;         // 我们打算给车机在自建网络里用的地址
};

struct GuardDecision {
  bool ok = false;
  std::string reason;   // 拒绝原因（可直接上屏/进日志），要具体到"为什么不碰"
  /** ok=true 但是**软条件**：说明"按你的选择接管了无线电"，调用方应当记一条日志，
      提醒 CarPlay 等原生功能在此期间不可用（用完会恢复）。 */
  std::string warning;
};

/** 只读采集事实（不做任何修改）。 */
RadioFacts read_radio_facts(const std::string& interface, const std::string& planned_car_ip);

/** 判断能不能在这块网卡上开热点。规则顺序固定，谁先命中就用谁的原因。 */
GuardDecision check_wifi_radio(const RadioFacts& facts);

/** 把"起网失败的原因"归成一个**短 ASCII 码**，供应用上屏（屏幕字体只有 ASCII；
    详细的中文原因进日志）。取值：
      WIFI IFACE   —— 网卡不存在/没指定（配置问题）
      WIFI BUSY    —— 无线电被别人占着（桥成员/默认上行/已有 hostapd/carplay）：**不要抢**
      WIFI SUBNET  —— 网段与上行撞车
      WIFI CONFIG  —— 参数不合法（网络名/密码/频率…）
      WIFI FAILED  —— 其它失败
*/
const char* wifi_start_error_code(const std::string& reason);

} // namespace hicar7::net
