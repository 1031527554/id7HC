// SPDX-License-Identifier: GPL-3.0-only
#include "dmsdp/audio/audio_focus.h"

#include <cstdlib>
#include <string>
#include <vector>

#include "common/error.h"
#include "common/json.h"

namespace hicar7::dmsdp::audio {
namespace {

using common::JsonCodec;
using common::JsonValue;
using common::MalformedMessage;

constexpr std::size_t MAX_SHOWN_BYTES = 16;
constexpr int MAX_USAGE_DIGITS = 4;

bool all_digits(const std::string& text) {
  if (text.empty()) return false;
  for (char c : text) {
    if (c < '0' || c > '9') return false;
  }
  return true;
}

// 与 kotlinx 的 `intOrNull` 对齐：数字字面量直接取整（含负号）；字符串里是 1..9 位纯数字也认。
std::optional<int> int_field(const JsonValue& parent, const std::string& name) {
  const JsonValue* value = parent.find(name);
  if (value == nullptr) return std::nullopt;
  if (value->is_number()) return static_cast<int>(std::strtol(value->text().c_str(), nullptr, 10));
  if (value->is_string()) {
    const std::string& text = value->text();
    if (text.size() >= 1 && text.size() <= 9 && all_digits(text)) {
      return static_cast<int>(std::strtol(text.c_str(), nullptr, 10));
    }
  }
  return std::nullopt;
}

std::optional<JsonValue> parse_json_object(const Bytes& data, const char* what) {
  const std::string text(data.begin(), data.end());
  try {
    return JsonCodec::parse_object(text, what);
  } catch (const MalformedMessage&) {
    return std::nullopt;
  }
}

// 用途号：1..4 位十进制。
std::optional<int> usage_of_text(const std::string& text) {
  if (text.size() >= 1 && static_cast<int>(text.size()) <= MAX_USAGE_DIGITS && all_digits(text)) {
    return static_cast<int>(std::strtol(text.c_str(), nullptr, 10));
  }
  return std::nullopt;
}

} // namespace

void PhoneAudioFocus::set_data(const Bytes& data) {
  size_ = data.size();
  const std::size_t shown = data.size() < MAX_SHOWN_BYTES ? data.size() : MAX_SHOWN_BYTES;
  head_.assign(data.begin(), data.begin() + static_cast<std::ptrdiff_t>(shown));
}

PhoneAudioFocus PhoneAudioFocus::parse(int type, const Bytes& data) {
  PhoneAudioFocus message;
  message.type_ = type;
  message.set_data(data);

  if (type >= 1 && type <= 4) {  // 要焦点：数据是用途号的十进制 ASCII
    message.action_ = Action::REQUEST;
    message.focus_type_ = type;
    const std::string text(data.begin(), data.end());
    message.usage_ = usage_of_text(text);
    if (!message.usage_.has_value()) message.problem_ = "数据不是十进制用途号，用途按未知处理";
    return message;
  }
  if (type == TYPE_ABANDON) {
    message.action_ = Action::ABANDON;
    const std::string text(data.begin(), data.end());
    message.usage_ = usage_of_text(text);
    if (!message.usage_.has_value()) message.problem_ = "数据不是十进制用途号，用途按未知处理";
    return message;
  }
  if (type == TYPE_SPLIT || type == TYPE_SPLIT_2) {
    message.split_ = true;
    const std::optional<JsonValue> json = parse_json_object(data, "音频焦点消息");
    if (!json.has_value()) {
      message.action_ = Action::OTHER;
      message.problem_ = "数据不是 JSON 对象";
      return message;
    }
    message.focus_type_ = int_field(*json, "focusType");
    message.usage_ = int_field(*json, "usage");
    message.content_type_ = int_field(*json, "contentType");
    const auto other = [&message](const std::string& problem) {
      message.action_ = Action::OTHER;
      message.focus_type_ = std::nullopt;
      message.problem_ = problem;
      return message;
    };
    if (!message.usage_.has_value()) return other("缺少整数 usage");
    if (message.focus_type_.has_value() && *message.focus_type_ >= 1 && *message.focus_type_ <= 4) {
      message.action_ = Action::REQUEST;
      return message;
    }
    if (message.focus_type_.has_value() && *message.focus_type_ == TYPE_ABANDON) {
      message.action_ = Action::ABANDON;
      message.focus_type_ = std::nullopt;
      return message;
    }
    return other("focusType " +
                 (message.focus_type_.has_value() ? std::to_string(*message.focus_type_) : std::string("缺失")) +
                 " 不认识");
  }
  if (type == TYPE_POLICY) {
    const std::optional<JsonValue> json = parse_json_object(data, "音频焦点消息");
    if (!json.has_value()) {
      message.action_ = Action::OTHER;
      message.problem_ = "策略不是 JSON 对象";
      return message;
    }
    message.action_ = Action::POLICY;
    const JsonValue* value = json->find("multiPolicy");
    if (value != nullptr && !value->is_null()) {
      if (value->is_string()) {
        message.multi_policy_ = !value->text().empty();
      } else if (value->is_object()) {
        message.multi_policy_ = !value->members().empty();  // 对象看成员表（items() 对对象永远是空的）
      } else if (value->is_array()) {
        message.multi_policy_ = !value->items().empty();
      } else {
        message.multi_policy_ = false;  // 其他原始类型（数字/布尔）算空
      }
    }
    return message;
  }
  if (type == TYPE_ABANDON_ALL) {
    message.action_ = Action::ABANDON_ALL;
    return message;
  }
  message.action_ = Action::OTHER;
  return message;
}

std::optional<AudioRoute> PhoneAudioFocus::route() const {
  if (!usage_.has_value()) return std::nullopt;
  return route_of_usage(*usage_);
}

std::string PhoneAudioFocus::focus_label(int focus_type) {
  switch (focus_type) {
  case 1: return "长期";
  case 2: return "短暂";
  case 3: return "短暂，压低别人";
  case 4: return "短暂，独占";
  default: return "未知";
  }
}

std::string PhoneAudioFocus::to_string() const {
  std::string what = "手机音频焦点（module 4 / type " + std::to_string(type_);
  if (split_) what += "，分流";
  what += "）：";
  switch (action_) {
  case Action::REQUEST: what += "要焦点"; break;
  case Action::ABANDON: what += "放弃焦点"; break;
  case Action::ABANDON_ALL: what += "放弃全部焦点"; break;
  case Action::POLICY: what += "多路策略"; break;
  case Action::OTHER: what += "未解释"; break;
  }
  if (focus_type_.has_value()) {
    what += "，类型 " + std::to_string(*focus_type_) + "（" + focus_label(*focus_type_) + "）";
  }
  if (usage_.has_value()) {
    what += "，用途 " + std::to_string(*usage_);
    const std::optional<AudioRoute> where = route();
    what += where.has_value() ? std::string("（") + audio::to_string(*where) + "）" : std::string("（未知）");
  }
  if (content_type_.has_value()) what += "，内容类型 " + std::to_string(*content_type_);
  if (action_ == Action::POLICY) {
    what += multi_policy_ ? "，带 multiPolicy（手机在分流）" : "，没带 multiPolicy";
  }
  if (problem_.has_value()) what += "；" + *problem_;
  const bool show_bytes = action_ != Action::POLICY && !split_;
  if (show_bytes) {
    what += "（" + std::to_string(size_) + " 字节：" + common::to_hex(head_) +
            (size_ > head_.size() ? "…" : "") + "）";
  }
  return what;
}

bool PhoneStateMessages::accepts(std::int64_t module, int type) {
  const bool module_ok = module == MODULE_CONTROL || module == PhoneAudioFocus::MODULE_AUDIO;
  const bool type_ok = type == TYPE_CALL_STATE || type == TYPE_VOICE_STATE;
  return module_ok && type_ok;
}

std::optional<int> PhoneStateMessages::parse(int type, const Bytes& data) {
  const std::optional<JsonValue> json = parse_json_object(data, "通话或语音助手状态");
  if (!json.has_value()) return std::nullopt;
  return int_field(*json, type == TYPE_CALL_STATE ? "callState" : "voiceState");
}

const char* to_string(PhoneCallPhase phase) {
  switch (phase) {
  case PhoneCallPhase::IDLE: return "没有通话（挂断）";
  case PhoneCallPhase::RINGING: return "来电";
  case PhoneCallPhase::ACTIVE: return "通话中";
  }
  return "?";
}

std::optional<PhoneCallPhase> phone_call_phase_of(int code) {
  switch (code) {
  case 0: return PhoneCallPhase::IDLE;
  case 1: return PhoneCallPhase::RINGING;
  case 2: return PhoneCallPhase::ACTIVE;
  default: return std::nullopt;
  }
}

int car_audio_focus_type(CarAudioFocus focus) {
  switch (focus) {
  case CarAudioFocus::GAINED: return 1;
  case CarAudioFocus::LOST: return -1;
  case CarAudioFocus::LOST_TRANSIENT: return -2;
  case CarAudioFocus::DUCK: return -3;
  }
  return 0;
}

const char* to_string(CarAudioFocus focus) {
  switch (focus) {
  case CarAudioFocus::GAINED: return "车机这边拿回焦点，手机可以接着放";
  case CarAudioFocus::LOST: return "被车机别的应用长期占用，手机应当停下";
  case CarAudioFocus::LOST_TRANSIENT: return "被车机别的应用暂时占用，手机应当暂停";
  case CarAudioFocus::DUCK: return "被车机别的应用要短暂出声，手机可以压低";
  }
  return "?";
}

std::optional<std::string> AudioRouter::on_focus(const PhoneAudioFocus& message) {
  if (!multi_bus_) return std::nullopt;
  std::vector<std::string> notes;
  const bool evidence = message.split() || (message.action() == PhoneAudioFocus::Action::POLICY && message.multi_policy());
  if (evidence && !splitting_) {
    splitting_ = true;
    notes.push_back(std::string("看出手机在分流（") +
                    (message.split() ? "收到分流焦点消息" : "策略消息带 multiPolicy") + "）：第 " +
                    std::to_string(AudioBus::MUSIC) + " 路放媒体，第 " + std::to_string(AudioBus::SPLIT) +
                    " 路单独放");
  }
  if (message.split() && message.action() == PhoneAudioFocus::Action::REQUEST) {
    const std::optional<AudioRoute> where = message.route();
    if (where.has_value() && *where != AudioRoute::MEDIA && *where != split_route_) {
      split_route_ = *where;
      notes.push_back("第 " + std::to_string(AudioBus::SPLIT) + " 路之后放到" + audio::to_string(*where) +
                      "通道（分流焦点消息的用途 " + std::to_string(message.usage().value_or(0)) + "）");
    }
  }
  if (notes.empty()) return std::nullopt;
  std::string joined;
  for (std::size_t i = 0; i < notes.size(); ++i) {
    if (i > 0) joined += "；";
    joined += notes[i];
  }
  return joined;
}

std::optional<std::string> AudioRouter::on_bus(int bus) {
  if (!multi_bus_ || bus != AudioBus::MUSIC || splitting_) return std::nullopt;
  splitting_ = true;
  return "收到第 " + std::to_string(AudioBus::MUSIC) + " 路的包，看出手机在分流：第 " +
         std::to_string(AudioBus::MUSIC) + " 路放媒体，第 " + std::to_string(AudioBus::SPLIT) + " 路单独放";
}

AudioRoute AudioRouter::route(int bus, int usage) const {
  const std::optional<AudioRoute> by_usage = route_of_usage(usage);
  if (by_usage.has_value()) {
    if (*by_usage == AudioRoute::CALL || *by_usage == AudioRoute::RINGTONE) return *by_usage;
    if (*by_usage == AudioRoute::NAVIGATION || *by_usage == AudioRoute::VOICE) {
      if (multi_bus_) return *by_usage;
    }
  }
  if (!multi_bus_ || !splitting_) return AudioRoute::MEDIA;
  if (bus == AudioBus::SPLIT) return split_route_;
  return AudioRoute::MEDIA;
}

} // namespace hicar7::dmsdp::audio
