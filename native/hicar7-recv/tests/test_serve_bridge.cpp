// SPDX-License-Identifier: GPL-3.0-only
// 服务主循环胶水层：事件→应用报文的映射（含"连接码只走一条路"），以及跨线程有界队列。
#include "service/serve_bridge.h"

#include "check.h"
#include "common/json.h"
#include "session/session_types.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

using hicar7::common::JsonCodec;
using hicar7::common::JsonValue;
using hicar7::service::app_event_for;
using hicar7::service::EventQueue;
using hicar7::session::AuthMode;
using hicar7::session::EndReason;
using hicar7::session::EndReasonKind;
using hicar7::session::KeepAliveMode;
using hicar7::session::SessionEvent;
using hicar7::session::SessionEventKind;
using hicar7::session::SessionLayer;

namespace {

SessionEvent event(SessionEventKind kind) {
  SessionEvent e;
  e.kind = kind;
  return e;
}

std::string json_of(const SessionEvent& e) { return JsonCodec::encode_compact(app_event_for(e)); }

const JsonValue* field(const JsonValue& value, const char* key) { return value.find(key); }

bool has_string(const JsonValue& value, const char* key, const std::string& want) {
  const JsonValue* v = field(value, key);
  return v != nullptr && v->is_string() && v->text() == want;
}

bool has_number(const JsonValue& value, const char* key, int want) {
  const JsonValue* v = field(value, key);
  return v != nullptr && v->is_number() && std::stoi(v->text()) == want;
}

bool has_bool(const JsonValue& value, const char* key, bool want) {
  const JsonValue* v = field(value, key);
  return v != nullptr && v->is_bool() && v->as_bool() == want;
}

} // namespace

HICAR7_TEST(serve_bridge_maps_every_event_kind) {
  SessionEvent listening = event(SessionEventKind::CONTROL_LISTENING);
  listening.port = 41000;
  CHECK_TRUE(has_number(app_event_for(listening), "port", 41000));
  CHECK_TRUE(has_string(app_event_for(listening), "ev", "listening"));

  SessionEvent phone = event(SessionEventKind::PHONE_CONNECTED);
  phone.text = "192.168.66.100";
  CHECK_TRUE(has_string(app_event_for(phone), "ev", "phone"));
  CHECK_TRUE(has_string(app_event_for(phone), "remote", "192.168.66.100"));

  SessionEvent control = event(SessionEventKind::CONTROL_HANDSHAKE_COMPLETED);
  control.flag = true;
  CHECK_TRUE(has_bool(app_event_for(control), "encrypted", true));

  SessionEvent auth = event(SessionEventKind::AUTH_STARTED);
  auth.auth_mode = AuthMode::TRUSTED_RECONNECT;
  CHECK_TRUE(has_string(app_event_for(auth), "mode", "trusted"));
  auth.auth_mode = AuthMode::PIN_PAIRING;
  CHECK_TRUE(has_string(app_event_for(auth), "mode", "pin"));

  SessionEvent pin = event(SessionEventKind::SHOW_PIN_CODE);
  pin.text = "483920";
  CHECK_TRUE(has_string(app_event_for(pin), "ev", "pin"));
  CHECK_TRUE(has_string(app_event_for(pin), "code", "483920"));

  CHECK_TRUE(has_string(app_event_for(event(SessionEventKind::AUTHENTICATED)), "ev", "authenticated"));

  SessionEvent device = event(SessionEventKind::DEVICE_SESSION_READY);
  device.keep_alive = KeepAliveMode::UDP;
  CHECK_TRUE(has_string(app_event_for(device), "keepAlive", "udp"));

  SessionEvent projection = event(SessionEventKind::PROJECTION_REQUESTED);
  projection.port = 42000;
  CHECK_TRUE(has_number(app_event_for(projection), "port", 42000));

  CHECK_TRUE(has_string(app_event_for(event(SessionEventKind::PLAY_ACCEPTED)), "ev", "playAccepted"));
  CHECK_TRUE(has_string(app_event_for(event(SessionEventKind::PROJECTION_PAUSED)), "ev", "projectionPaused"));

  SessionEvent log = event(SessionEventKind::DIAGNOSTIC);
  log.text = "等手机连接";
  CHECK_TRUE(has_string(app_event_for(log), "text", "等手机连接"));

  SessionEvent ended = event(SessionEventKind::ENDED);
  ended.reason.kind = EndReasonKind::KEEPALIVE_TIMEOUT;
  ended.reason.layer = SessionLayer::DMSDP;
  CHECK_TRUE(has_string(app_event_for(ended), "ev", "ended"));
  const JsonValue* reason = field(app_event_for(ended), "reason");
  CHECK_TRUE(reason != nullptr && reason->is_string() && !reason->text().empty());
}

HICAR7_TEST(serve_bridge_video_events_carry_parameters) {
  SessionEvent negotiated = event(SessionEventKind::VIDEO_NEGOTIATED);
  negotiated.video = hicar7::session::VideoParameters{1280, 720, 30, true, true, false};
  const JsonValue out = app_event_for(negotiated);
  CHECK_TRUE(has_string(out, "ev", "video"));
  CHECK_TRUE(has_bool(out, "started", false));
  CHECK_TRUE(has_number(out, "w", 1280));
  CHECK_TRUE(has_number(out, "h", 720));
  CHECK_TRUE(has_number(out, "fps", 30));
  const JsonValue* input = field(out, "input");
  CHECK_TRUE(input != nullptr && input->is_object());
  if (input != nullptr) {
    CHECK_TRUE(has_bool(*input, "touch", true));
    CHECK_TRUE(has_bool(*input, "key", true));
    CHECK_TRUE(has_bool(*input, "text", false));
  }

  SessionEvent started = event(SessionEventKind::VIDEO_STARTED);
  started.video = hicar7::session::VideoParameters{1920, 1080, 60, false, false, false};
  CHECK_TRUE(has_bool(app_event_for(started), "started", true));

  // 没有参数时不该冒出 w/h（渲染器就不能照着画）
  SessionEvent bare = event(SessionEventKind::VIDEO_NEGOTIATED);
  const JsonValue bare_out = app_event_for(bare);
  CHECK_TRUE(field(bare_out, "w") == nullptr);
  CHECK_TRUE(field(bare_out, "h") == nullptr);
}

HICAR7_TEST(serve_bridge_pin_code_travels_only_in_the_pin_event) {
  // 连接码是敏感信息：只有 SHOW_PIN_CODE 才允许把它带出去。
  // PHONE_CONNECTED（remote）与 DIAGNOSTIC（log）按契约本来就带文本，单独放行。
  const std::string code = "483920";
  const SessionEventKind allowed_text[] = {SessionEventKind::PHONE_CONNECTED, SessionEventKind::DIAGNOSTIC};
  const SessionEventKind every[] = {
      SessionEventKind::CONTROL_LISTENING,        SessionEventKind::CONTROL_HANDSHAKE_COMPLETED,
      SessionEventKind::AUTH_STARTED,             SessionEventKind::AUTHENTICATED,
      SessionEventKind::DEVICE_SESSION_READY,     SessionEventKind::PROJECTION_REQUESTED,
      SessionEventKind::VIDEO_NEGOTIATED,         SessionEventKind::VIDEO_STARTED,
      SessionEventKind::PROJECTION_PAUSED,        SessionEventKind::ENDED};

  for (SessionEventKind kind : every) {
    SessionEvent e = event(kind);
    e.text = code; // 就算上游手滑把连接码塞进别的种类，也不能漏给应用
    const std::string json = json_of(e);
    bool carries = json.find(code) != std::string::npos;
    for (SessionEventKind skip : allowed_text) {
      if (kind == skip) carries = false; // 这两种的文本本来就该带出去
    }
    CHECK_TRUE(!carries);
  }

  SessionEvent pin = event(SessionEventKind::SHOW_PIN_CODE);
  pin.text = code;
  CHECK_TRUE(json_of(pin).find(code) != std::string::npos);
}

HICAR7_TEST(serve_bridge_queue_keeps_order_and_counts) {
  EventQueue queue(4);
  for (int i = 1; i <= 3; ++i) {
    JsonValue e = JsonValue::make_object();
    e.put("seq", JsonValue::make_number(std::to_string(i)));
    queue.push(e);
  }
  CHECK_EQ(queue.size(), std::size_t{3});
  CHECK_EQ(queue.pushed(), 3u);
  CHECK_EQ(queue.dropped(), 0u);

  for (int i = 1; i <= 3; ++i) {
    JsonValue out;
    CHECK_TRUE(queue.pop(out));
    CHECK_TRUE(has_number(out, "seq", i));
  }
  JsonValue empty;
  CHECK_TRUE(!queue.pop(empty));
  CHECK_EQ(queue.size(), std::size_t{0});
}

HICAR7_TEST(serve_bridge_queue_drops_the_oldest_at_capacity) {
  EventQueue queue(2);
  for (int i = 1; i <= 3; ++i) {
    JsonValue e = JsonValue::make_object();
    e.put("seq", JsonValue::make_number(std::to_string(i)));
    queue.push(e);
  }
  CHECK_EQ(queue.pushed(), 3u);
  CHECK_EQ(queue.dropped(), 1u);
  CHECK_EQ(queue.size(), std::size_t{2});
  JsonValue out;
  CHECK_TRUE(queue.pop(out));
  CHECK_TRUE(has_number(out, "seq", 2)); // 最旧的一条（1）被丢
  CHECK_TRUE(queue.pop(out));
  CHECK_TRUE(has_number(out, "seq", 3));
}

HICAR7_TEST(serve_bridge_queue_is_safe_across_threads) {
  // 协议线程 push、主线程 pop：计数必须守恒，且**收到的顺序不乱**（丢的只是被挤掉的旧事件）。
  EventQueue queue(512);
  constexpr int kEvents = 5000;
  std::atomic<bool> done{false};
  std::atomic<int> received{0};
  std::atomic<int> out_of_order{0};

  std::thread producer([&] {
    for (int i = 1; i <= kEvents; ++i) {
      JsonValue e = JsonValue::make_object();
      e.put("ev", JsonValue::make_string("log"));
      e.put("seq", JsonValue::make_number(std::to_string(i)));
      queue.push(e);
    }
    done.store(true);
  });

  std::thread consumer([&] {
    int last = 0;
    for (;;) {
      JsonValue out;
      if (queue.pop(out)) {
        const JsonValue* seq = out.find("seq");
        if (seq == nullptr || !seq->is_number()) { // 生产的是 Number，别写成 is_string
          out_of_order.fetch_add(1);
          continue;
        }
        const int value = std::stoi(seq->text());
        if (value <= last) out_of_order.fetch_add(1);
        last = value;
        received.fetch_add(1);
        continue;
      }
      if (done.load() && queue.size() == 0) return;
      std::this_thread::yield();
    }
  });

  producer.join();
  consumer.join();
  CHECK_EQ(out_of_order.load(), 0);
  CHECK_TRUE(received.load() > 0);
  // 守恒：推入 = 收到 + 丢弃
  CHECK_EQ(static_cast<std::uint64_t>(received.load()) + queue.dropped(),
           static_cast<std::uint64_t>(kEvents));
}
