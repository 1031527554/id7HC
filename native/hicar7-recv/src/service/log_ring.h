// SPDX-License-Identifier: GPL-3.0-only
// 最近日志的**有界环形缓冲** —— 给应用里的"查看日志"浮层用（2026-12-04 车主决定：**只内存、不落盘**）。
//
// 为什么这么做：车机上的问题（起网被拒、解码打不开、音频没排空、输入没转发）**根因都在服务日志里**，
// 但 OAP 应用读不到 systemd journal ✗ ⇒ 服务自己留一份最近 N 行的**只读副本**，应用主动来取 ✓。
//
// 约束：内存有界（默认 256 行、每行 ≤512 字节），超长按 **UTF-8 边界**截断（切在多字节中间会画不出来 ✗），
// 且可从任意线程写入（日志同时来自主循环与协议线程）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace hicar7::service {

class LogRing {
public:
  // capacity: 保留多少行；max_line_bytes: 单行上限（超出截断并加 ASCII 标记）。
  explicit LogRing(std::size_t capacity = 256, std::size_t max_line_bytes = 512);

  // 追加一行（线程安全）。会去掉结尾的 \r\n；超长按 UTF-8 边界截断。
  void add(const std::string& line);
  // 最近的 max 行，**按时间顺序**返回（最旧在前）；max=0 返回空。
  std::vector<std::string> tail(std::size_t max) const;

  std::size_t size() const;
  std::size_t capacity() const;
  std::size_t max_line_bytes() const;
  std::uint64_t added() const;      // 累计写入条数
  std::uint64_t evicted() const;    // 因容量被挤掉的条数
  std::uint64_t truncated() const;  // 因超长被截断的条数
  void clear();

private:
  mutable std::mutex mutex_;
  std::deque<std::string> lines_;
  std::size_t capacity_;
  std::size_t max_line_bytes_;
  std::uint64_t added_ = 0;
  std::uint64_t evicted_ = 0;
  std::uint64_t truncated_ = 0;
};

// 进程级"捕获钩子"：nullptr = 不捕获（默认）。服务起来时挂一个 LogRing（见 serve.cpp）。
void set_global_log_ring(LogRing* ring);
LogRing* global_log_ring();

// 服务日志入口：**行为与 std::printf / std::fprintf(stderr, …) 完全一致**（格式串不变、写到同样的流，
// 所以既有 harness 解析的标准输出**逐字节不变** ✓），额外把一行副本记进环形缓冲（带 HH:MM:SS 前缀）。
void logf_out(const char* format, ...) __attribute__((format(printf, 1, 2)));
void logf_err(const char* format, ...) __attribute__((format(printf, 1, 2)));

} // namespace hicar7::service
