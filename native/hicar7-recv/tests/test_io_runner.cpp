// SPDX-License-Identifier: GPL-3.0-only
// SocketRunner 的测试：用**真实环回** TCP/UDP 驱动一个脚本化的 SessionLogic（不依赖尚未移植的协议层）。
//
// 覆盖（对照上游 SocketRunner.kt 的语义）：
//   · 监听 → 手机连上来 → 双向读写；对端 EOF → on_closed；对端 IP 交回
//   · 关闭动作（Close）之后该 id 的数据与错误不再交回
//   · require_local_host 不匹配的连接被关掉、监听继续等；匹配时正常接受
//   · 主动连接（connect + 超时路径）后读写、对端关闭
//   · BindUdp（固定端口、收任意来源、回发到来源）与 OpenUdp（connect 后双向）
//   · submit() 在协议线程上执行（用 SendDatagram 验证）
//   · 定时：next_tick_at_millis → on_tick
//   · stop() 正常收尾；协议线程不理会 stop 时 close() 超时强关
//   · 背压：1 块读缓冲 + 处理慢 → 读线程停下、对端被 TCP 流控卡住
#include "io/socket_runner.h"

#include "session/session_types.h"

#include "check.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using hicar7::io::SocketRunner;
using namespace hicar7::session;

namespace {

std::int64_t now_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

SessionEvent ended_event() {
  SessionEvent event;
  event.kind = SessionEventKind::ENDED;
  event.reason.kind = EndReasonKind::LOCAL_STOP;
  event.reason.detail = "test";
  return event;
}

// ── 脚本化的会话逻辑：每个回调可挂一个返回动作/事件的函数；调用记录可等待。
class FakeLogic : public SessionLogic {
public:
  std::mutex mutex;
  std::condition_variable cv;
  std::vector<std::string> calls;

  SessionOutputs start_outputs;
  std::function<SessionOutputs(int id, const std::string& remote)> accepted_fn;
  std::function<SessionOutputs(int id, const std::uint8_t* data, std::size_t length)> data_fn;
  std::function<SessionOutputs(int id)> closed_fn;
  std::function<SessionOutputs(int id, const std::string& message)> io_error_fn;
  std::function<SessionOutputs(int id, int port)> listening_fn;
  std::function<SessionOutputs(int id)> connected_fn;
  std::function<SessionOutputs(int id, const std::uint8_t* data, std::size_t length)> datagram_fn;
  std::function<SessionOutputs()> stop_fn;
  std::function<SessionOutputs()> tick_fn;

  std::optional<std::int64_t> tick_at;
  bool ended = false;
  int ticks = 0;
  int listening_port = 0;

  void note(const std::string& what) {
    {
      std::lock_guard<std::mutex> guard(mutex);
      calls.push_back(what);
    }
    cv.notify_all();
  }

  bool wait_for_call(const std::string& prefix, int timeout_ms) {
    std::unique_lock<std::mutex> guard(mutex);
    return cv.wait_for(guard, std::chrono::milliseconds(timeout_ms), [&] {
      for (const auto& call : calls) {
        if (call.rfind(prefix, 0) == 0) return true;
      }
      return false;
    });
  }

  int count(const std::string& prefix) {
    std::lock_guard<std::mutex> guard(mutex);
    int total = 0;
    for (const auto& call : calls) {
      if (call.rfind(prefix, 0) == 0) ++total;
    }
    return total;
  }

  std::vector<std::string> snapshot() {
    std::lock_guard<std::mutex> guard(mutex);
    return calls;
  }

  void finish() {
    {
      std::lock_guard<std::mutex> guard(mutex);
      ended = true;
    }
    cv.notify_all();
  }

  // SessionLogic
  std::optional<std::int64_t> next_tick_at_millis() const override { return tick_at; }
  bool is_ended() const override { return ended; }

  SessionOutputs start(std::int64_t) override {
    note("start");
    return start_outputs;
  }
  SessionOutputs on_listening(int id, int port, std::int64_t) override {
    {
      std::lock_guard<std::mutex> guard(mutex);
      listening_port = port;
    }
    note("listening:" + std::to_string(id) + ":" + std::to_string(port));
    if (listening_fn) return listening_fn(id, port);
    return {};
  }
  SessionOutputs on_accepted(int id, const std::string& remote_host, std::int64_t) override {
    note("accepted:" + std::to_string(id) + ":" + remote_host);
    if (accepted_fn) return accepted_fn(id, remote_host);
    return {};
  }
  SessionOutputs on_connected(int id, std::int64_t) override {
    note("connected:" + std::to_string(id));
    if (connected_fn) return connected_fn(id);
    return {};
  }
  SessionOutputs on_data(int id, const std::uint8_t* data, std::size_t offset, std::size_t length,
                         std::int64_t) override {
    note("data:" + std::to_string(id) + ":" + std::to_string(length));
    if (data_fn) return data_fn(id, data + offset, length);
    return {};
  }
  SessionOutputs on_datagram(int id, const std::uint8_t* data, std::size_t offset,
                             std::size_t length, std::int64_t) override {
    note("datagram:" + std::to_string(id) + ":" + std::string(reinterpret_cast<const char*>(data + offset), length));
    if (datagram_fn) return datagram_fn(id, data + offset, length);
    return {};
  }
  SessionOutputs on_closed(int id, std::int64_t) override {
    note("closed:" + std::to_string(id));
    if (closed_fn) return closed_fn(id);
    return {};
  }
  SessionOutputs on_io_error(int id, const std::string& message, std::int64_t) override {
    note("io_error:" + std::to_string(id) + ":" + message);
    if (io_error_fn) return io_error_fn(id, message);
    return {};
  }
  SessionOutputs on_tick(std::int64_t) override {
    ++ticks;
    note("tick");
    if (tick_fn) return tick_fn();
    return {};
  }
  SessionOutputs stop(std::int64_t) override {
    note("stop");
    if (stop_fn) return stop_fn();
    return {};
  }
};

// ── 环回 socket 工具

void set_timeouts(int fd, int ms) {
  timeval tv{};
  tv.tv_sec = ms / 1000;
  tv.tv_usec = (ms % 1000) * 1000;
  ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

// 把发送缓冲压小：背压测试里内核默认会自调到数 MB，2 MiB 根本填不满。
void set_sndbuf(int fd, int bytes) { ::setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bytes, sizeof(bytes)); }

int tcp_listen_any(int& port) {
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return -1;
  int one = 1;
  ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = 0;
  if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || ::listen(fd, 4) != 0) {
    ::close(fd);
    return -1;
  }
  sockaddr_in bound{};
  socklen_t len = sizeof(bound);
  ::getsockname(fd, reinterpret_cast<sockaddr*>(&bound), &len);
  port = ntohs(bound.sin_port);
  return fd;
}

int tcp_connect_loopback(int port) {
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return -1;
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = htons(static_cast<std::uint16_t>(port));
  if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
    ::close(fd);
    return -1;
  }
  set_timeouts(fd, 2000);
  return fd;
}

int udp_bind_any(int& port) {
  const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0) return -1;
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = 0;
  if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
    ::close(fd);
    return -1;
  }
  sockaddr_in bound{};
  socklen_t len = sizeof(bound);
  ::getsockname(fd, reinterpret_cast<sockaddr*>(&bound), &len);
  port = ntohs(bound.sin_port);
  set_timeouts(fd, 2000);
  return fd;
}

bool udp_send_to(int fd, int port, const std::string& text) {
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = htons(static_cast<std::uint16_t>(port));
  return ::sendto(fd, text.data(), text.size(), 0, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) ==
         static_cast<ssize_t>(text.size());
}

std::string udp_recv(int fd, int timeout_ms) {
  set_timeouts(fd, timeout_ms);
  char buf[256] = {0};
  const ssize_t n = ::recv(fd, buf, sizeof(buf) - 1, 0);
  if (n <= 0) return std::string();
  return std::string(buf, static_cast<std::size_t>(n));
}

// 收一个数据报并学习来源端口（UDP 的"回发"路径要靠它）。
std::string udp_recv_from(int fd, int& from_port, int timeout_ms) {
  set_timeouts(fd, timeout_ms);
  char buf[256] = {0};
  sockaddr_in from{};
  socklen_t len = sizeof(from);
  const ssize_t n = ::recvfrom(fd, buf, sizeof(buf) - 1, 0, reinterpret_cast<sockaddr*>(&from), &len);
  if (n <= 0) return std::string();
  from_port = ntohs(from.sin_port);
  return std::string(buf, static_cast<std::size_t>(n));
}

// 读到指定字节数（或超时/EOF）。
std::string read_exactly(int fd, std::size_t want, int timeout_ms) {
  set_timeouts(fd, timeout_ms);
  std::string out;
  char buf[4096];
  while (out.size() < want) {
    const ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
    if (n <= 0) break;
    out.append(buf, static_cast<std::size_t>(n));
  }
  return out;
}

SocketRunner::Options test_options() {
  SocketRunner::Options options;
  options.connect_timeout_ms = 1000;
  options.read_buffer_bytes = 4096;
  options.buffers_per_connection = 2;
  options.stop_grace_ms = 800;
  options.thread_name = "hicar7-test";
  return options;
}

} // namespace

// ─────────────────────────────────────────────────────── 监听 / 接受 / 读写

HICAR7_TEST(io_listen_accept_echo_and_closed) {
  FakeLogic logic;
  ListenAction listen;
  listen.id = 1;
  listen.channel = SessionChannel::CONTROL;
  listen.host = "127.0.0.1";
  listen.port = 0;
  listen.accept_id = 2;
  logic.start_outputs = {listen};
  std::string received;
  logic.accepted_fn = [](int, const std::string&) -> SessionOutputs {
    WriteAction write;
    write.id = 2;
    write.bytes = {'h', 'e', 'l', 'l', 'o', '\n'};
    return {write};
  };
  logic.data_fn = [&](int, const std::uint8_t* data, std::size_t length) -> SessionOutputs {
    received.append(reinterpret_cast<const char*>(data), length);
    if (received.find("ping") != std::string::npos) {
      WriteAction write;
      write.id = 2;
      write.bytes = {'p', 'o', 'n', 'g', '\n'};
      return {write};
    }
    return {};
  };

  SocketRunner::Options options = test_options();
  options.log = [](const std::string& text) { std::printf("    [runner] %s\n", text.c_str()); };
  SocketRunner runner(logic, [](const SessionEvent&) {}, options);
  runner.start();
  CHECK_TRUE(logic.wait_for_call("listening:1:", 3000));
  const int port = logic.listening_port;
  CHECK_TRUE(port > 0);

  const int client = tcp_connect_loopback(port);
  CHECK_TRUE(client >= 0);
  CHECK_TRUE(logic.wait_for_call("accepted:2:", 3000));
  CHECK_EQ(read_exactly(client, 6, 2000), std::string("hello\n"));
  CHECK_EQ(::send(client, "ping\n", 5, 0), 5);
  CHECK_EQ(read_exactly(client, 5, 2000), std::string("pong\n"));
  CHECK_TRUE(received.find("ping") != std::string::npos);

  // 对端关闭 → on_closed
  ::close(client);
  CHECK_TRUE(logic.wait_for_call("closed:2", 3000));
  // 远端 IP 应是 127.0.0.1
  bool remote_ok = false;
  for (const auto& call : logic.snapshot()) {
    if (call.rfind("accepted:2:", 0) == 0 && call.find("127.0.0.1") != std::string::npos) remote_ok = true;
  }
  CHECK_TRUE(remote_ok);

  const std::int64_t close_begin = now_ms();
  runner.close();
  const std::int64_t close_ms = now_ms() - close_begin;
  if (!runner.is_terminated()) {
    std::printf("    close() 用了 %lld ms 但协议线程仍未结束；线程调用记录：\n", (long long)close_ms);
    for (const auto& call : logic.snapshot()) std::printf("      %s\n", call.c_str());
  }
  CHECK_TRUE(runner.is_terminated());
  CHECK_EQ(runner.failure_message(), std::string());
}

HICAR7_TEST(io_close_action_stops_data_and_errors) {
  FakeLogic logic;
  ListenAction listen;
  listen.id = 1;
  listen.channel = SessionChannel::CONTROL;
  listen.host = "127.0.0.1";
  listen.accept_id = 2;
  logic.start_outputs = {listen};
  logic.accepted_fn = [](int, const std::string&) -> SessionOutputs {
    WriteAction write;
    write.id = 2;
    write.bytes = {'b', 'y', 'e'};
    CloseAction close;
    close.id = 2;
    return {write, close};
  };

  SocketRunner runner(logic, [](const SessionEvent&) {}, test_options());
  runner.start();
  CHECK_TRUE(logic.wait_for_call("listening:1:", 3000));
  const int client = tcp_connect_loopback(logic.listening_port);
  CHECK_TRUE(client >= 0);
  CHECK_TRUE(logic.wait_for_call("accepted:2:", 3000));
  CHECK_EQ(read_exactly(client, 3, 2000), std::string("bye"));
  // 关闭之后：再写、再关都不会交回数据/错误/关闭
  (void)::send(client, "more", 4, 0);
  ::close(client);
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  CHECK_EQ(logic.count("data:2"), 0);
  CHECK_EQ(logic.count("closed:2"), 0);
  CHECK_EQ(logic.count("io_error:2"), 0);
  runner.close();
}

HICAR7_TEST(io_require_local_host_rejects_then_accepts) {
  // 不匹配：连接被关掉、监听继续等，永远不 Accepted
  {
    FakeLogic logic;
    ListenAction listen;
    listen.id = 1;
    listen.channel = SessionChannel::AUTH;
    listen.host = "127.0.0.1";
    listen.accept_id = 2;
    listen.require_local_host = std::string("192.0.2.1"); // 环回上永远不会是本端地址
    logic.start_outputs = {listen};
    SocketRunner runner(logic, [](const SessionEvent&) {}, test_options());
    runner.start();
    CHECK_TRUE(logic.wait_for_call("listening:1:", 3000));
    const int first = tcp_connect_loopback(logic.listening_port);
    CHECK_TRUE(first >= 0);
    // 连接会被立刻关闭：recv 得到 0（或复位）
    CHECK_EQ(read_exactly(first, 1, 2000), std::string());
    const int second = tcp_connect_loopback(logic.listening_port);
    CHECK_TRUE(second >= 0);
    CHECK_EQ(read_exactly(second, 1, 2000), std::string());
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    CHECK_EQ(logic.count("accepted:2"), 0);
    ::close(first);
    ::close(second);
    runner.close();
  }
  // 匹配：正常接受
  {
    FakeLogic logic;
    ListenAction listen;
    listen.id = 1;
    listen.channel = SessionChannel::AUTH;
    listen.host = "127.0.0.1";
    listen.accept_id = 2;
    listen.require_local_host = std::string("127.0.0.1");
    logic.start_outputs = {listen};
    SocketRunner runner(logic, [](const SessionEvent&) {}, test_options());
    runner.start();
    CHECK_TRUE(logic.wait_for_call("listening:1:", 3000));
    const int client = tcp_connect_loopback(logic.listening_port);
    CHECK_TRUE(client >= 0);
    CHECK_TRUE(logic.wait_for_call("accepted:2:", 3000));
    ::close(client);
    runner.close();
  }
}

// ─────────────────────────────────────────────────────────── 主动连接

HICAR7_TEST(io_outgoing_connect_reads_writes_and_eof) {
  int server_port = 0;
  const int server = tcp_listen_any(server_port);
  CHECK_TRUE(server >= 0);
  std::thread server_thread([server] {
    sockaddr_in peer{};
    socklen_t len = sizeof(peer);
    const int conn = ::accept(server, reinterpret_cast<sockaddr*>(&peer), &len);
    if (conn < 0) return;
    char buf[16] = {0};
    (void)::recv(conn, buf, sizeof(buf) - 1, 0); // "hi"
    (void)::send(conn, "yo", 2, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    ::close(conn);
  });

  FakeLogic logic;
  ConnectAction connect;
  connect.id = 5;
  connect.channel = SessionChannel::VIDEO;
  connect.host = "127.0.0.1";
  connect.port = server_port;
  logic.start_outputs = {connect};
  std::string got;
  logic.connected_fn = [](int id) -> SessionOutputs {
    WriteAction write;
    write.id = id;
    write.bytes = {'h', 'i'};
    return {write};
  };
  logic.data_fn = [&](int, const std::uint8_t* data, std::size_t length) -> SessionOutputs {
    got.append(reinterpret_cast<const char*>(data), length);
    return {};
  };

  SocketRunner runner(logic, [](const SessionEvent&) {}, test_options());
  runner.start();
  CHECK_TRUE(logic.wait_for_call("connected:5", 3000));
  CHECK_TRUE(logic.wait_for_call("data:5:", 3000));
  CHECK_EQ(got, std::string("yo"));
  CHECK_TRUE(logic.wait_for_call("closed:5", 3000));
  runner.close();
  server_thread.join();
  ::close(server);
}

HICAR7_TEST(io_connect_failure_reports_io_error) {
  // 选一个刚被关掉的端口：连接应当失败并交回 io_error（不是崩溃、不是静默）
  int port = 0;
  const int probe = tcp_listen_any(port);
  CHECK_TRUE(probe >= 0);
  ::close(probe);

  FakeLogic logic;
  ConnectAction connect;
  connect.id = 9;
  connect.channel = SessionChannel::HISIGHT_CONTROL;
  connect.host = "127.0.0.1";
  connect.port = port;
  logic.start_outputs = {connect};
  SocketRunner runner(logic, [](const SessionEvent&) {}, test_options());
  runner.start();
  CHECK_TRUE(logic.wait_for_call("io_error:9:", 4000));
  const std::string message = logic.snapshot().back();
  CHECK_TRUE(message.find("连接") != std::string::npos);
  runner.close();
}

// ───────────────────────────────────────────────────────────────── UDP

HICAR7_TEST(io_bind_udp_receives_and_replies_to_source) {
  FakeLogic logic;
  BindUdpAction bind;
  bind.id = 7;
  bind.channel = SessionChannel::AUDIO;
  bind.local_host = "127.0.0.1";
  bind.local_port = 0;
  logic.start_outputs = {bind};
  logic.datagram_fn = [](int id, const std::uint8_t*, std::size_t) -> SessionOutputs {
    SendDatagramAction send;
    send.id = id;
    send.bytes = {'x', 'y', 'z'};
    return {send};
  };

  SocketRunner runner(logic, [](const SessionEvent&) {}, test_options());
  runner.start();
  CHECK_TRUE(logic.wait_for_call("listening:7:", 3000));
  const int port = logic.listening_port;
  CHECK_TRUE(port > 0);

  int client_port = 0;
  const int client = udp_bind_any(client_port);
  CHECK_TRUE(client >= 0);
  CHECK_TRUE(udp_send_to(client, port, "abc"));
  CHECK_TRUE(logic.wait_for_call("datagram:7:abc", 3000));
  CHECK_EQ(udp_recv(client, 2000), std::string("xyz"));
  runner.close();
  ::close(client);
}

HICAR7_TEST(io_open_udp_connected_and_submit) {
  int server_port = 0;
  const int server = udp_bind_any(server_port);
  CHECK_TRUE(server >= 0);

  FakeLogic logic;
  OpenUdpAction open;
  open.id = 8;
  open.channel = SessionChannel::KEEPALIVE;
  open.local_host = "127.0.0.1";
  open.remote_host = "127.0.0.1";
  open.remote_port = server_port;
  logic.start_outputs = {open};

  SocketRunner runner(logic, [](const SessionEvent&) {}, test_options());
  runner.start();
  // submit 在协议线程上执行：借它发一个数据报（OpenUdp 没有 on_listening）
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  runner.submit([](std::int64_t now) -> SessionOutputs {
    (void)now;
    SendDatagramAction send;
    send.id = 8;
    send.bytes = {'k', 'a'};
    return {send};
  });
  int runner_port = 0;
  CHECK_EQ(udp_recv_from(server, runner_port, 3000), std::string("ka"));
  CHECK_TRUE(runner_port > 0);

  // 服务端回发到刚学到的来源端口 → runner 的 connected socket 收到 → on_datagram
  CHECK_TRUE(udp_send_to(server, runner_port, "pong"));
  CHECK_TRUE(logic.wait_for_call("datagram:8:pong", 3000));

  runner.close();
  ::close(server);
}

// ───────────────────────────────────────────────────────── 定时 / 停止

HICAR7_TEST(io_tick_is_delivered_and_ends) {
  FakeLogic logic;
  logic.tick_at = now_ms() + 50;
  logic.tick_fn = [&logic]() -> SessionOutputs {
    if (logic.ticks >= 3) {
      logic.finish();
      return {ended_event()};
    }
    logic.tick_at = now_ms() + 50;
    return {};
  };

  SocketRunner runner(logic,
                      [](const SessionEvent&) {}, test_options());
  runner.start();
  CHECK_TRUE(runner.await_termination(4000));
  CHECK_TRUE(logic.ticks >= 3);
  CHECK_TRUE(runner.is_terminated());
  CHECK_EQ(runner.failure_message(), std::string());
}

HICAR7_TEST(io_stop_finishes_session) {
  FakeLogic logic;
  logic.stop_fn = [&logic]() -> SessionOutputs {
    logic.finish();
    return {ended_event()};
  };
  std::atomic<bool> got_ended{false};
  SocketRunner runner(
      logic,
      [&got_ended](const SessionEvent& event) {
        if (event.kind == SessionEventKind::ENDED) got_ended.store(true);
      },
      test_options());
  runner.start();
  CHECK_TRUE(logic.wait_for_call("start", 2000));
  runner.stop();
  CHECK_TRUE(runner.await_termination(4000));
  CHECK_TRUE(got_ended.load());
}

HICAR7_TEST(io_close_force_after_grace) {
  // 协议线程不理会 stop：close() 必须在 grace 之后强关并返回
  FakeLogic logic;
  logic.stop_fn = []() -> SessionOutputs { return {}; }; // 不结束会话
  SocketRunner::Options options = test_options();
  options.stop_grace_ms = 300;
  SocketRunner runner(logic, [](const SessionEvent&) {}, options);
  runner.start();
  CHECK_TRUE(logic.wait_for_call("start", 2000));
  const std::int64_t begin = now_ms();
  runner.close();
  const std::int64_t elapsed = now_ms() - begin;
  CHECK_TRUE(elapsed >= 300);
  CHECK_TRUE(elapsed < 3000);
  CHECK_TRUE(runner.is_terminated());
}

// ─────────────────────────────────────────────────────────── 背压

HICAR7_TEST(io_backpressure_stops_reading_with_one_buffer) {
  FakeLogic logic;
  ListenAction listen;
  listen.id = 1;
  listen.channel = SessionChannel::VIDEO;
  listen.host = "127.0.0.1";
  listen.accept_id = 2;
  logic.start_outputs = {listen};

  std::mutex gate_mutex;
  std::condition_variable gate_cv;
  bool released = false;
  std::atomic<std::size_t> total{0};

  logic.data_fn = [&](int, const std::uint8_t* data, std::size_t length) -> SessionOutputs {
    total.fetch_add(length);
    // 第一次调用卡住协议线程（模拟"处理落后"）
    std::unique_lock<std::mutex> guard(gate_mutex);
    gate_cv.wait(guard, [&] { return released; });
    (void)data;
    return {};
  };

  SocketRunner::Options options = test_options();
  options.read_buffer_bytes = 4096;
  options.buffers_per_connection = 1; // 只有一块：读线程必须等协议线程还回来
  SocketRunner runner(logic, [](const SessionEvent&) {}, options);
  runner.start();
  CHECK_TRUE(logic.wait_for_call("listening:1:", 3000));
  const int client = tcp_connect_loopback(logic.listening_port);
  CHECK_TRUE(client >= 0);
  set_sndbuf(client, 16 * 1024);
  CHECK_TRUE(logic.wait_for_call("accepted:2:", 3000));

  // 客户端在后台灌 4 MiB：协议线程卡住 → 读线程停下 → TCP 流控让 send 阻塞
  std::atomic<bool> send_done{false};
  std::thread sender([&] {
    std::vector<char> chunk(64 * 1024, 'x');
    std::size_t sent = 0;
    const std::size_t target = 4 * 1024 * 1024;
    while (sent < target) {
      const std::size_t n = std::min(chunk.size(), target - sent);
      const ssize_t rc = ::send(client, chunk.data(), n, 0);
      if (rc <= 0) break;
      sent += static_cast<std::size_t>(rc);
    }
    send_done.store(true);
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(600));
  CHECK_TRUE(!send_done.load()); // 被背压卡住（发送缓冲 + 接收缓冲写满）
  CHECK_EQ(logic.count("data:2:"), 1); // 只有一次回调在飞行中
  {
    std::lock_guard<std::mutex> guard(gate_mutex);
    released = true;
  }
  gate_cv.notify_all();
  for (int i = 0; i < 100 && !send_done.load(); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  CHECK_TRUE(send_done.load());
  CHECK_TRUE(total.load() > 0);
  runner.close();
  if (sender.joinable()) sender.join();
  ::close(client);
}
