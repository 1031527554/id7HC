// SPDX-License-Identifier: GPL-3.0-only
// 手机/车机的音频焦点消息与出声通道路由（**纯逻辑**，与平台无关）。
//
// 派生自 OpenHC (GPL-3.0-only) core/dmsdp/audio/{AudioFocusMessages.kt, AudioRouting.kt}。
// 数据对不上格式时**不抛异常**：声音是附带功能，它的数据不能连累设备会话（上游同一取舍）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "common/bytes.h"
#include "dmsdp/audio/audio_types.h"

namespace hicar7::dmsdp::audio {

using common::Bytes;

// ── 手机发来的一条音频焦点消息（设备消息 module 4）

class PhoneAudioFocus {
public:
  enum class Action { REQUEST, ABANDON, ABANDON_ALL, POLICY, OTHER };

  static constexpr std::int64_t MODULE_AUDIO = 4;
  static constexpr int TYPE_ABANDON = 5;
  static constexpr int TYPE_SPLIT = 14;
  static constexpr int TYPE_SPLIT_2 = 16;
  static constexpr int TYPE_POLICY = 15;
  static constexpr int TYPE_ABANDON_ALL = 57;

  // 解析一条 module 4 设备消息的数据；不抛异常。
  static PhoneAudioFocus parse(int type, const Bytes& data);

  int type() const { return type_; }
  Action action() const { return action_; }
  bool split() const { return split_; }
  std::optional<int> focus_type() const { return focus_type_; }
  std::optional<int> usage() const { return usage_; }
  std::optional<int> content_type() const { return content_type_; }
  bool multi_policy() const { return multi_policy_; }
  const std::optional<std::string>& problem() const { return problem_; }
  // 用途对应的出声通道；用途未知时为 nullopt。
  std::optional<AudioRoute> route() const;

  std::string to_string() const;
  static std::string focus_label(int focus_type);

private:
  int type_ = 0;
  Action action_ = Action::OTHER;
  bool split_ = false;
  std::optional<int> focus_type_;
  std::optional<int> usage_;
  std::optional<int> content_type_;
  bool multi_policy_ = false;
  std::optional<std::string> problem_;
  Bytes head_;       // 原始数据的前 16 字节（诊断用；策略/分流消息不显示）
  std::size_t size_ = 0;  // 原始数据总长度

  void set_data(const Bytes& data);
};

// ── 手机的通话状态与语音助手状态（504 / 505）

struct PhoneStateMessages {
  static constexpr std::int64_t MODULE_CONTROL = 1;
  static constexpr int TYPE_CALL_STATE = 504;
  static constexpr int TYPE_VOICE_STATE = 505;

  // 哪些 module 上的 504 / 505 归扬声器处理。
  static bool accepts(std::int64_t module, int type);
  // 取出 callState / voiceState 的值；不是 JSON 对象、没有这个键或不是整数时返回 nullopt。
  static std::optional<int> parse(int type, const Bytes& data);
};

enum class PhoneCallPhase { IDLE, RINGING, ACTIVE };
const char* to_string(PhoneCallPhase phase);
std::optional<PhoneCallPhase> phone_call_phase_of(int code);

// ── 车机告诉手机的焦点变化（module 4，数据是车机自己的设备 ID）

enum class CarAudioFocus { GAINED, LOST, LOST_TRANSIENT, DUCK };
int car_audio_focus_type(CarAudioFocus focus);
const char* to_string(CarAudioFocus focus);

// ── 出声通道路由（AudioRouting.kt:78-124）

class AudioRouter {
public:
  explicit AudioRouter(bool multi_bus = true) : multi_bus_(multi_bus) {}

  bool splitting() const { return splitting_; }
  AudioRoute split_route() const { return split_route_; }

  // 收到一条手机焦点消息；状态有变化时返回一句说明（给日志），没变返回 nullopt。
  std::optional<std::string> on_focus(const PhoneAudioFocus& message);
  // 收到一个音频包之前调用（第 8 路的包本身就说明在分流）。
  std::optional<std::string> on_bus(int bus);
  AudioRoute route(int bus, int usage = 0) const;

private:
  bool multi_bus_ = true;
  bool splitting_ = false;
  AudioRoute split_route_ = AudioRoute::NAVIGATION;
};

} // namespace hicar7::dmsdp::audio
