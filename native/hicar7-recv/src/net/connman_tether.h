// SPDX-License-Identifier: GPL-3.0-only
// 起网后端（A 方案）：**借用车机已有的 Wi-Fi 栈**，不自己拉 hostapd。
//
// 为什么必须换：真车实测 **`hostapd` 二进制不存在**（M0 那份"hostapd 可激活"是把厂商的
// wpa_supplicant 服务名读错了），而 `connmand` 常驻 active、由它统一管理 Wi-Fi。
// 所以"车机开热点"改成让 **connman 开共享热点**：
//
//   connmanctl tether wifi on  <SSID> <PASSPHRASE>      ← 起网
//   connmanctl tether wifi off                          ← 收网（用完即恢复原生状态）
//   connmanctl tether                                   ← 读状态（wifi: on/off）
//
// 这样做的两个好处，正好对上车主的两条要求：
//   · **允许互斥**：起热点期间原生 Wi-Fi（CarPlay）确实会不可用 —— 这是接受的行为；
//   · **不弄坏功能**：我们只开关 connman 的 tether 开关，**不改它的任何配置**，
//     收网后原生栈照旧工作（对比：自己写 wpa_supplicant.conf 或抢占网卡就会留下烂摊子）。
//
// 本文件只做**纯逻辑**（命令拼装、输出判定、状态机）＋一个**可注入的命令执行端口**，
// 于是离车就能把每条命令的形态与每种输出的判定测到；真正跑命令的是生产实现。
#pragma once

#include <string>
#include <vector>

namespace hicar7::net {

/** 一条外部命令（程序 + 参数），我们**不经 shell** 执行。 */
struct Command {
  std::string program;
  std::vector<std::string> args;
};

/** connmanctl 的默认位置（真车上是 /usr/bin/connmanctl；找不到就如实失败）。 */
const char* default_connmanctl_path();

Command tether_on_command(const std::string& ssid, const std::string& passphrase,
                          const std::string& connmanctl = default_connmanctl_path());
Command tether_off_command(const std::string& connmanctl = default_connmanctl_path());
Command tether_status_command(const std::string& connmanctl = default_connmanctl_path());

/** 起网工具的两种走法：优先 `connmanctl`（简单直接）；车机上若没有它，就用 `busctl` 直接调
    connman 的 D-Bus（真车实测 **busctl 存在**、`net.connman` 在 D-Bus 上 ✓）。 */
enum class TetherTool { Connmanctl, Busctl };

/** 选哪个工具（纯函数，便于测）：优先 connmanctl，其次 busctl；都没有则 nullopt。 */
std::optional<TetherTool> pick_tether_tool(bool connmanctl_available, bool busctl_available);

/** 系统上有没有这两个工具（按常见绝对路径找可执行文件）。 */
bool connmanctl_available();
bool busctl_available();

/** `busctl` 走法：`busctl call net.connman /net/connman/technology/wifi net.connman.Technology
    SetProperty sv Tethering b <true|false>`（不写 wpa_supplicant.conf、不动网卡属性）。 */
Command busctl_tether_command(bool enable, const std::string& busctl = "/usr/bin/busctl");
/** `busctl get-property ... Properties` 的输出里 Tethering 是不是 true。 */
bool busctl_tethering_is_on(const std::string& output);

/** `connmanctl tether` 的输出里 `wifi:` 是不是 on（大小写不敏感；读不到就 false）。 */
bool tether_wifi_is_on(const std::string& output);

/** 输出里有没有 connman 的报错（`Error ...` / `Method ... failed`）。 */
bool tether_output_reports_error(const std::string& output);

struct CommandResult {
  int exit_code = -1;      // 负值 = 没跑起来（exec 失败等）
  std::string output;      // 合并的 stdout + stderr
  std::string error;       // 我们自己给的失败说明（不是命令输出）
  bool ok() const { return exit_code == 0; }
};

/** 命令执行端口：生产用进程，测试用假实现。 */
class CommandRunner {
public:
  virtual ~CommandRunner() = default;
  virtual CommandResult run(const Command& command) = 0;
};

/** 把 connman 的共享热点当作"起网后端"。起网=on，收网=off，并如实回报原因。 */
class ConnmanTetherBackend {
public:
  struct Result {
    bool ok = false;
    std::string reason;   // 失败原因（可直接上屏/进日志）
  };

  explicit ConnmanTetherBackend(CommandRunner& runner, TetherTool tool = TetherTool::Connmanctl)
      : runner_(&runner), tool_(tool) {}

  /** 起网。**幂等**：已经 on 就直接成功（不重复下发）。 */
  Result on(const std::string& ssid, const std::string& passphrase);
  /** 收网。没开也安全。 */
  Result off();
  /** 读状态（`connmanctl tether`）。 */
  bool is_on();

private:
  CommandRunner* runner_;
  TetherTool tool_ = TetherTool::Connmanctl;
};

/** 起网成功的全部信息（= 给手机连接串要用的那些值）。 */
struct TetherClaim {
  std::string ssid;
  std::string passphrase;
};

/** 写/删"这个热点是我们开的"标记文件（空文件即可；失败时填 error）。
    为什么需要：**只有我们自己开的**热点才允许自动收掉 —— 用户自己开的热共享绝不能碰。 */
bool write_tether_marker(const std::string& path, std::string* error);
bool remove_tether_marker(const std::string& path);
bool tether_marker_exists(const std::string& path);

/** 启动时的兜底：**上次异常退出**把热点留在 on 了 ⇒ 先收掉再继续。
    判据严格：**标记文件在场** 且 `tether` 当前是 on 才动手 ✗→✓；否则一律不碰，并把原因写进 note。
    返回 true 表示"确实收掉了一个遗留热点"。 */
bool recover_stale_tether(CommandRunner& runner, const std::string& marker_path, TetherTool tool,
                          std::string* note);

} // namespace hicar7::net
