// SPDX-License-Identifier: GPL-3.0-only
#include "media/va_api.h"

#include <dlfcn.h>

#include <utility>

namespace hicar7::media {
namespace {

/** 按名字取一个符号；失败就把名字记进 missing。 */
template <typename Fn>
bool bind(void* handle, const char* name, Fn* out, std::string* missing) {
  void* symbol = ::dlsym(handle, name);
  if (symbol == nullptr) {
    if (missing->empty()) *missing = name;   // 只报**第一个**缺失的，便于定位
    return false;
  }
  *out = reinterpret_cast<Fn>(symbol);
  return true;
}

} // namespace

VaApi::~VaApi() { close(); }

VaApi::VaApi(VaApi&& other) noexcept {
  va_handle_ = other.va_handle_;
  drm_handle_ = other.drm_handle_;
  table_ = other.table_;
  display_ = other.display_;
  version_major_ = other.version_major_;
  version_minor_ = other.version_minor_;
  loaded_ = other.loaded_;
  owns_display_ = other.owns_display_;
  label_ = std::move(other.label_);
  other.va_handle_ = nullptr;
  other.drm_handle_ = nullptr;
  other.display_ = nullptr;
  other.loaded_ = false;
  other.owns_display_ = false;
}

VaApi& VaApi::operator=(VaApi&& other) noexcept {
  if (this != &other) {
    close();
    va_handle_ = other.va_handle_;
    drm_handle_ = other.drm_handle_;
    table_ = other.table_;
    display_ = other.display_;
    version_major_ = other.version_major_;
    version_minor_ = other.version_minor_;
    loaded_ = other.loaded_;
    owns_display_ = other.owns_display_;
    label_ = std::move(other.label_);
    other.va_handle_ = nullptr;
    other.drm_handle_ = nullptr;
    other.display_ = nullptr;
    other.loaded_ = false;
    other.owns_display_ = false;
  }
  return *this;
}

bool VaApi::load(std::string* error, const std::string& va_lib, const std::string& va_drm_lib) {
  if (error != nullptr) error->clear();
  if (va_handle_ != nullptr || drm_handle_ != nullptr) {
    if (error != nullptr) *error = "已经加载过了";
    return false;
  }

  /* libva 本体：缺了就没什么可做的——错误里带上库名，便于现场判断是哪个包装少了 */
  va_handle_ = ::dlopen(va_lib.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (va_handle_ == nullptr) {
    if (error != nullptr) {
      const char* reason = ::dlerror();
      *error = "打不开 " + va_lib + (reason != nullptr ? std::string("：") + reason : std::string());
    }
    return false;
  }

  std::string missing;
  bool ok = true;
  ok = bind(va_handle_, "vaInitialize", &table_.vaInitialize, &missing) && ok;
  ok = bind(va_handle_, "vaTerminate", &table_.vaTerminate, &missing) && ok;
  ok = bind(va_handle_, "vaCreateConfig", &table_.vaCreateConfig, &missing) && ok;
  ok = bind(va_handle_, "vaDestroyConfig", &table_.vaDestroyConfig, &missing) && ok;
  ok = bind(va_handle_, "vaCreateSurfaces", &table_.vaCreateSurfaces, &missing) && ok;
  ok = bind(va_handle_, "vaDestroySurfaces", &table_.vaDestroySurfaces, &missing) && ok;
  ok = bind(va_handle_, "vaCreateContext", &table_.vaCreateContext, &missing) && ok;
  ok = bind(va_handle_, "vaDestroyContext", &table_.vaDestroyContext, &missing) && ok;
  ok = bind(va_handle_, "vaCreateBuffer", &table_.vaCreateBuffer, &missing) && ok;
  ok = bind(va_handle_, "vaDestroyBuffer", &table_.vaDestroyBuffer, &missing) && ok;
  ok = bind(va_handle_, "vaBeginPicture", &table_.vaBeginPicture, &missing) && ok;
  ok = bind(va_handle_, "vaRenderPicture", &table_.vaRenderPicture, &missing) && ok;
  ok = bind(va_handle_, "vaEndPicture", &table_.vaEndPicture, &missing) && ok;
  ok = bind(va_handle_, "vaSyncSurface", &table_.vaSyncSurface, &missing) && ok;
  ok = bind(va_handle_, "vaDeriveImage", &table_.vaDeriveImage, &missing) && ok;
  ok = bind(va_handle_, "vaDestroyImage", &table_.vaDestroyImage, &missing) && ok;
  ok = bind(va_handle_, "vaMapBuffer", &table_.vaMapBuffer, &missing) && ok;
  ok = bind(va_handle_, "vaUnmapBuffer", &table_.vaUnmapBuffer, &missing) && ok;
  ok = bind(va_handle_, "vaErrorStr", &table_.vaErrorStr, &missing) && ok;

  /* libva-drm 提供 vaGetDisplayDRM；某些版本里它在 libva 本体里，两个都试。 */
  drm_handle_ = ::dlopen(va_drm_lib.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (drm_handle_ != nullptr) {
    bind(drm_handle_, "vaGetDisplayDRM", &table_.vaGetDisplayDRM, &missing);
  }
  if (table_.vaGetDisplayDRM == nullptr) {
    bind(va_handle_, "vaGetDisplayDRM", &table_.vaGetDisplayDRM, &missing);
  }

  if (!ok) {
    if (error != nullptr) *error = va_lib + " 缺少符号：" + missing + "（libva 版本不匹配？）";
    close();
    return false;
  }
  loaded_ = true;
  label_ = va_lib;
  return true;
}

void VaApi::use_table(const VaFunctionTable& table, std::string label) {
  close();
  table_ = table;
  loaded_ = true;
  label_ = std::move(label);
}

std::string VaApi::status_text(VAStatus status) const {
  if (table_.vaErrorStr != nullptr) {
    const char* text = table_.vaErrorStr(status);
    if (text != nullptr) return std::string(text);
  }
  return "VAStatus=" + std::to_string(status);
}

#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

std::vector<std::string> va_driver_candidates(const std::optional<std::string>& env_value) {
  if (env_value.has_value() && !env_value->empty()) return {*env_value};   // 操作者的选择优先
  return {std::string("iHD"), std::string("i965"), std::string()};        // 空串 = 让 libva 自选
}

bool VaApi::initialize_display(int drm_fd, std::string* error) {
  if (error != nullptr) error->clear();
  if (!loaded_) {
    if (error != nullptr) *error = "VA-API 还没有加载";
    return false;
  }
  if (table_.vaGetDisplayDRM == nullptr) {
    if (error != nullptr) *error = "缺少 vaGetDisplayDRM（libva-drm 不在？）";
    return false;
  }
  if (table_.vaInitialize == nullptr) {
    if (error != nullptr) *error = "缺少 vaInitialize";
    return false;
  }

  /* 按候选顺序试驱动（真实车上 i965 与 iHD 都在）：每次把名字写进环境变量再 vaInitialize。
     全失败时**把每次的原因都留下**，便于在车上判断是"驱动不对"还是"设备/权限不对"。 */
  const char* existing = std::getenv("LIBVA_DRIVER_NAME");
  const std::optional<std::string> env_value =
      existing != nullptr ? std::optional<std::string>(existing) : std::nullopt;
  const std::vector<std::string> candidates = va_driver_candidates(env_value);
  std::string attempts;
  for (const std::string& name : candidates) {
    if (name.empty()) {
      ::unsetenv("LIBVA_DRIVER_NAME");
    } else {
      ::setenv("LIBVA_DRIVER_NAME", name.c_str(), 1);
    }
    display_ = table_.vaGetDisplayDRM(drm_fd);
    if (display_ == nullptr) {
      attempts += (attempts.empty() ? "" : "；") + std::string(name.empty() ? "(默认)" : name) +
                  " 失败：vaGetDisplayDRM 返回空（DRM 设备不可用？）";
      continue;
    }
    int major = 0;
    int minor = 0;
    const VAStatus status = table_.vaInitialize(display_, &major, &minor);
    if (status != kVaStatusSuccess) {
      attempts += (attempts.empty() ? "" : "；") + std::string(name.empty() ? "(默认)" : name) +
                  " 失败：vaInitialize " + status_text(status);
      display_ = nullptr;
      continue;
    }
    version_major_ = major;
    version_minor_ = minor;
    owns_display_ = true;
    return true;
  }
  if (error != nullptr) {
    *error = attempts.empty() ? "没有可试的 VA 驱动" : ("所有 VA 驱动都试过了：" + attempts);
  }
  return false;
}

void VaApi::close() {
  if (display_ != nullptr && owns_display_ && table_.vaTerminate != nullptr) {
    table_.vaTerminate(display_);
  }
  display_ = nullptr;
  owns_display_ = false;
  if (drm_handle_ != nullptr) {
    ::dlclose(drm_handle_);
    drm_handle_ = nullptr;
  }
  if (va_handle_ != nullptr) {
    ::dlclose(va_handle_);
    va_handle_ = nullptr;
  }
  table_ = VaFunctionTable{};
  loaded_ = false;
  label_ = "unloaded";
}

} // namespace hicar7::media
