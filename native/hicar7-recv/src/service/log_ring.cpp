// SPDX-License-Identifier: GPL-3.0-only
#include "service/log_ring.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <ctime>

namespace hicar7::service {
namespace {

const char kTruncatedMark[] = " ...[truncated]";

std::string strip_line_endings(const std::string& text) {
  std::size_t end = text.size();
  while (end > 0 && (text[end - 1] == '\n' || text[end - 1] == '\r')) --end;
  return text.substr(0, end);
}

// 在 UTF-8 边界上切：从上限往回退，直到不是"续字节"（10xxxxxx）。
// 切在多字节序列中间会让应用侧画不出来（字模表按码位查）✗。
std::size_t utf8_safe_cut(const std::string& text, std::size_t limit) {
  if (text.size() <= limit) return text.size();
  std::size_t cut = limit;
  while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) --cut;
  return cut;
}

// 日志行的时间前缀（本地时区，HH:MM:SS）。取不到时间就**不加前缀**（不编造）✓。
std::string time_prefix() {
  const std::time_t now = std::time(nullptr);
  std::tm tm{};
  if (::localtime_r(&now, &tm) == nullptr) return std::string();
  char buffer[16];
  if (std::strftime(buffer, sizeof(buffer), "%H:%M:%S ", &tm) == 0) return std::string();
  return std::string(buffer);
}

std::string format_message(const char* format, std::va_list args) {
  std::va_list probe;
  va_copy(probe, args);
  char stack_buffer[1024];
  const int needed = std::vsnprintf(stack_buffer, sizeof(stack_buffer), format, probe);
  va_end(probe);
  if (needed < 0) return std::string(format == nullptr ? "" : format);
  if (static_cast<std::size_t>(needed) < sizeof(stack_buffer)) {
    return std::string(stack_buffer, static_cast<std::size_t>(needed));
  }
  std::string out(static_cast<std::size_t>(needed) + 1, '\0');
  std::va_list second;
  va_copy(second, args);
  std::vsnprintf(&out[0], out.size(), format, second);
  va_end(second);
  out.resize(static_cast<std::size_t>(needed));
  return out;
}

// 钩子：进程级一个，读写可能来自不同线程 ⇒ 用原子指针（只在启动时设置）。
std::atomic<LogRing*> g_ring{nullptr};

void capture(const std::string& formatted) {
  LogRing* ring = g_ring.load(std::memory_order_relaxed);
  if (ring == nullptr) return;
  const std::string body = strip_line_endings(formatted);
  if (body.empty()) return;
  ring->add(time_prefix() + body);
}

} // namespace

LogRing::LogRing(std::size_t capacity, std::size_t max_line_bytes)
    : capacity_(capacity == 0 ? 1 : capacity),
      max_line_bytes_(max_line_bytes == 0 ? 1 : max_line_bytes) {}

void LogRing::add(const std::string& line) {
  const std::string body = strip_line_endings(line);
  if (body.empty()) return;
  std::string stored = body;
  bool was_truncated = false;
  if (stored.size() > max_line_bytes_) {
    stored = stored.substr(0, utf8_safe_cut(stored, max_line_bytes_)) + kTruncatedMark;
    was_truncated = true;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  if (lines_.size() >= capacity_) {
    lines_.pop_front();
    evicted_ += 1;
  }
  lines_.push_back(std::move(stored));
  added_ += 1;
  if (was_truncated) truncated_ += 1;
}

std::vector<std::string> LogRing::tail(std::size_t max) const {
  std::lock_guard<std::mutex> lock(mutex_);
  std::vector<std::string> out;
  if (max == 0 || lines_.empty()) return out;
  const std::size_t count = max < lines_.size() ? max : lines_.size();
  out.reserve(count);
  for (std::size_t i = lines_.size() - count; i < lines_.size(); ++i) {
    out.push_back(lines_[i]);
  }
  return out;
}

std::size_t LogRing::size() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return lines_.size();
}

std::size_t LogRing::capacity() const { return capacity_; }

std::size_t LogRing::max_line_bytes() const { return max_line_bytes_; }

std::uint64_t LogRing::added() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return added_;
}

std::uint64_t LogRing::evicted() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return evicted_;
}

std::uint64_t LogRing::truncated() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return truncated_;
}

void LogRing::clear() {
  std::lock_guard<std::mutex> lock(mutex_);
  lines_.clear();
  added_ = 0;
  evicted_ = 0;
  truncated_ = 0;
}

void set_global_log_ring(LogRing* ring) { g_ring.store(ring, std::memory_order_relaxed); }

LogRing* global_log_ring() { return g_ring.load(std::memory_order_relaxed); }

void logf_out(const char* format, ...) {
  std::va_list args;
  va_start(args, format);
  const std::string text = format_message(format, args);
  va_end(args);
  std::fputs(text.c_str(), stdout);
  capture(text);
}

void logf_err(const char* format, ...) {
  std::va_list args;
  va_start(args, format);
  const std::string text = format_message(format, args);
  va_end(args);
  std::fputs(text.c_str(), stderr);
  capture(text);
}

} // namespace hicar7::service
