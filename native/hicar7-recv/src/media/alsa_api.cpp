// SPDX-License-Identifier: GPL-3.0-only
#include "media/alsa_api.h"

#include <dlfcn.h>

#include <utility>

namespace hicar7::media {
namespace {

template <typename Fn>
bool bind(void* handle, const char* name, Fn* out, std::string* missing) {
  void* symbol = ::dlsym(handle, name);
  if (symbol == nullptr) {
    if (missing->empty()) *missing = name;   // 只报第一个缺失的，便于定位
    return false;
  }
  *out = reinterpret_cast<Fn>(symbol);
  return true;
}

} // namespace

AlsaApi::~AlsaApi() { close(); }

AlsaApi::AlsaApi(AlsaApi&& other) noexcept {
  handle_ = other.handle_;
  table_ = other.table_;
  loaded_ = other.loaded_;
  label_ = std::move(other.label_);
  other.handle_ = nullptr;
  other.loaded_ = false;
}

AlsaApi& AlsaApi::operator=(AlsaApi&& other) noexcept {
  if (this != &other) {
    close();
    handle_ = other.handle_;
    table_ = other.table_;
    loaded_ = other.loaded_;
    label_ = std::move(other.label_);
    other.handle_ = nullptr;
    other.loaded_ = false;
  }
  return *this;
}

bool AlsaApi::load(std::string* error, const std::string& library) {
  if (error != nullptr) error->clear();
  if (handle_ != nullptr) {
    if (error != nullptr) *error = "已经加载过了";
    return false;
  }
  handle_ = ::dlopen(library.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (handle_ == nullptr) {
    if (error != nullptr) {
      const char* reason = ::dlerror();
      *error = "打不开 " + library + (reason != nullptr ? std::string("：") + reason : std::string());
    }
    return false;
  }

  std::string missing;
  bool ok = true;
  ok = bind(handle_, "snd_pcm_open", &table_.snd_pcm_open, &missing) && ok;
  ok = bind(handle_, "snd_pcm_set_params", &table_.snd_pcm_set_params, &missing) && ok;
  ok = bind(handle_, "snd_pcm_writei", &table_.snd_pcm_writei, &missing) && ok;
  ok = bind(handle_, "snd_pcm_drain", &table_.snd_pcm_drain, &missing) && ok;
  ok = bind(handle_, "snd_pcm_close", &table_.snd_pcm_close, &missing) && ok;
  ok = bind(handle_, "snd_pcm_recover", &table_.snd_pcm_recover, &missing) && ok;
  ok = bind(handle_, "snd_strerror", &table_.snd_strerror, &missing) && ok;
  /* 采集（麦克风）用：**可选**，缺失不报错（播放与既有行为都不受影响 ✓）。
     单独用一个一次性字符串，避免污染"第一个缺失符号"的报错 ✗。 */
  {
    std::string optional_missing;
    (void)bind(handle_, "snd_pcm_readi", &table_.snd_pcm_readi, &optional_missing);
  }
  if (!ok) {
    if (error != nullptr) *error = library + " 缺少符号：" + missing + "（alsa-lib 版本不匹配？）";
    close();
    return false;
  }
  loaded_ = true;
  label_ = library;
  return true;
}

void AlsaApi::use_table(const AlsaFunctionTable& table, std::string label) {
  close();
  table_ = table;
  loaded_ = true;
  label_ = std::move(label);
}

std::string AlsaApi::error_text(int code) const {
  if (table_.snd_strerror != nullptr) {
    const char* text = table_.snd_strerror(code);
    if (text != nullptr) return std::string(text);
  }
  return "ALSA 错误码 " + std::to_string(code);
}

void AlsaApi::close() {
  if (handle_ != nullptr) {
    ::dlclose(handle_);
    handle_ = nullptr;
  }
  table_ = AlsaFunctionTable{};
  loaded_ = false;
  label_ = "unloaded";
}

} // namespace hicar7::media
