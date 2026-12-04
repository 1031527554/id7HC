// SPDX-License-Identifier: GPL-3.0-only
#include "service/serve_bridge.h"

#include <string>

namespace hicar7::service {

namespace {

using common::JsonValue;
using session::HiSightInput;
using session::SessionEvent;
using session::SessionEventKind;

const JsonValue* field(const JsonValue& value, const char* key) { return value.find(key); }

bool read_number(const JsonValue& parent, const char* key, double& out) {
  const JsonValue* value = field(parent, key);
  if (value == nullptr) return false;
  if (!value->is_number()) return false;
  out = std::strtod(value->text().c_str(), nullptr);
  return true;
}

bool read_int(const JsonValue& parent, const char* key, int& out) {
  double number = 0.0;
  if (!read_number(parent, key, number)) return false;
  out = static_cast<int>(number);
  return true;
}

bool read_string(const JsonValue& parent, const char* key, std::string& out) {
  const JsonValue* value = field(parent, key);
  if (value == nullptr || !value->is_string()) return false;
  out = value->text();
  return true;
}

JsonValue event_of(const char* name) {
  JsonValue event = JsonValue::make_object();
  event.put("ev", JsonValue::make_string(name));
  return event;
}

JsonValue number(int value) { return JsonValue::make_number(std::to_string(value)); }

JsonValue bool_of(bool value) { return JsonValue::make_bool(value); }

// 应用侧要的是稳定的短名字（不是上游中文枚举名），所以这里自己映射一份。
const char* app_auth_mode_name(session::AuthMode mode) {
  return mode == session::AuthMode::PIN_PAIRING ? "pin" : "trusted";
}

const char* app_keep_alive_name(session::KeepAliveMode mode) {
  return mode == session::KeepAliveMode::UDP ? "udp" : "tcp";
}

} // namespace

std::optional<HiSightInput> input_from_op(const JsonValue& op, std::string* why) {
  const auto fail = [why](const std::string& reason) -> std::optional<HiSightInput> {
    if (why != nullptr) *why = reason;
    return std::nullopt;
  };
  const JsonValue* payload = field(op, "input");
  if (payload == nullptr || !payload->is_object()) return fail("缺少 input 对象");

  std::string kind;
  if (!read_string(*payload, "kind", kind)) return fail("input.kind 必须是字符串");

  std::string phase;
  if (kind == "key") {
    HiSightInput input;
    input.kind = HiSightInput::Kind::KEY;
    if (!read_int(*payload, "keyCode", input.key_code)) return fail("key 输入缺少 keyCode");
    if (read_string(*payload, "phase", phase) && phase == "up") {
      input.phase = HiSightInput::Phase::UP;
    } else {
      input.phase = HiSightInput::Phase::DOWN;
    }
    return input;
  }

  if (kind != "finger" && kind != "touch") return fail("input.kind 不认识：" + kind);
  if (!read_string(*payload, "phase", phase)) return fail("input.phase 必须是字符串");
  if (phase == "cancel") {
    // 协议要求：cancel 表示"抬起没看到、手指没了"，必须丢弃——既不能当 tap，也不能在该位置 release
    return fail("phase=cancel 必须丢弃");
  }

  HiSightInput input;
  input.kind = HiSightInput::Kind::TOUCH;
  if (phase == "down") {
    input.phase = HiSightInput::Phase::DOWN;
  } else if (phase == "move") {
    input.phase = HiSightInput::Phase::MOVE;
  } else if (phase == "up") {
    input.phase = HiSightInput::Phase::UP;
  } else {
    return fail("input.phase 不认识：" + phase);
  }
  if (kind == "finger" && !read_int(*payload, "id", input.id)) return fail("finger 输入缺少 id");
  if (!read_number(*payload, "x", input.x) || !read_number(*payload, "y", input.y)) {
    return fail("输入缺少坐标 x/y");
  }
  if (input.x < 0.0 || input.x > 1.0 || input.y < 0.0 || input.y > 1.0) {
    return fail("坐标必须归一化到 0..1");
  }
  return input;
}

JsonValue app_event_for(const SessionEvent& event) {
  switch (event.kind) {
  case SessionEventKind::CONTROL_LISTENING: {
    JsonValue out = event_of("listening");
    out.put("port", number(event.port));
    return out;
  }
  case SessionEventKind::PHONE_CONNECTED: {
    JsonValue out = event_of("phone");
    out.put("remote", JsonValue::make_string(event.text));
    return out;
  }
  case SessionEventKind::CONTROL_HANDSHAKE_COMPLETED: {
    JsonValue out = event_of("control");
    out.put("encrypted", bool_of(event.flag));
    return out;
  }
  case SessionEventKind::AUTH_STARTED: {
    JsonValue out = event_of("auth");
    out.put("mode", JsonValue::make_string(app_auth_mode_name(event.auth_mode)));
    return out;
  }
  case SessionEventKind::SHOW_PIN_CODE: {
    // 连接码**只**在这里出现（上一轮已锁死"连接码不进日志"，这里同样只走这一条路）
    JsonValue out = event_of("pin");
    out.put("code", JsonValue::make_string(event.text));
    return out;
  }
  case SessionEventKind::AUTHENTICATED:
    return event_of("authenticated");
  case SessionEventKind::DEVICE_SESSION_READY: {
    JsonValue out = event_of("device");
    out.put("keepAlive", JsonValue::make_string(app_keep_alive_name(event.keep_alive)));
    return out;
  }
  case SessionEventKind::PROJECTION_REQUESTED: {
    JsonValue out = event_of("projection");
    out.put("port", number(event.port));
    return out;
  }
  case SessionEventKind::VIDEO_NEGOTIATED:
  case SessionEventKind::VIDEO_STARTED: {
    JsonValue out = event_of("video");
    const bool started = event.kind == SessionEventKind::VIDEO_STARTED;
    out.put("started", bool_of(started));
    if (event.video.has_value()) {
      out.put("w", number(event.video->width));
      out.put("h", number(event.video->height));
      out.put("fps", number(event.video->fps));
      JsonValue input = JsonValue::make_object();
      input.put("touch", bool_of(event.video->touch_input));
      input.put("key", bool_of(event.video->key_input));
      input.put("text", bool_of(event.video->text_input));
      out.put("input", input);
    }
    return out;
  }
  case SessionEventKind::PLAY_ACCEPTED:
    // 手机接受了 PLAY 请求：紧接着就是 VIDEO_STARTED（应用侧据此知道画面要来）
    return event_of("playAccepted");
  case SessionEventKind::PROJECTION_PAUSED:
    return event_of("projectionPaused");
  case SessionEventKind::DIAGNOSTIC: {
    JsonValue out = event_of("log");
    out.put("text", JsonValue::make_string(event.text));
    return out;
  }
  case SessionEventKind::ENDED: {
    JsonValue out = event_of("ended");
    out.put("reason", JsonValue::make_string(session::to_string(event.reason)));
    return out;
  }
  }
  // 兜底：**不带 text**——任何未知/新增种类都不该把文本字段顺出去（连接码、设备标识都在 text 里）。
  JsonValue out = event_of("state");
  out.put("kind", number(static_cast<int>(event.kind)));
  return out;
}

EventQueue::EventQueue(std::size_t capacity) : capacity_(capacity == 0 ? 1 : capacity) {}

void EventQueue::push(common::JsonValue event) {
  std::lock_guard<std::mutex> guard(mutex_);
  if (items_.size() >= capacity_) {
    items_.pop_front();
    dropped_ += 1;
  }
  items_.push_back(std::move(event));
  pushed_ += 1;
}

bool EventQueue::pop(common::JsonValue& out) {
  std::lock_guard<std::mutex> guard(mutex_);
  if (items_.empty()) return false;
  out = std::move(items_.front());
  items_.pop_front();
  return true;
}

std::size_t EventQueue::size() const {
  std::lock_guard<std::mutex> guard(mutex_);
  return items_.size();
}

std::uint64_t EventQueue::pushed() const {
  std::lock_guard<std::mutex> guard(mutex_);
  return pushed_;
}

std::uint64_t EventQueue::dropped() const {
  std::lock_guard<std::mutex> guard(mutex_);
  return dropped_;
}

} // namespace hicar7::service
