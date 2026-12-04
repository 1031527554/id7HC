// SPDX-License-Identifier: GPL-3.0-only
#include "service/app_link.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

#include "common/error.h"

namespace hicar7::service {
namespace {

using common::JsonCodec;
using common::JsonValue;
using common::MalformedMessage;
using common::RangeError;

std::string errno_text(const char* what, const std::string& path) {
  return std::string(what) + "：" + path + "（" + std::strerror(errno) + "）";
}

// 监听 socket 建好，以及**每条 accept 出来的连接**都必须是非阻塞的：否则 recv/send 会
// 卡住协议线程（本项目踩过：accept 出来的 fd 默认是阻塞的，read_ops 里 recv 直接挂死）。
void set_nonblocking(int fd) { ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK); }

// 建立一个监听 socket：路径以 `tcp:` 开头时是 `tcp:<host>:<port>`（**开发/测试用**，让
// Windows 侧的 node 客户端能连进来跑跨语言互操作），否则是 unix socket 路径。
// 先删残留（unix 崩溃重启必须能起来），再 bind+listen。
int listen_unix(const std::string& path, int backlog, int mode) {
  if (path.rfind("tcp:", 0) == 0) {
    const std::string rest = path.substr(4);
    const std::size_t colon = rest.rfind(':');
    if (colon == std::string::npos) throw RangeError("tcp 监听要写成 tcp:<host>:<port>：" + path);
    const std::string host = rest.substr(0, colon);
    const long port = std::strtol(rest.substr(colon + 1).c_str(), nullptr, 10);
    if (port < 0 || port > 65535) throw RangeError("tcp 端口不合法：" + path);
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) throw RangeError(errno_text("创建 socket 失败", path));
    int reuse = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<std::uint16_t>(port));
    if (host.empty() || host == "0.0.0.0") {
      addr.sin_addr.s_addr = htonl(INADDR_ANY);
    } else if (::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) {
      ::close(fd);
      throw RangeError("tcp 监听地址不是 IPv4：" + path);
    }
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(fd, backlog) != 0) {
      const std::string message = errno_text("tcp 监听失败", path);
      ::close(fd);
      throw RangeError(message);
    }
    return fd;
  }

  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  if (path.size() >= sizeof(addr.sun_path)) throw RangeError("socket 路径过长：" + path);
  std::memcpy(addr.sun_path, path.c_str(), path.size());
  const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) throw RangeError(errno_text("创建 socket 失败", path));
  ::unlink(path.c_str());
  if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
    const std::string message = errno_text("bind 失败", path);
    ::close(fd);
    throw RangeError(message);
  }
  if (::listen(fd, backlog) != 0) {
    const std::string message = errno_text("listen 失败", path);
    ::close(fd);
    throw RangeError(message);
  }
  // **必须显式设权限**：socket 文件的初始权限来自进程 umask，而以 root 起的服务 umask 通常是 022
  // → 0755 → 只有 root 能 connect（连 unix socket 需要对 socket 文件有写权限）。应用是另一个 uid
  // （OAP app uid ~13000–13010），那样**永远连不上**。上游的做法是 `gid >= 0 ? 0660 : 0666`
  // （mgu-store/native/*/main.c），systemd 的 Socket 单元默认也是 0666。
  // 因此这里默认 0666，并允许在知道应用组之后用 --socket-mode 收紧成 0660。
  if (::chmod(path.c_str(), static_cast<mode_t>(mode)) != 0) {
    const std::string message = errno_text("设置 socket 权限失败（应用可能连不上）", path);
    ::close(fd);
    throw RangeError(message);
  }
  return fd;
}

bool is_tcp_path(const std::string& path) { return path.rfind("tcp:", 0) == 0; }

} // namespace

struct AppLink::Impl {
  struct Connection {
    int fd = -1;
    std::string in;        // 收到的半行
    std::vector<char> out; // 写不完的字节
    std::size_t out_sent = 0;
    bool writing = false;  // out 里是一条尚未写完的事件行
    bool connected = false;
  };

  Options options;
  OpHandler on_op;
  int control_fd = -1;
  int events_fd = -1;
  Connection control;
  Connection events;
  std::deque<std::string> queued;
  std::string error;

  std::uint64_t ops = 0;
  std::uint64_t malformed = 0;
  std::uint64_t sent = 0;
  std::uint64_t dropped = 0;
  std::uint64_t too_long = 0;

  ~Impl() { close_all(); }

  void log(const std::string& text) {
    if (options.log) options.log(text);
  }

  void close_connection(Connection& connection) {
    if (connection.fd >= 0) ::close(connection.fd);
    connection.fd = -1;
    connection.connected = false;
    connection.writing = false;
    connection.in.clear();
    connection.out.clear();
    connection.out_sent = 0;
  }

  void close_all() {
    close_connection(control);
    close_connection(events);
    if (control_fd >= 0) ::close(control_fd);
    if (events_fd >= 0) ::close(events_fd);
    control_fd = -1;
    events_fd = -1;
  }

  // 只收一条连接：多余的直接拒掉，避免两个应用抢同一份状态。
  void accept_into(int listen_fd, Connection& connection, const std::string& path) {
    const int fd = ::accept(listen_fd, nullptr, nullptr);
    if (fd < 0) {
      if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
        error = errno_text("accept 失败", path);
      }
      return;
    }
    if (connection.connected) {
      log("已有连接，拒掉新的：" + path);
      ::close(fd);
      return;
    }
    connection.fd = fd;
    connection.connected = true;
    connection.in.clear();
    set_nonblocking(fd); // accept 出来的 fd 默认阻塞：不设非阻塞，读线程会挂死
    log("应用已连接：" + path);
  }

  // 与 apps/hicar7_app/src/protocol.js 的 createDecoder 同语义：CR 去掉、空行忽略、坏 JSON 只计数。
  void read_ops() {
    char chunk[4096];
    for (;;) {
      const ssize_t n = ::recv(control.fd, chunk, sizeof(chunk), 0);
      if (n > 0) {
        control.in.append(chunk, static_cast<std::size_t>(n));
        std::size_t at;
        while ((at = control.in.find('\n')) != std::string::npos) {
          std::string line = control.in.substr(0, at);
          control.in.erase(0, at + 1);
          if (!line.empty() && line.back() == '\r') line.pop_back();
          if (line.empty()) continue;
          if (line.size() > options.max_line_bytes) {
            too_long += 1;
            log("control 单行超限，断开");
            close_connection(control);
            return;
          }
          try {
            const JsonValue value = JsonCodec::parse(line, "应用 op");
            ops += 1;
            if (on_op) on_op(value);
          } catch (const MalformedMessage&) {
            malformed += 1; // 协议错误不该打死服务
          }
        }
        if (control.in.size() > options.max_line_bytes) {
          too_long += 1;
          log("control 收不完一条超长行，断开");
          close_connection(control);
          return;
        }
        continue;
      }
      if (n == 0) {
        log("应用断开了 control");
        close_connection(control);
        return;
      }
      if (errno == EAGAIN || errno == EWOULDBLOCK) return;
      if (errno == EINTR) continue;
      error = "读 control 失败";
      close_connection(control);
      return;
    }
  }

  // 冲干净 events 的发送缓冲，再尽可能把队列里的事件搬进缓冲。
  void flush_events() {
    for (;;) {
      if (events.out_sent < events.out.size()) {
        const ssize_t n = ::send(events.fd, events.out.data() + events.out_sent,
                                 events.out.size() - events.out_sent, MSG_NOSIGNAL);
        if (n > 0) {
          events.out_sent += static_cast<std::size_t>(n);
          if (events.out_sent == events.out.size()) {
            events.out.clear();
            events.out_sent = 0;
            if (events.writing) {
              events.writing = false;
              sent += 1;
            }
          }
          continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return; // 对端慢，下次再冲
        if (n < 0 && errno == EINTR) continue;
        log("写 events 失败，断开");
        close_connection(events);
        return;
      }
      if (!events.connected || queued.empty()) return;
      std::string line = std::move(queued.front());
      queued.pop_front();
      events.out.assign(line.begin(), line.end());
      events.out_sent = 0;
      events.writing = true;
    }
  }

  // events 是"只写"方向：这里读不是为了拿数据，而是**发现对端断开**。
  // 不这么做的话，一个已经死掉的连接会一直占着 events，应用重连会被拒（实测踩到：
  // 端口探活的短连接 + 真客户端重连 → 真客户端再也收不到事件）。
  void drain_events() {
    char chunk[256];
    for (;;) {
      const ssize_t n = ::recv(events.fd, chunk, sizeof(chunk), 0);
      if (n > 0) continue; // 应用不该在 events 上发东西：收下丢掉
      if (n == 0) {
        log("应用断开了 events");
        close_connection(events);
        return;
      }
      if (errno == EAGAIN || errno == EWOULDBLOCK) return;
      if (errno == EINTR) continue;
      log("读 events 失败，断开");
      close_connection(events);
      return;
    }
  }

  void queue_event(const std::string& line) {
    if (queued.size() >= options.max_queued_events) {
      queued.pop_front();
      dropped += 1;
      log("events 队列已满，丢掉最旧的一条");
    }
    queued.push_back(line);
  }
};

AppLink::AppLink(Options options, OpHandler on_op) : impl_(new Impl()) {
  impl_->options = std::move(options);
  impl_->on_op = std::move(on_op);
}

AppLink::~AppLink() = default;

void AppLink::start() {
  if (impl_->control_fd >= 0 || impl_->events_fd >= 0) throw RangeError("AppLink 已经启动过了");
  impl_->control_fd = listen_unix(impl_->options.control_path, impl_->options.backlog, impl_->options.socket_mode);
  try {
    impl_->events_fd = listen_unix(impl_->options.events_path, impl_->options.backlog, impl_->options.socket_mode);
  } catch (...) {
    ::close(impl_->control_fd);
    impl_->control_fd = -1;
    if (!is_tcp_path(impl_->options.control_path)) ::unlink(impl_->options.control_path.c_str());
    throw;
  }
  impl_->log("已监听：" + impl_->options.control_path + " 与 " + impl_->options.events_path);
}

std::size_t AppLink::poll(int timeout_ms) {
  Impl& self = *impl_;
  const std::uint64_t before = self.ops + self.sent;

  pollfd fds[4];
  int slots[4] = {-1, -1, -1, -1}; // 0=control 监听 1=events 监听 2=control 连接 3=events 连接
  int count = 0;
  const auto add = [&](int slot, int fd, short events) {
    if (fd < 0) return;
    fds[count].fd = fd;
    fds[count].events = events;
    fds[count].revents = 0;
    slots[slot] = count;
    ++count;
  };
  add(0, self.control_fd, POLLIN);
  add(1, self.events_fd, POLLIN);
  add(2, self.control.fd, POLLIN);
  add(3, self.events.fd, static_cast<short>(POLLOUT | POLLIN));

  const int ready = ::poll(fds, static_cast<nfds_t>(count), timeout_ms);
  if (ready < 0 && errno != EINTR) {
    self.error = "poll 失败";
    return 0;
  }
  const auto revents = [&](int slot) -> short {
    return slots[slot] >= 0 ? fds[slots[slot]].revents : 0;
  };

  if (revents(0) & POLLIN) self.accept_into(self.control_fd, self.control, self.options.control_path);
  if (revents(1) & POLLIN) self.accept_into(self.events_fd, self.events, self.options.events_path);
  if (self.control.fd >= 0 && (revents(2) & (POLLIN | POLLHUP | POLLERR))) self.read_ops();
  if (self.events.fd >= 0 && (revents(3) & (POLLIN | POLLHUP | POLLERR))) self.drain_events();
  self.flush_events();

  return static_cast<std::size_t>((self.ops + self.sent) - before);
}

bool AppLink::send_event(const common::JsonValue& event) {
  impl_->queue_event(common::JsonCodec::encode_compact(event) + "\n");
  impl_->flush_events();
  return impl_->queued.empty() && impl_->events.out.empty();
}

void AppLink::close() {
  impl_->close_all();
  if (!is_tcp_path(impl_->options.control_path)) ::unlink(impl_->options.control_path.c_str());
  if (!is_tcp_path(impl_->options.events_path)) ::unlink(impl_->options.events_path.c_str());
}

std::uint64_t AppLink::ops_received() const { return impl_->ops; }
std::uint64_t AppLink::ops_malformed() const { return impl_->malformed; }
std::uint64_t AppLink::events_sent() const { return impl_->sent; }
std::uint64_t AppLink::events_queued() const { return impl_->queued.size(); }
std::uint64_t AppLink::events_dropped() const { return impl_->dropped; }
std::uint64_t AppLink::lines_too_long() const { return impl_->too_long; }
bool AppLink::control_connected() const { return impl_->control.connected; }
bool AppLink::events_connected() const { return impl_->events.connected; }
const std::string& AppLink::last_error() const { return impl_->error; }

} // namespace hicar7::service
