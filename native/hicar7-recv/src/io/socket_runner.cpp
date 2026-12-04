// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/session/SocketRunner.kt。
#include "io/socket_runner.h"

#include "common/error.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace hicar7::io {
namespace {

using session::SessionChannel;
using session::SessionEvent;
using session::SessionOutput;
using session::SessionOutputs;

// 没有定时任务时协议线程最长等多久再看一眼。
constexpr int kIdleWaitMillis = 1000;
// 读线程等空闲缓冲时，每隔多久检查一次资源是否已关闭。
constexpr int kPoolWaitMillis = 200;
// 一个监听上被关掉的多余连接，最多记几条日志。
constexpr int kMaxRejectLogs = 3;

std::int64_t now_millis() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

std::string errno_text(int err) {
  char buf[128];
  buf[0] = '\0';
#if defined(__GLIBC__) && (defined(_GNU_SOURCE) || !defined(__APPLE__))
  const char* msg = strerror_r(err, buf, sizeof(buf));
  return std::string(msg ? msg : "未知错误");
#else
  if (strerror_r(err, buf, sizeof(buf)) == 0) return std::string(buf);
  return std::string("未知错误");
#endif
}

// 线程名（Linux）：日志里一眼看出是哪个通道。
void set_thread_name(const std::string& name) {
#if defined(__linux__)
  std::string short_name = name.substr(0, 15);
  pthread_setname_np(pthread_self(), short_name.c_str());
#else
  (void)name;
#endif
}

std::string channel_thread_part(SessionChannel channel) {
  std::string label = session::channel_label(channel);
  for (char& c : label) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return label;
}

// host:port → sockaddr_in（host 为空且 passive 时用 INADDR_ANY）。
bool resolve(const std::string& host, int port, int socktype, bool passive, sockaddr_in& out) {
  addrinfo hints{};
  hints.ai_family = AF_INET;
  hints.ai_socktype = socktype;
  hints.ai_flags = passive ? AI_PASSIVE : 0;
  addrinfo* result = nullptr;
  const std::string port_text = std::to_string(port);
  const int rc = ::getaddrinfo(host.empty() ? nullptr : host.c_str(), port_text.c_str(), &hints, &result);
  if (rc != 0 || result == nullptr) return false;
  std::memcpy(&out, result->ai_addr, sizeof(sockaddr_in));
  ::freeaddrinfo(result);
  return true;
}

std::string host_text(const sockaddr_in& addr) {
  char buf[INET_ADDRSTRLEN] = {0};
  if (::inet_ntop(AF_INET, &addr.sin_addr, buf, sizeof(buf)) == nullptr) return std::string();
  return std::string(buf);
}

std::string describe(const std::string& what, int err) { return what + "：" + errno_text(err); }

} // namespace

// ─────────────────────────────────────────────────────────────── 缓冲池

namespace {

struct ReadBuffer {
  std::vector<std::uint8_t> bytes;
};

// 一条连接（或 UDP socket）的读缓冲：固定几块轮流用；处理落后时 take 会一直等，
// 读线程因此停下来，靠 TCP 流控，内存有上限。
class BufferPool {
public:
  BufferPool(int count, std::size_t size) {
    for (int i = 0; i < count; ++i) {
      auto buffer = std::make_shared<ReadBuffer>();
      buffer->bytes.resize(size);
      free_.push_back(std::move(buffer));
    }
  }

  // 等一块空闲缓冲；资源已关闭时返回 nullptr。
  std::shared_ptr<ReadBuffer> take(const std::atomic<bool>& closed) {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!closed.load()) {
      if (!free_.empty()) {
        auto buffer = free_.front();
        free_.pop_front();
        return buffer;
      }
      cv_.wait_for(lock, std::chrono::milliseconds(kPoolWaitMillis));
    }
    return nullptr;
  }

  void give(std::shared_ptr<ReadBuffer> buffer) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      free_.push_back(std::move(buffer));
    }
    cv_.notify_one();
  }

private:
  std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<std::shared_ptr<ReadBuffer>> free_;
};

} // namespace

// ─────────────────────────────────────────────────────────────── 实现

struct SocketRunner::Impl {
  session::SessionLogic& session;
  std::function<void(const SessionEvent&)> events;
  Options options;

  Impl(session::SessionLogic& s, std::function<void(const SessionEvent&)> e, Options o)
      : session(s), events(std::move(e)), options(std::move(o)) {}

  // ── 资源
  struct Resource {
    explicit Resource(int resource_id) : id(resource_id) {}
    virtual ~Resource() = default;
    int id;
    // 先置位再关 socket：读线程据此知道异常是本机关闭造成的，不再上报。
    std::atomic<bool> closed{false};
    void close() {
      bool expected = false;
      if (closed.compare_exchange_strong(expected, true)) close_socket();
    }

  protected:
    virtual void close_socket() = 0;
  };

  struct ListenerResource : Resource {
    ListenerResource(int resource_id, int socket_fd) : Resource(resource_id), fd(socket_fd) {}

  protected:
    void close_socket() override {
      if (fd >= 0) {
        // shutdown 是让**阻塞在 accept 里的线程**醒来的可靠办法：只 close 在 Linux 上不保证唤醒。
        ::shutdown(fd, SHUT_RDWR);
        ::close(fd);
      }
    }

  public:
    int fd;
  };

  struct ConnectionResource : Resource {
    ConnectionResource(int resource_id, int socket_fd, std::shared_ptr<BufferPool> buffer_pool)
        : Resource(resource_id), fd(socket_fd), pool(std::move(buffer_pool)) {}

  protected:
    void close_socket() override {
      if (fd >= 0) {
        ::shutdown(fd, SHUT_RDWR);
        ::close(fd);
      }
    }

  public:
    int fd;
    std::shared_ptr<BufferPool> pool;
  };

  struct UdpResource : Resource {
    UdpResource(int resource_id, int socket_fd, bool is_connected,
                std::shared_ptr<BufferPool> buffer_pool)
        : Resource(resource_id), fd(socket_fd), connected(is_connected), pool(std::move(buffer_pool)) {}

  protected:
    void close_socket() override {
      if (fd >= 0) {
        ::shutdown(fd, SHUT_RDWR);
        ::close(fd);
      }
    }

  public:
    int fd;
    bool connected = false;
    bool has_peer = false;
    sockaddr_in last_peer{};
    std::shared_ptr<BufferPool> pool;
  };

  // ── 交给协议线程的输入
  struct Input {
    enum class Kind { ACCEPTED, CONNECTED, DATA, DATAGRAM, CLOSED, FAILED, TASK, STOP } kind =
        Kind::STOP;
    int id = 0;
    std::string text; // 远端 IP / 错误说明
    std::shared_ptr<ReadBuffer> buffer;
    std::size_t length = 0;
    std::shared_ptr<BufferPool> pool;
    std::function<SessionOutputs(std::int64_t)> task;
  };

  // ── 状态
  // 线程登记项：done 在线程体结束时置位，join_threads 靠它做 Kotlin 那样的"限时 join"。
  struct ThreadEntry {
    std::thread thread;
    std::string name;
    std::shared_ptr<std::atomic<bool>> done;
  };

  std::mutex lock;                                 // 资源表与线程表
  std::unordered_map<int, std::shared_ptr<Resource>> resources;
  // Close(id) 之后该 id 的结果一律丢弃：契约写明"数据和错误都不用再交回"。
  // 这里必须记下来，因为 I/O 线程可能在 Close 被处理之前就把 on_data 排进队列了
  // （曾经让 io_close_action_stops_data_and_errors 偶发失败）。
  std::unordered_set<int> closed_ids;
  std::vector<ThreadEntry> threads;
  bool closing_all = false;
  bool started = false;

  std::mutex queue_mutex;
  std::condition_variable queue_cv;
  std::deque<Input> queue;

  // 同步动作的结果（监听开好、写失败等），只在协议线程上用。
  std::deque<std::function<SessionOutputs(std::int64_t)>> immediate;

  std::atomic<bool> abandoned{false};
  std::atomic<bool> terminated{false};
  std::mutex term_mutex;
  std::condition_variable term_cv;
  std::string failure;
  std::thread loop_thread;

  void log(const std::string& text) {
    if (options.log) options.log(text);
  }

  // ── 队列
  void post(Input input) {
    {
      std::lock_guard<std::mutex> guard(queue_mutex);
      queue.push_back(std::move(input));
    }
    queue_cv.notify_one();
  }

  std::optional<Input> poll_input(int wait_ms) {
    std::unique_lock<std::mutex> guard(queue_mutex);
    if (queue.empty()) {
      queue_cv.wait_for(guard, std::chrono::milliseconds(wait_ms),
                        [this] { return !queue.empty() || abandoned.load(); });
    }
    if (queue.empty()) return std::nullopt;
    Input input = std::move(queue.front());
    queue.pop_front();
    return input;
  }

  // ── 生命周期
  void start() {
    {
      std::lock_guard<std::mutex> guard(lock);
      if (started) throw common::RangeError("start 只能调用一次");
      started = true;
    }
    loop_thread = std::thread([this] { run_loop(); });
  }

  void stop() { post(Input{}); }

  void submit(std::function<SessionOutputs(std::int64_t)> task) {
    Input input;
    input.kind = Input::Kind::TASK;
    input.task = std::move(task);
    post(std::move(input));
  }

  bool await_termination(int timeout_ms) {
    std::unique_lock<std::mutex> guard(term_mutex);
    return term_cv.wait_for(guard, std::chrono::milliseconds(timeout_ms),
                            [this] { return terminated.load(); });
  }

  void close() {
    bool was_started = false;
    {
      std::lock_guard<std::mutex> guard(lock);
      was_started = started;
      if (!started) {
        started = true;
        terminated.store(true);
      }
    }
    if (!was_started) {
      term_cv.notify_all();
      return;
    }
    stop();
    if (std::this_thread::get_id() == loop_thread.get_id()) return;
    if (await_termination(options.stop_grace_ms)) return;
    log("会话没有按时结束，强制关闭全部连接");
    abandoned.store(true);
    std::vector<std::shared_ptr<Resource>> all;
    {
      std::lock_guard<std::mutex> guard(lock);
      for (const auto& kv : resources) all.push_back(kv.second);
    }
    for (const auto& resource : all) resource->close();
    post(Input{});
    if (!await_termination(options.stop_grace_ms)) log("强制关闭后协议线程仍未结束");
  }

  ~Impl() {
    close();
    if (loop_thread.joinable()) loop_thread.join();
  }

  // ── 协议线程
  void run_loop() {
    set_thread_name(options.thread_name);
    try {
      execute(session.start(now_millis()));
      drain_immediate();
      while (!session.is_ended() && !abandoned.load()) {
        auto input = poll_input(wait_millis());
        if (abandoned.load()) break;
        if (input) dispatch(*input);
        drain_immediate();
        if (!session.is_ended()) {
          const auto due = session.next_tick_at_millis();
          if (due) {
            const std::int64_t now = now_millis();
            if (now >= *due) {
              execute(session.on_tick(now));
              drain_immediate();
            }
          }
        }
      }
    } catch (const std::exception& e) {
      failure = describe("协议线程意外结束", 0) + e.what();
      log(failure);
    } catch (...) {
      failure = "协议线程意外结束：未知异常";
      log(failure);
    }
    close_everything();
    join_threads();
    {
      std::lock_guard<std::mutex> guard(term_mutex);
      terminated.store(true);
    }
    term_cv.notify_all();
  }

  int wait_millis() const {
    const auto due = session.next_tick_at_millis();
    if (!due) return kIdleWaitMillis;
    std::int64_t left = *due - now_millis();
    if (left < 0) left = 0;
    if (left > kIdleWaitMillis) left = kIdleWaitMillis;
    return static_cast<int>(left);
  }

  void dispatch(Input& input) {
    // 已 Close 的 id：连排队在前的 on_data/on_closed/on_io_error 都不再交回（缓冲要还回池子）。
    if (input.kind != Input::Kind::TASK && input.kind != Input::Kind::STOP &&
        closed_ids.find(input.id) != closed_ids.end()) {
      if ((input.kind == Input::Kind::DATA || input.kind == Input::Kind::DATAGRAM) && input.pool &&
          input.buffer) {
        input.pool->give(input.buffer);
      }
      return;
    }
    switch (input.kind) {
    case Input::Kind::ACCEPTED:
      execute(session.on_accepted(input.id, input.text, now_millis()));
      break;
    case Input::Kind::CONNECTED:
      execute(session.on_connected(input.id, now_millis()));
      break;
    case Input::Kind::DATA: {
      SessionOutputs outputs;
      try {
        outputs = session.on_data(input.id, input.buffer->bytes.data(), 0, input.length, now_millis());
      } catch (...) {
        input.pool->give(input.buffer);
        throw;
      }
      input.pool->give(input.buffer);
      execute(outputs);
      break;
    }
    case Input::Kind::DATAGRAM: {
      SessionOutputs outputs;
      try {
        outputs =
            session.on_datagram(input.id, input.buffer->bytes.data(), 0, input.length, now_millis());
      } catch (...) {
        input.pool->give(input.buffer);
        throw;
      }
      input.pool->give(input.buffer);
      execute(outputs);
      break;
    }
    case Input::Kind::CLOSED:
      execute(session.on_closed(input.id, now_millis()));
      break;
    case Input::Kind::FAILED:
      execute(session.on_io_error(input.id, input.text, now_millis()));
      break;
    case Input::Kind::TASK:
      execute(input.task(now_millis()));
      break;
    case Input::Kind::STOP:
      execute(session.stop(now_millis()));
      break;
    }
  }

  // 同步结果在下一批动作之后、下一个外部输入之前交回。
  void drain_immediate() {
    while (!immediate.empty() && !session.is_ended() && !abandoned.load()) {
      auto fn = immediate.front();
      immediate.pop_front();
      execute(fn(now_millis()));
    }
    immediate.clear();
  }

  void execute(const SessionOutputs& outputs) {
    for (const SessionOutput& output : outputs) {
      if (std::holds_alternative<SessionEvent>(output)) {
        deliver(std::get<SessionEvent>(output));
        continue;
      }
      const session::SessionAction& action = std::get<session::SessionAction>(output);
      std::visit(
          [this](const auto& concrete) {
            using T = std::decay_t<decltype(concrete)>;
            if constexpr (std::is_same_v<T, session::ListenAction>) {
              listen(concrete);
            } else if constexpr (std::is_same_v<T, session::ConnectAction>) {
              connect(concrete);
            } else if constexpr (std::is_same_v<T, session::WriteAction>) {
              write(concrete);
            } else if constexpr (std::is_same_v<T, session::CloseAction>) {
              closed_ids.insert(concrete.id);
              close_resource(concrete.id);
            } else if constexpr (std::is_same_v<T, session::OpenUdpAction>) {
              open_udp(concrete);
            } else if constexpr (std::is_same_v<T, session::BindUdpAction>) {
              bind_udp(concrete);
            } else if constexpr (std::is_same_v<T, session::SendDatagramAction>) {
              send_datagram(concrete);
            }
          },
          action);
    }
  }

  void deliver(const SessionEvent& event) {
    try {
      if (events) events(event);
    } catch (const std::exception& e) {
      log(std::string("事件回调抛出异常（") + e.what() + "），已忽略");
    } catch (...) {
      log("事件回调抛出异常（未知），已忽略");
    }
  }

  // ── 动作
  void listen(const session::ListenAction& action) {
    sockaddr_in addr{};
    if (!resolve(action.host, action.port, SOCK_STREAM, true, addr)) {
      immediate.push_back([this, action](std::int64_t now) {
        return session.on_io_error(action.id,
                                   "在 " + action.host + ":" + std::to_string(action.port) +
                                       " 开监听失败：地址不合法",
                                   now);
      });
      return;
    }
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
      const int err = errno;
      immediate.push_back([this, action, err](std::int64_t now) {
        return session.on_io_error(action.id,
                                   describe("在 " + action.host + ":" + std::to_string(action.port) +
                                                " 开监听失败",
                                            err),
                                   now);
      });
      return;
    }
    int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(fd, options.listen_backlog) != 0) {
      const int err = errno;
      ::close(fd);
      immediate.push_back([this, action, err](std::int64_t now) {
        return session.on_io_error(action.id,
                                   describe("在 " + action.host + ":" + std::to_string(action.port) +
                                                " 开监听失败",
                                            err),
                                   now);
      });
      return;
    }
    sockaddr_in bound{};
    socklen_t bound_len = sizeof(bound);
    int actual_port = action.port;
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&bound), &bound_len) == 0) {
      actual_port = ntohs(bound.sin_port);
    }
    auto listener = std::make_shared<ListenerResource>(action.id, fd);
    if (!register_resource(listener)) {
      ::close(fd);
      return;
    }
    spawn(thread_name_for(action.channel, action.id),
          [this, listener, action] { accept_loop(listener, action); });
    const int port = actual_port;
    immediate.push_back([this, id = action.id, port](std::int64_t now) {
      return session.on_listening(id, port, now);
    });
  }

  void connect(const session::ConnectAction& action) {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
      const int err = errno;
      immediate.push_back([this, action, err](std::int64_t now) {
        return session.on_io_error(action.id,
                                   describe("连接 " + action.host + ":" +
                                                std::to_string(action.port) + " 失败",
                                            err),
                                   now);
      });
      return;
    }
    auto connection = std::make_shared<ConnectionResource>(
        action.id, fd, std::make_shared<BufferPool>(options.buffers_per_connection,
                                                    options.read_buffer_bytes));
    if (!register_resource(connection)) {
      ::close(fd);
      return;
    }
    spawn(thread_name_for(action.channel, action.id), [this, connection, action] {
      if (!connect_with_timeout(connection->fd, action.host, action.port)) {
        if (!connection->closed.load()) {
          const int err = errno;
          post(failed(connection->id,
                      describe("连接 " + action.host + ":" + std::to_string(action.port) + " 失败", err)));
        }
        return;
      }
      Input input;
      input.kind = Input::Kind::CONNECTED;
      input.id = connection->id;
      post(std::move(input));
      read_loop(connection);
    });
  }

  void write(const session::WriteAction& action) {
    auto connection = lookup_connection(action.id);
    if (!connection) return;
    std::size_t sent = 0;
    while (sent < action.bytes.size()) {
      // MSG_NOSIGNAL：对端已关时不要用 SIGPIPE 打死整个进程。
      const ssize_t n = ::send(connection->fd, action.bytes.data() + sent, action.bytes.size() - sent,
                               MSG_NOSIGNAL);
      if (n <= 0) {
        if (!connection->closed.load()) {
          const int err = errno;
          const std::size_t size = action.bytes.size();
          immediate.push_back([this, id = action.id, size, err](std::int64_t now) {
            return session.on_io_error(
                id, describe("写 " + std::to_string(size) + " 字节失败", err), now);
          });
        }
        return;
      }
      sent += static_cast<std::size_t>(n);
    }
  }

  void open_udp(const session::OpenUdpAction& action) {
    sockaddr_in local{};
    sockaddr_in remote{};
    const bool ok = resolve(action.local_host, 0, SOCK_DGRAM, true, local) &&
                    resolve(action.remote_host, action.remote_port, SOCK_DGRAM, false, remote);
    int fd = ok ? ::socket(AF_INET, SOCK_DGRAM, 0) : -1;
    if (fd >= 0 &&
        (::bind(fd, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0 ||
         ::connect(fd, reinterpret_cast<sockaddr*>(&remote), sizeof(remote)) != 0)) {
      const int err = errno;
      ::close(fd);
      fd = -1;
      immediate.push_back([this, action, err](std::int64_t now) {
        return session.on_io_error(action.id,
                                   describe("开 UDP（" + action.local_host + " → " +
                                                action.remote_host + ":" +
                                                std::to_string(action.remote_port) + "）失败",
                                            err),
                                   now);
      });
      return;
    }
    if (fd < 0) {
      immediate.push_back([this, action](std::int64_t now) {
        return session.on_io_error(action.id,
                                   "开 UDP（" + action.local_host + " → " + action.remote_host +
                                       "）失败：地址不合法",
                                   now);
      });
      return;
    }
    auto udp = std::make_shared<UdpResource>(
        action.id, fd, true,
        std::make_shared<BufferPool>(options.buffers_per_connection, options.read_buffer_bytes));
    if (!register_resource(udp)) {
      ::close(fd);
      return;
    }
    spawn(thread_name_for(action.channel, action.id), [this, udp] { udp_loop(udp); });
  }

  void bind_udp(const session::BindUdpAction& action) {
    sockaddr_in local{};
    if (!resolve(action.local_host, action.local_port, SOCK_DGRAM, true, local)) {
      immediate.push_back([this, action](std::int64_t now) {
        return session.on_io_error(action.id,
                                   "绑 UDP（" + action.local_host + ":" +
                                       std::to_string(action.local_port) + "）失败：地址不合法",
                                   now);
      });
      return;
    }
    const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0 || ::bind(fd, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0) {
      const int err = errno;
      if (fd >= 0) ::close(fd);
      immediate.push_back([this, action, err](std::int64_t now) {
        return session.on_io_error(action.id,
                                   describe("绑 UDP（" + action.local_host + ":" +
                                                std::to_string(action.local_port) + "）失败",
                                            err),
                                   now);
      });
      return;
    }
    sockaddr_in bound{};
    socklen_t bound_len = sizeof(bound);
    int actual_port = action.local_port;
    if (::getsockname(fd, reinterpret_cast<sockaddr*>(&bound), &bound_len) == 0) {
      actual_port = ntohs(bound.sin_port);
    }
    auto udp = std::make_shared<UdpResource>(
        action.id, fd, false,
        std::make_shared<BufferPool>(options.buffers_per_connection, options.read_buffer_bytes));
    if (!register_resource(udp)) {
      ::close(fd);
      return;
    }
    spawn(thread_name_for(action.channel, action.id), [this, udp] { udp_loop(udp); });
    const int port = actual_port;
    immediate.push_back([this, id = action.id, port](std::int64_t now) {
      return session.on_listening(id, port, now);
    });
  }

  void send_datagram(const session::SendDatagramAction& action) {
    auto udp = lookup_udp(action.id);
    if (!udp) return;
    ssize_t n = -1;
    if (udp->connected) {
      n = ::send(udp->fd, action.bytes.data(), action.bytes.size(), MSG_NOSIGNAL);
    } else {
      bool has_peer = false;
      sockaddr_in peer{};
      {
        std::lock_guard<std::mutex> guard(lock);
        has_peer = udp->has_peer;
        peer = udp->last_peer;
      }
      if (!has_peer) {
        // 与上游的差异（见 docs/io-runner.md）：上游未 connect 的 socket 直接 send 会抛异常；
        // 这里明确交一条错误，调用方能看懂发生了什么。
        immediate.push_back([this, id = action.id](std::int64_t now) {
          return session.on_io_error(id, "发 UDP 数据报失败：socket 未 connect 且还没收到过对端数据报",
                                     now);
        });
        return;
      }
      n = ::sendto(udp->fd, action.bytes.data(), action.bytes.size(), MSG_NOSIGNAL,
                   reinterpret_cast<sockaddr*>(&peer), sizeof(peer));
    }
    if (n < 0 && !udp->closed.load()) {
      const int err = errno;
      immediate.push_back([this, id = action.id, err](std::int64_t now) {
        return session.on_io_error(id, describe("发 UDP 数据报失败", err), now);
      });
    }
  }

  void close_resource(int id) {
    std::shared_ptr<Resource> resource;
    {
      std::lock_guard<std::mutex> guard(lock);
      auto it = resources.find(id);
      if (it == resources.end()) return;
      resource = it->second;
      resources.erase(it);
    }
    resource->close();
  }

  // 协议线程退出前：把还没关的资源按创建的反序关掉，之后不再接受新资源。
  void close_everything() {
    std::vector<std::shared_ptr<Resource>> remaining;
    {
      std::lock_guard<std::mutex> guard(lock);
      closing_all = true;
      for (const auto& kv : resources) remaining.push_back(kv.second);
      resources.clear();
    }
    for (auto it = remaining.rbegin(); it != remaining.rend(); ++it) (*it)->close();
  }
  // 与上游 Thread.join(timeout) 等价：等"线程体结束"标志，结束后真正 join；超时才放弃并记日志。
  // （只检查 joinable() 是不够的：已结束但未 join 的线程仍然 joinable，必须真的回收它。）
  void join_threads() {
    std::vector<ThreadEntry> all;
    {
      std::lock_guard<std::mutex> guard(lock);
      all.swap(threads);
    }
    const std::int64_t deadline = now_millis() + options.stop_grace_ms;
    for (auto& entry : all) {
      while (!entry.done->load()) {
        if (now_millis() >= deadline) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      if (entry.done->load()) {
        if (entry.thread.joinable()) entry.thread.join();
        continue;
      }
      log("I/O 线程 " + entry.name + " 没能按时退出，已放弃等待");
      if (entry.thread.joinable()) entry.thread.detach();
    }
  }

  // ── 读线程
  // 先 poll 再 accept：让线程每 200 ms 有机会看到 closed（只靠 close/shutdown 在 Linux 上
  // 不保证唤醒阻塞在 accept 里的线程），会话收尾才能及时退出。
  bool wait_acceptable(const std::shared_ptr<ListenerResource>& listener) {
    while (!listener->closed.load()) {
      pollfd pfd{};
      pfd.fd = listener->fd;
      pfd.events = POLLIN;
      const int rc = ::poll(&pfd, 1, kPoolWaitMillis);
      // rc>0 可能是可读（POLLIN），也可能是 fd 已被关闭（POLLNVAL）——两种都交给 accept 去判定。
      if (rc > 0) return true;
      if (rc < 0 && errno != EINTR) return false;
    }
    return false;
  }

  void accept_loop(std::shared_ptr<ListenerResource> listener, session::ListenAction action) {
    set_thread_name(options.thread_name + "-" + channel_thread_part(action.channel) + "-" +
                    std::to_string(action.id));
    int accepted_fd = -1;
    sockaddr_in peer{};
    while (true) {
      if (!wait_acceptable(listener)) {
        if (!listener->closed.load()) {
          const int err = errno;
          post(failed(action.id, describe(std::string(session::channel_label(action.channel)) + "监听出错", err)));
        }
        return;
      }
      sockaddr_in candidate{};
      socklen_t candidate_len = sizeof(candidate);
      const int fd = ::accept(listener->fd, reinterpret_cast<sockaddr*>(&candidate), &candidate_len);
      if (fd < 0) {
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
        if (!listener->closed.load()) {
          const int err = errno;
          post(failed(action.id, describe(std::string(session::channel_label(action.channel)) + "监听出错", err)));
        }
        return;
      }
      std::string local_host;
      sockaddr_in local{};
      socklen_t local_len = sizeof(local);
      if (::getsockname(fd, reinterpret_cast<sockaddr*>(&local), &local_len) == 0) {
        local_host = host_text(local);
      }
      if (!action.require_local_host || local_host == *action.require_local_host) {
        accepted_fd = fd;
        peer = candidate;
        break;
      }
      log(std::string(session::channel_label(action.channel)) + "：本端地址不是 " +
          *action.require_local_host + " 的连接（经 " + local_host + "），已关闭");
      ::close(fd);
    }
    auto connection = std::make_shared<ConnectionResource>(
        action.accept_id, accepted_fd,
        std::make_shared<BufferPool>(options.buffers_per_connection, options.read_buffer_bytes));
    if (!register_resource(connection)) {
      ::close(accepted_fd);
      return;
    }
    reject_extra_connections(listener, action);
    Input input;
    input.kind = Input::Kind::ACCEPTED;
    input.id = action.accept_id;
    input.text = host_text(peer);
    post(std::move(input));
    read_loop(connection);
  }

  // 这个监听已经接受过一条连接：另起线程，之后再连进来的接受后立刻关掉（前 kMaxRejectLogs 条记日志）。
  void reject_extra_connections(std::shared_ptr<ListenerResource> listener,
                                const session::ListenAction& action) {
    {
      std::lock_guard<std::mutex> guard(lock);
      if (closing_all) return;
    }
    spawn(options.thread_name + "-extras-" + std::to_string(action.id), [this, listener, action] {
      int rejected = 0;
      while (true) {
        if (!wait_acceptable(listener)) {
          if (!listener->closed.load()) {
            log(std::string(session::channel_label(action.channel)) + "：等多余连接时出错，不再理会");
          }
          return;
        }
        sockaddr_in extra{};
        socklen_t extra_len = sizeof(extra);
        const int fd = ::accept(listener->fd, reinterpret_cast<sockaddr*>(&extra), &extra_len);
        if (fd < 0) {
          if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
          if (!listener->closed.load()) {
            log(std::string(session::channel_label(action.channel)) + "：等多余连接时出错，不再理会");
          }
          return;
        }
        ::close(fd);
        ++rejected;
        if (rejected <= kMaxRejectLogs) {
          log(std::string(session::channel_label(action.channel)) +
              "：这个监听已经接受过一条连接，又连进来一条（来自 " + host_text(extra) + "），已关闭" +
              (rejected == kMaxRejectLogs ? "；之后的不再记" : ""));
        }
      }
    });
  }

  void read_loop(std::shared_ptr<ConnectionResource> connection) {
    while (true) {
      auto buffer = connection->pool->take(connection->closed);
      if (!buffer) return;
      const ssize_t n = ::recv(connection->fd, buffer->bytes.data(), buffer->bytes.size(), 0);
      if (n < 0) {
        connection->pool->give(buffer);
        if (!connection->closed.load()) {
          const int err = errno;
          post(failed(connection->id, describe("读失败", err)));
        }
        return;
      }
      if (n == 0) {
        connection->pool->give(buffer);
        if (!connection->closed.load()) {
          Input input;
          input.kind = Input::Kind::CLOSED;
          input.id = connection->id;
          post(std::move(input));
        }
        return;
      }
      Input input;
      input.kind = Input::Kind::DATA;
      input.id = connection->id;
      input.buffer = buffer;
      input.length = static_cast<std::size_t>(n);
      input.pool = connection->pool;
      post(std::move(input));
    }
  }

  void udp_loop(std::shared_ptr<UdpResource> udp) {
    while (true) {
      auto buffer = udp->pool->take(udp->closed);
      if (!buffer) return;
      sockaddr_in from{};
      socklen_t from_len = sizeof(from);
      const ssize_t n = ::recvfrom(udp->fd, buffer->bytes.data(), buffer->bytes.size(), 0,
                                   reinterpret_cast<sockaddr*>(&from), &from_len);
      if (n < 0) {
        udp->pool->give(buffer);
        if (!udp->closed.load()) {
          const int err = errno;
          post(failed(udp->id, describe("收 UDP 失败", err)));
        }
        return;
      }
      {
        std::lock_guard<std::mutex> guard(lock);
        udp->last_peer = from;
        udp->has_peer = true;
      }
      Input input;
      input.kind = Input::Kind::DATAGRAM;
      input.id = udp->id;
      input.buffer = buffer;
      input.length = static_cast<std::size_t>(n);
      input.pool = udp->pool;
      post(std::move(input));
    }
  }

  // ── 工具
  static Input failed(int id, const std::string& message) {
    Input input;
    input.kind = Input::Kind::FAILED;
    input.id = id;
    input.text = message;
    return input;
  }

  bool register_resource(const std::shared_ptr<Resource>& resource) {
    std::lock_guard<std::mutex> guard(lock);
    if (closing_all) return false;
    resources[resource->id] = resource;
    return true;
  }

  std::string thread_name_for(SessionChannel channel, int id) const {
    return options.thread_name + "-" + channel_thread_part(channel) + "-" + std::to_string(id);
  }

  // 起一个 I/O 线程并登记；线程体结束时置 done。协议线程已在收尾时直接 detach（不再登记）。
  void spawn(const std::string& name, std::function<void()> body) {
    auto done = std::make_shared<std::atomic<bool>>(false);
    std::thread thread([body, done] {
      body();
      done->store(true);
    });
    std::lock_guard<std::mutex> guard(lock);
    if (closing_all) {
      thread.detach();
      return;
    }
    threads.push_back(ThreadEntry{std::move(thread), name, done});
  }

  std::shared_ptr<ConnectionResource> lookup_connection(int id) {
    std::lock_guard<std::mutex> guard(lock);
    auto it = resources.find(id);
    if (it == resources.end()) return nullptr;
    return std::dynamic_pointer_cast<ConnectionResource>(it->second);
  }

  std::shared_ptr<UdpResource> lookup_udp(int id) {
    std::lock_guard<std::mutex> guard(lock);
    auto it = resources.find(id);
    if (it == resources.end()) return nullptr;
    return std::dynamic_pointer_cast<UdpResource>(it->second);
  }

  // 非阻塞 connect + poll 超时，成功后恢复阻塞模式（读线程依赖阻塞读）。
  bool connect_with_timeout(int fd, const std::string& host, int port) {
    sockaddr_in addr{};
    if (!resolve(host, port, SOCK_STREAM, false, addr)) {
      errno = EINVAL;
      return false;
    }
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
      if (errno != EINPROGRESS) return false;
      pollfd pfd{};
      pfd.fd = fd;
      pfd.events = POLLOUT;
      const int rc = ::poll(&pfd, 1, options.connect_timeout_ms);
      if (rc <= 0) {
        errno = (rc == 0) ? ETIMEDOUT : errno;
        return false;
      }
      int err = 0;
      socklen_t err_len = sizeof(err);
      if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &err_len) != 0 || err != 0) {
        errno = (err != 0) ? err : errno;
        return false;
      }
    }
    if (flags >= 0) ::fcntl(fd, F_SETFL, flags);
    return true;
  }
};

// ─────────────────────────────────────────────────────────────── 接口

SocketRunner::SocketRunner(session::SessionLogic& session,
                           std::function<void(const SessionEvent&)> events)
    : SocketRunner(session, std::move(events), Options{}) {}

SocketRunner::SocketRunner(session::SessionLogic& session,
                           std::function<void(const SessionEvent&)> events, Options options) {
  if (options.connect_timeout_ms <= 0) throw common::RangeError("connect_timeout_ms 必须为正");
  if (options.read_buffer_bytes < 1024) throw common::RangeError("read_buffer_bytes 至少 1024");
  if (options.buffers_per_connection < 1) throw common::RangeError("buffers_per_connection 至少 1");
  if (options.listen_backlog < 1) throw common::RangeError("listen_backlog 至少 1");
  if (options.stop_grace_ms <= 0) throw common::RangeError("stop_grace_ms 必须为正");
  impl_ = std::make_unique<Impl>(session, std::move(events), std::move(options));
}

SocketRunner::~SocketRunner() = default;

void SocketRunner::start() { impl_->start(); }
void SocketRunner::stop() { impl_->stop(); }
void SocketRunner::submit(std::function<SessionOutputs(std::int64_t)> task) {
  impl_->submit(std::move(task));
}
bool SocketRunner::await_termination(int timeout_ms) { return impl_->await_termination(timeout_ms); }
void SocketRunner::close() { impl_->close(); }
bool SocketRunner::is_terminated() const { return impl_->terminated.load(); }
std::string SocketRunner::failure_message() const { return impl_->failure; }

} // namespace hicar7::io
