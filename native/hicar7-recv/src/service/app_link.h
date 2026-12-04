// SPDX-License-Identifier: GPL-3.0-only
// 应用 ↔ 服务的行分隔 JSON 协议（**服务侧**）。
//
// 契约：docs/app-shell.md §3；客户端实现：apps/hicar7_app/src/protocol.js。两边照同一份实现，
// 因此本文件的行处理语义必须与那个客户端一致：
//   · 一行一条 JSON，`\n` 结尾；行尾的 `\r` 忽略；空行忽略；
//   · **坏 JSON 不致命**，只计数（协议错误不该打死任何一方）；
//   · 半行要留到下一次（TCP/unix 流都可能切开一条消息）。
//
// 服务**监听**两个 unix socket（默认 /run/hicar7-recv/{control,events}.sock，与 mgu-repo.json 的
// runtimeDirectory=hicar7-recv 对应）；应用连上来后：control 收 op、events 发 ev。
//
// 本层只管"线"，不管业务：op 语义由调用方（编排器/服务主循环）处理。
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "common/json.h"

namespace hicar7::service {

class AppLink {
public:
  struct Options {
    std::string control_path = "/run/hicar7-recv/control.sock";
    std::string events_path = "/run/hicar7-recv/events.sock";
    int backlog = 4;
  // unix socket 的权限（八进制）。默认 0666：socket 初始权限来自 umask，root 下会是 0755，
  // 而应用是另一个 uid、连 socket 需要写权限 —— 不显式设置就会**永远连不上**。
  // 知道应用组之后可收紧为 0660（配合组归属），与上游 gid >= 0 ? 0660 : 0666 一致。
  int socket_mode = 0666;
    // 单行上限：超过就断开连接（不让对端用一条超长行把内存喂爆）。客户端一行 op 只有几十字节。
    std::size_t max_line_bytes = 64 * 1024;
    // events 尚未连接时的排队上限：满了丢最旧的并计数（事件是状态通知，丢旧的无害）。
    std::size_t max_queued_events = 64;
    std::function<void(const std::string&)> log; // 诊断日志，不含报文内容
  };

  // on_op 在 poll() 里被调用（同一线程），参数是解析好的 JSON 对象。
  using OpHandler = std::function<void(const common::JsonValue&)>;

  AppLink(Options options, OpHandler on_op);
  ~AppLink();

  AppLink(const AppLink&) = delete;
  AppLink& operator=(const AppLink&) = delete;

  // 建立两个监听：先 unlink 残留 socket（崩溃后重启必须能起来），再 bind+listen。
  void start();
  // 处理待 accept 的连接与可读数据；timeout_ms=0 只轮询一次。返回本轮处理的消息条数。
  std::size_t poll(int timeout_ms);
  // 发一条事件；events 未连接则排队，返回"是否已写出"。
  bool send_event(const common::JsonValue& event);
  void close();

  std::uint64_t ops_received() const;
  std::uint64_t ops_malformed() const;
  std::uint64_t events_sent() const;
  std::uint64_t events_queued() const;
  std::uint64_t events_dropped() const;
  std::uint64_t lines_too_long() const;
  bool control_connected() const;
  bool events_connected() const;
  const std::string& last_error() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace hicar7::service
