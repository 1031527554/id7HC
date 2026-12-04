// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/session/SocketRunner.kt（Java 阻塞 I/O → POSIX socket）。
//
// 用阻塞 POSIX socket 执行 SessionLogic 给出的动作：
//   · 一个**协议线程**：串行调用 SessionLogic 的全部方法、执行全部写操作、回调全部事件；
//   · 每个监听/连接/UDP socket 一个 I/O 线程：监听线程 accept 到连接后接着当它的读线程；
//     连接线程 connect 成功后接着读。读到的数据经线程安全队列交回协议线程。
//   · 同步结果（监听开好、写失败等）在**当前这批动作执行完之后、下一个外部输入之前**交回
//     （见 session_types.h 的约定：on_listening 一定先于该监听接受的连接）。
//
// 生命周期：SessionLogic 与 events 回调由调用方持有，必须活得比 runner 久；
// 析构等价于 close()。
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "session/session_types.h"

namespace hicar7::io {

class SocketRunner {
public:
  struct Options {
    // 主动连接超时（毫秒）。
    int connect_timeout_ms = 3000;
    // 每块读缓冲的大小（≥1024）。
    std::size_t read_buffer_bytes = 64 * 1024;
    // 每条连接轮流使用的读缓冲块数（≥1）。协议线程处理落后时读线程停下来等，靠 TCP 流控。
    int buffers_per_connection = 2;
    int listen_backlog = 4;
    // close() 等会话正常收尾、以及之后等各线程退出的时间（毫秒）。
    int stop_grace_ms = 3000;
    // 线程名前缀。
    std::string thread_name = "hicar7-session";
    // 执行器自己的诊断日志（**不含收发内容**）。
    std::function<void(const std::string&)> log;
  };

  // session 与 events 由调用方持有；Options 不合法（超时非正、缓冲过小等）抛 RangeError。
  // 两参数版本用 Options 的默认值（在 .cpp 里构造，避免嵌套类型的默认成员初始化器在类内不可见）。
  SocketRunner(session::SessionLogic& session,
               std::function<void(const session::SessionEvent&)> events);
  SocketRunner(session::SessionLogic& session,
               std::function<void(const session::SessionEvent&)> events, Options options);
  ~SocketRunner();

  SocketRunner(const SocketRunner&) = delete;
  SocketRunner& operator=(const SocketRunner&) = delete;

  // 启动协议线程；SessionLogic::start 在协议线程上调用。只能调用一次。
  void start();

  // 请求本机结束会话（会话按协议收尾）。不阻塞，可从任何线程调用、可重复调用。
  void stop();

  // 在协议线程上执行 task（例如"界面收到了输入"），执行它返回的动作；参数是当前单调毫秒。
  void submit(std::function<session::SessionOutputs(std::int64_t)> task);

  // 等协议线程结束（全部资源已关闭、全部线程已退出）。
  bool await_termination(int timeout_ms);

  // 先 stop() 请会话正常收尾；stop_grace_ms 内没结束就从当前线程直接关掉全部 socket，再等一次。
  // 在协议线程上（事件回调里）调用时只请求结束、不等待。
  void close();

  bool is_terminated() const;

  // 协议线程因意外异常结束时的说明（会话自身的错误不算，那些以 ENDED 事件结束）；正常为空。
  std::string failure_message() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace hicar7::io
