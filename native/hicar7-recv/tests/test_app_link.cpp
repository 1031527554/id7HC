// SPDX-License-Identifier: GPL-3.0-only
// 服务侧应用链路（行分隔 JSON）的测试：与 apps/hicar7_app/src/protocol.js 同语义的
// 行处理（CR/空行/坏 JSON/半行），两个 socket 的收发、排队与限流。
#include "service/app_link.h"

#include "check.h"
#include "common/error.h"
#include "common/json.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

using hicar7::common::JsonCodec;
using hicar7::common::JsonValue;
using hicar7::service::AppLink;

namespace {

std::string temp_dir() {
  char templ[] = "/tmp/hicar7-applink-XXXXXX";
  const char* dir = ::mkdtemp(templ);
  if (dir == nullptr) throw std::runtime_error("mkdtemp failed");
  return std::string(dir);
}

int connect_unix(const std::string& path) {
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  if (path.size() >= sizeof(addr.sun_path)) return -1;
  std::memcpy(addr.sun_path, path.c_str(), path.size());
  const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) return -1;
  if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
    ::close(fd);
    return -1;
  }
  return fd;
}

void send_all(int fd, const std::string& data) {
  std::size_t sent = 0;
  while (sent < data.size()) {
    const ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
    if (n <= 0) return;
    sent += static_cast<std::size_t>(n);
  }
}

// 等到至少收到 want 字节，或者超时。返回收到的内容。
std::string recv_until(int fd, std::size_t want, int timeout_ms) {
  std::string out;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (out.size() < want) {
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                          deadline - std::chrono::steady_clock::now())
                          .count();
    if (left <= 0) break;
    pollfd p{};
    p.fd = fd;
    p.events = POLLIN;
    if (::poll(&p, 1, static_cast<int>(left)) <= 0) continue;
    char buffer[512];
    const ssize_t n = ::recv(fd, buffer, sizeof(buffer), 0);
    if (n <= 0) break;
    out.append(buffer, static_cast<std::size_t>(n));
  }
  return out;
}

// 轮询服务直到条件成立或超时（测试里不用 sleep 盲等）。
template <typename Predicate>
void pump(AppLink& link, Predicate done, int timeout_ms = 2000) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (std::chrono::steady_clock::now() < deadline) {
    link.poll(1);
    if (done()) return;
  }
}

struct Capture {
  std::vector<std::string> ops;
  void on_op(const JsonValue& value) {
    const JsonValue* op = value.find("op");
    ops.push_back(op && op->is_string() ? op->text() : std::string("<none>"));
  }
};

} // namespace

HICAR7_TEST(applink_receives_ops_in_order) {
  const std::string dir = temp_dir();
  Capture capture;
  AppLink::Options options;
  options.control_path = dir + "/control.sock";
  options.events_path = dir + "/events.sock";
  AppLink link(options, [&](const JsonValue& v) { capture.on_op(v); });
  link.start();

  const int control = connect_unix(options.control_path);
  CHECK_TRUE(control >= 0);
  send_all(control, "{\"op\":\"start\"}\n{\"op\":\"status\"}\n");
  pump(link, [&] { return link.ops_received() == 2; });
  CHECK_EQ(link.ops_received(), 2u);
  CHECK_EQ(capture.ops.size(), 2u);
  if (capture.ops.size() == 2) {
    CHECK_EQ(capture.ops[0], std::string("start"));
    CHECK_EQ(capture.ops[1], std::string("status"));
  }
  CHECK_EQ(link.ops_malformed(), 0u);
  CHECK_TRUE(link.control_connected());

  ::close(control);
  link.close();
  ::rmdir(dir.c_str());
}

HICAR7_TEST(applink_ignores_cr_and_empty_and_counts_malformed) {
  const std::string dir = temp_dir();
  Capture capture;
  AppLink::Options options;
  options.control_path = dir + "/control.sock";
  options.events_path = dir + "/events.sock";
  AppLink link(options, [&](const JsonValue& v) { capture.on_op(v); });
  link.start();

  const int control = connect_unix(options.control_path);
  CHECK_TRUE(control >= 0);
  // CR 结尾、空行、坏 JSON、正常行
  send_all(control, "{\"op\":\"status\"}\r\n\n{\"op\":\n{\"op\":\"stop\"}\n");
  pump(link, [&] { return link.ops_received() == 2 && link.ops_malformed() == 1; });
  CHECK_EQ(link.ops_received(), 2u);
  CHECK_EQ(link.ops_malformed(), 1u); // 坏 JSON 只计数，不断连接
  CHECK_TRUE(link.control_connected());

  ::close(control);
  link.close();
  ::rmdir(dir.c_str());
}

HICAR7_TEST(applink_reassembles_a_split_line) {
  const std::string dir = temp_dir();
  Capture capture;
  AppLink::Options options;
  options.control_path = dir + "/control.sock";
  options.events_path = dir + "/events.sock";
  AppLink link(options, [&](const JsonValue& v) { capture.on_op(v); });
  link.start();

  const int control = connect_unix(options.control_path);
  CHECK_TRUE(control >= 0);
  send_all(control, "{\"op\":\"sta");
  link.poll(20);
  CHECK_EQ(link.ops_received(), 0u); // 半行不算一条
  send_all(control, "rt\"}\n");
  pump(link, [&] { return link.ops_received() == 1; });
  CHECK_EQ(link.ops_received(), 1u);
  if (!capture.ops.empty()) CHECK_EQ(capture.ops[0], std::string("start"));

  ::close(control);
  link.close();
  ::rmdir(dir.c_str());
}

HICAR7_TEST(applink_sends_events_to_events_socket) {
  const std::string dir = temp_dir();
  AppLink::Options options;
  options.control_path = dir + "/control.sock";
  options.events_path = dir + "/events.sock";
  AppLink link(options, [](const JsonValue&) {});
  link.start();

  const int events = connect_unix(options.events_path);
  CHECK_TRUE(events >= 0);
  pump(link, [&] { return link.events_connected(); });
  CHECK_TRUE(link.events_connected());

  JsonValue event = JsonValue::make_object();
  event.put("ev", JsonValue::make_string("authenticated"));
  CHECK_TRUE(link.send_event(event));
  const std::string received = recv_until(events, 1, 2000);
  CHECK_EQ(received, std::string("{\"ev\":\"authenticated\"}\n"));
  CHECK_EQ(link.events_sent(), 1u);

  ::close(events);
  link.close();
  ::rmdir(dir.c_str());
}

HICAR7_TEST(applink_queues_events_until_the_app_connects) {
  const std::string dir = temp_dir();
  AppLink::Options options;
  options.control_path = dir + "/control.sock";
  options.events_path = dir + "/events.sock";
  AppLink link(options, [](const JsonValue&) {});
  link.start();

  // 应用还没连 events：事件排队而不是丢
  JsonValue pin = JsonValue::make_object();
  pin.put("ev", JsonValue::make_string("pin"));
  pin.put("code", JsonValue::make_string("123456"));
  CHECK_TRUE(!link.send_event(pin));
  CHECK_EQ(link.events_queued(), 1u);
  CHECK_EQ(link.events_sent(), 0u);

  const int events = connect_unix(options.events_path);
  CHECK_TRUE(events >= 0);
  pump(link, [&] { return link.events_sent() == 1; });
  const std::string received = recv_until(events, 1, 2000);
  CHECK_EQ(received, std::string("{\"ev\":\"pin\",\"code\":\"123456\"}\n"));
  CHECK_EQ(link.events_queued(), 0u);

  ::close(events);
  link.close();
  ::rmdir(dir.c_str());
}

HICAR7_TEST(applink_drops_the_oldest_event_when_the_queue_is_full) {
  const std::string dir = temp_dir();
  AppLink::Options options;
  options.control_path = dir + "/control.sock";
  options.events_path = dir + "/events.sock";
  options.max_queued_events = 2;
  AppLink link(options, [](const JsonValue&) {});
  link.start();

  for (int i = 1; i <= 3; ++i) {
    JsonValue event = JsonValue::make_object();
    event.put("ev", JsonValue::make_string("frame"));
    event.put("seq", JsonValue::make_number(std::to_string(i)));
    link.send_event(event);
  }
  CHECK_EQ(link.events_queued(), 2u);
  CHECK_EQ(link.events_dropped(), 1u);

  const int events = connect_unix(options.events_path);
  CHECK_TRUE(events >= 0);
  pump(link, [&] { return link.events_sent() == 2; });
  const std::string received = recv_until(events, 20, 2000);
  CHECK_TRUE(received.find("\"seq\":2") != std::string::npos); // 最旧的一条（seq=1）被丢
  CHECK_TRUE(received.find("\"seq\":3") != std::string::npos);
  CHECK_TRUE(received.find("\"seq\":1") == std::string::npos);

  ::close(events);
  link.close();
  ::rmdir(dir.c_str());
}

HICAR7_TEST(applink_breaks_a_connection_that_never_ends_a_line) {
  const std::string dir = temp_dir();
  AppLink::Options options;
  options.control_path = dir + "/control.sock";
  options.events_path = dir + "/events.sock";
  options.max_line_bytes = 256;
  AppLink link(options, [](const JsonValue&) {});
  link.start();

  const int control = connect_unix(options.control_path);
  CHECK_TRUE(control >= 0);
  send_all(control, std::string(1000, 'x')); // 没有换行
  pump(link, [&] { return link.lines_too_long() > 0; }, 2000);
  CHECK_TRUE(link.lines_too_long() >= 1);
  CHECK_TRUE(!link.control_connected()); // 断开而不是把内存喂爆
  CHECK_EQ(link.ops_received(), 0u);

  ::close(control);
  link.close();
  ::rmdir(dir.c_str());
}

HICAR7_TEST(applink_rejects_a_second_control_connection) {
  const std::string dir = temp_dir();
  AppLink::Options options;
  options.control_path = dir + "/control.sock";
  options.events_path = dir + "/events.sock";
  AppLink link(options, [](const JsonValue&) {});
  link.start();

  const int first = connect_unix(options.control_path);
  CHECK_TRUE(first >= 0);
  pump(link, [&] { return link.control_connected(); });

  // 第二条：服务会立刻关掉它，不该顶掉第一条
  const int second = connect_unix(options.control_path);
  CHECK_TRUE(second >= 0);
  pump(link, [&] { return recv_until(second, 1, 50).empty(); }, 2000);
  CHECK_TRUE(link.control_connected());

  send_all(first, "{\"op\":\"status\"}\n");
  pump(link, [&] { return link.ops_received() == 1; });
  CHECK_EQ(link.ops_received(), 1u);

  ::close(first);
  ::close(second);
  link.close();
  ::rmdir(dir.c_str());
}

HICAR7_TEST(applink_start_unlinks_a_stale_socket) {
  const std::string dir = temp_dir();
  AppLink::Options options;
  options.control_path = dir + "/control.sock";
  options.events_path = dir + "/events.sock";
  // 模拟上次崩溃留下的 socket 文件
  const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
  CHECK_TRUE(fd >= 0);
  if (fd >= 0) {
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, options.control_path.c_str(), options.control_path.size());
    CHECK_EQ(::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)), 0);
    ::close(fd);
  }
  AppLink link(options, [](const JsonValue&) {});
  link.start(); // 必须能起来
  const int control = connect_unix(options.control_path);
  CHECK_TRUE(control >= 0);
  ::close(control);
  link.close();
  ::rmdir(dir.c_str());
}
