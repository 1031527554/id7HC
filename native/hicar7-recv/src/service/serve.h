// SPDX-License-Identifier: GPL-3.0-only
// 服务正式模式（`--serve`）：把移植好的东西接起来跑真会话。
//
//   身份文件 → ReceiverConfig → ProductionLayers（nearby/auth/dmsdp/hisight 真实现）
//   → ReceiverSession（编排器）→ io::SocketRunner（I/O 执行器）
//   应用侧：AppLink（control/events socket）+ serve_bridge（事件映射 + 跨线程队列）
//   随机：auth::SystemRandom（生产熵源）；信任库：InMemoryTrustStore（**落盘持久化待做**）
//
// 主线程只做两件事：轮询应用 socket、把事件队列里的报文发出去。会话逻辑全部在协议线程上跑。
#pragma once

#include <csignal>
#include <cstddef>
#include <optional>
#include <string>

namespace hicar7::service {

struct ServeOptions {
  // 车机上的默认位置。⚠️ **必须在 `current/` 下**（2026-12-10 修）：随包发的文件由 mgu-deploy 放进
  // `/var/opt/hicar7-recv/versions/<版本>/`，工具根目录下**只有 `current` 这一个软链**
  // （`deploy/unit/mgu-deploy.js` 的 installTool/placeVersion；`deploy/README.md:437`）⇒ 写成根目录
  // 在车机上必然 ENOENT、服务退出 2 并反复重启 ✗（假根安装实测：根目录那份不存在、current/ 那份在 ✓）。
  // 下面的 trust_path/pin 是**运行期创建**的可写状态，留根目录是对的（工具根目录一定存在）。
  std::string identity_path = "/var/opt/hicar7-recv/current/openhc-identity.json";
  // 信任库（免码回连的持久化）。文件不存在 = 首次运行；损坏/版本不认识 → 启动失败，**不**静默清空。
  std::string trust_path = "/var/opt/hicar7-recv/trust.bin";
  std::string control_path = "/run/hicar7-recv/control.sock";
  std::string events_path = "/run/hicar7-recv/events.sock";
  // 非空：把投屏访问单元原样落盘（车上用 `ffmpeg -v error -i <file>` 验，M3 出口判据之一）。
  std::string capture_path;
  std::size_t capture_limit_bytes = 64u * 1024u * 1024u;
  // 帧文件（渲染器读的那个）。只有**注入了解码器**才会真的写帧。
  std::string frame_path = "/dev/shm/mgu-video-hicar7";
  // 硬解：true 时用 VA-API 解码器（M0 实测车机有 libva.so.1 + Intel iHD + renderD128）。
  // 默认关闭：关闭时通路仍就位并**如实计数**（skipped_no_decoder），不假装出画面。
  bool decode = false;
  std::string drm_device = "/dev/dri/renderD128";
  // 音频：true 时用 ALSA 播放实现（M0 实测车机：声卡 aplmgu 的 pcmC0D0p/D1p，无 PulseAudio）。
  // 默认关闭：关闭时数据连接照样建立、字节照样计数，只是不播放（如实记诊断）。
  bool audio = false;
  std::string audio_device = "plughw:0,0";
  // 车机 SmartX sink 需要的三项（默认全关 ⇒ 行为与以前一致 ✓；见 docs/on-car-runbook.md §3）
  int audio_channels = 0;        // >0 = 强制设备声道数（iD8+HK 的 sink 要 8 ✓）
  bool audio_fill_pairs = false; // 强制多声道时把 L/R 复制进每一对
  int audio_prefill_ms = 0;      // >0 = 打开后先填这么多毫秒静音（某些 sink 不填满不排空）
  // 麦克风采集：**默认关** ✓（选开）。只有真的打开成功才对外声明麦克风 ✓（声明与能力一致）。
  bool mic = false;
  std::string mic_device = "plughw:0,2";   // 车机 pcmC0D2c；到底哪个接车厢麦克风要上车定 ✓
  // 无线（Wi-Fi）路径：协议侧与平台侧离车件都已就绪，但**入口尚未接线**（见 docs/handoff.md 第 2 节）。
  // 给了这个开关会**明确拒绝并退出**，不会静默退回有线路径——静默退回会让人以为在测无线。
  bool wireless = false;
  // 无线起网的**配置面**（系统面 BSSID/车机 IP 由 build_wifi_network_plan 现读，见 handoff.md）
  std::string wifi_interface = "wlan0";
  std::string wifi_ssid;
  std::string wifi_passphrase;
  int wifi_frequency_mhz = 2412;
  // 车机在自建网络上的地址（AP 场景必须指定：起网前网卡还没有地址）
  std::string wifi_local_ip;
  /** 显式接管无线电（用户选择"现在用 Wi-Fi 版 HiCar"）。
      车主的要求：允许互斥（用 HiCar 时 CarPlay 停），但不能弄坏原生功能
      ⇒ 软条件（CarPlay/dormant/p2p/外部 hostapd）在接管时放行，硬条件永远拒绝。 */
  bool wifi_take_radio = false;
  /** 自动重连①：**连接码持久化**。手机记住的是连接码，若每次启动都换新码，重启后就认证失败 ✗。
      给了路径（或没给 --pin）时：先读文件里有就用，没有就生成并写回（0600）。 */
  std::string pin_file;
  /** 自动重连②：**热点常驻**。会话结束后不收网（仅在服务退出时收），
      这样手机离开再回来时**还能看到那个已知网络**并自动加入 ✓（否则网络不在了，重连无从谈起 ✗）。 */
  bool wifi_keep_hotspot = false;
  /** 起网后端：`auto`（默认：有 hostapd 就用 hostapd，没有就用 connman 共享热点）、
      `hostapd`、`connman-tether`。**真车实测这台车没有 hostapd** ⇒ auto 会选 connman。 */
  std::string wifi_ap_backend = "auto";
  std::optional<std::string> bluetooth_address;
  std::optional<std::string> pin; // 不设就由手机配对时生成
  std::string local_ip = "192.168.66.100";
  /** 操作者是否**显式**给了 `--local-ip`。
      有线控制通道有一条"只接受连到本机地址的连接"的筛选；车机在 USB/ENET 侧的地址是**动态**的，
      默认值只是占位（192.168.66.100）⇒ 开着筛选会把手机**连上就踢掉**。所以：
      **只有显式给了 --local-ip 才开筛选**（那时它才是真的）。 */
  bool local_ip_set = false;
  int control_port = 0; // 0 = 系统分配（事件里会带回实际端口）
  // 非空：结束时把计数器写成 JSON（供回归脚本比对；见 docs/serve.md §7）
  std::string summary_json_path;
  // unix socket 权限（八进制）。默认 0666 的理由见 app_link.h —— 不显式设置的话 root 下会是 0755，
  // 应用（另一个 uid）永远连不上。知道应用组后可收紧为 0660。
  int socket_mode = 0666;
  // true：一次会话结束后**不退出**，直接回到监听等下一台手机（车机上的常态；systemd unit 用它）。
  // false（默认）：服务一次会话后退出——联调/回归脚本依赖这个语义。
  bool relisten = false;
  int width = 1280;
  int height = 720;
  int fps = 30;
  int dpi = 160;
  bool touch_input = true;
  bool key_input = true;
  bool media_key_input = false;
};

// 0 = 正常收尾；非 0 = 启动失败（身份文件读不到/不合法、socket 建不起来等）。
int run_serve(const ServeOptions& options, const volatile std::sig_atomic_t* stop);

} // namespace hicar7::service
