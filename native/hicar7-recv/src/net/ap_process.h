// SPDX-License-Identifier: GPL-3.0-only
// 车机热点的进程生命周期：写配置 → 拉起 hostapd → 停。
//
// 分工：`hostapd_config.*` 只生成文本；本文件管**顺序与失败**（先写配置再拉起、幂等、失败要说清原因）；
// 真正 fork/exec 与盯控制口由 `ApLauncher` 端口实现（车上用进程，测试用假实现）。
//
// 为什么先做这一层：M0 实测这台 MGU 上 hostapd 可激活（见 docs/wireless-session.md 平台侧三条），
// 而"起网"是无线路径唯一还缺的东西。把**可离线验证的顺序/幂等/失败语义**先钉住，上车只剩进程细节。
#pragma once

#include <string>

#include "net/hostapd_config.h"

namespace hicar7::net {

/** 拉起结果：pid > 0 表示起来了；否则 error 说明为什么没起来。 */
struct ApLaunchResult {
  int pid = 0;
  std::string error;
};

/** 进程端口（可注入，便于离线测试）。 */
class ApLauncher {
public:
  virtual ~ApLauncher() = default;
  virtual ApLaunchResult launch(const std::string& config_path, const std::string& interface) = 0;
  virtual void terminate() = 0;
  virtual bool running() const = 0;
};

/** 配置文件路径：`<runtime_dir>/hostapd.conf`（runtime_dir 为空则抛 RangeError）。 */
std::string hostapd_config_path(const std::string& runtime_dir);

/** hostapd 的候选绝对路径（真车实测：这台车**根本没有 hostapd** ⇒ 调用方要能据此换后端）。 */
std::vector<std::string> hostapd_candidates();

/** 系统上到底有没有可执行的 hostapd（按候选路径找）。 */
bool hostapd_available();

/** 写文件（父目录必须存在）。成功返回 true；失败填 error。 */
bool write_text_file(const std::string& path, const std::string& text, std::string* error);

class HostapdManager {
public:
  struct StartResult {
    bool ok = false;
    std::string reason;        // 失败原因（可直接显示/记日志）
    std::string config_path;   // 成功时是写好的配置路径
  };

  HostapdManager(ApLauncher& launcher, std::string runtime_dir);

  /** 写配置并拉起。**幂等**：已在跑就直接成功，不重复拉起。失败**不假装成功**。 */
  StartResult start(const HostapdParams& params);
  /** 停掉（没在跑也安全）。 */
  void stop();
  bool running() const { return launcher_.running(); }
  const std::string& config_path() const { return config_path_; }

private:
  ApLauncher& launcher_;
  std::string runtime_dir_;
  std::string config_path_;
  bool started_ = false;
};

} // namespace hicar7::net
