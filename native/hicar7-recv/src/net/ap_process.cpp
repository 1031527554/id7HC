// SPDX-License-Identifier: GPL-3.0-only
#include "net/ap_process.h"

#include <cerrno>
#include <cstring>
#include <fstream>
#include <unistd.h>

#include "common/error.h"

namespace hicar7::net {

std::string hostapd_config_path(const std::string& runtime_dir) {
  if (runtime_dir.empty()) throw common::RangeError("运行目录不能为空");
  std::string base = runtime_dir;
  if (base.back() == '/') base.pop_back();
  return base + "/hostapd.conf";
}

std::vector<std::string> hostapd_candidates() {
  return {"/usr/sbin/hostapd", "/usr/bin/hostapd", "/sbin/hostapd", "/usr/local/sbin/hostapd"};
}

bool hostapd_available() {
  for (const std::string& path : hostapd_candidates()) {
    if (::access(path.c_str(), X_OK) == 0) return true;
  }
  return false;
}

bool write_text_file(const std::string& path, const std::string& text, std::string* error) {
  std::ofstream out(path, std::ios::out | std::ios::trunc | std::ios::binary);
  if (!out) {
    if (error != nullptr) *error = "打不开 " + path + "：" + std::strerror(errno);
    return false;
  }
  out << text;
  if (!out) {
    if (error != nullptr) *error = "写 " + path + " 失败：" + std::strerror(errno);
    return false;
  }
  out.close();
  return true;
}

HostapdManager::HostapdManager(ApLauncher& launcher, std::string runtime_dir)
    : launcher_(launcher), runtime_dir_(std::move(runtime_dir)) {}

HostapdManager::StartResult HostapdManager::start(const HostapdParams& params) {
  StartResult result;
  try {
    config_path_ = hostapd_config_path(runtime_dir_);
  } catch (const common::RangeError& error) {
    result.reason = error.what();
    return result;
  }
  result.config_path = config_path_;

  /* 幂等：已经在跑就直接成功（不重复拉起，也不重写配置） */
  if (started_ && launcher_.running()) {
    result.ok = true;
    return result;
  }

  /* **先写配置再拉起**：hostapd 是拿到路径才读配置的，顺序反了会以空配置起来 */
  std::string config_text;
  try {
    config_text = hostapd_config(params);
  } catch (const common::RangeError& error) {
    result.reason = error.what();
    return result;
  }
  std::string write_error;
  if (!write_text_file(config_path_, config_text, &write_error)) {
    result.reason = write_error;
    return result;
  }

  const ApLaunchResult launched = launcher_.launch(config_path_, params.interface);
  if (launched.pid <= 0) {
    result.reason = launched.error.empty() ? "拉起 hostapd 失败（没有给出原因）" : launched.error;
    return result;
  }
  started_ = true;
  result.ok = true;
  return result;
}

void HostapdManager::stop() {
  if (!started_) return;
  launcher_.terminate();
  started_ = false;
}

} // namespace hicar7::net
