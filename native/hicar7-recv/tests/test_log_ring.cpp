// SPDX-License-Identifier: GPL-3.0-only
// LogRing 的用例：它是应用"查看日志"浮层的数据源，必须**有界**、**顺序正确**、**UTF-8 安全**、**可跨线程**。
// （车主 2026-12-04 决定：只在内存里留最近 256 行，不落盘 ✓。）
#include "service/log_ring.h"

#include "check.h"

#include <cstdint>
#include <string>
#include <thread>
#include <vector>

using hicar7::service::LogRing;
using hicar7::service::global_log_ring;
using hicar7::service::logf_err;
using hicar7::service::logf_out;
using hicar7::service::set_global_log_ring;

namespace {

bool ends_with(const std::string& text, const std::string& suffix) {
  return text.size() >= suffix.size() &&
         text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

} // namespace

HICAR7_TEST(log_ring_keeps_only_the_last_capacity_lines_in_order) {
  LogRing ring(4, 64);
  for (int i = 1; i <= 10; ++i) ring.add("line" + std::to_string(i));

  CHECK_EQ(ring.size(), std::size_t{4});
  const std::vector<std::string> tail = ring.tail(10);
  CHECK_EQ(tail.size(), std::size_t{4});
  CHECK_TRUE(tail[0] == "line7");
  CHECK_TRUE(tail[3] == "line10");
  CHECK_EQ(ring.added(), std::uint64_t{10});
  CHECK_EQ(ring.evicted(), std::uint64_t{6});
}

HICAR7_TEST(log_ring_tail_edge_cases) {
  LogRing ring(4, 64);
  CHECK_EQ(ring.tail(10).size(), std::size_t{0});   // 空环
  CHECK_EQ(ring.tail(0).size(), std::size_t{0});    // 要 0 行
  ring.add("a");
  ring.add("b");
  const std::vector<std::string> two = ring.tail(2);
  CHECK_EQ(two.size(), std::size_t{2});
  CHECK_TRUE(two[0] == "a");
  CHECK_TRUE(two[1] == "b");
  CHECK_EQ(ring.tail(999).size(), std::size_t{2});  // 要得比有的多
}

HICAR7_TEST(log_ring_strips_line_endings_and_ignores_empty_lines) {
  LogRing ring(4, 64);
  ring.add("with-lf\n");
  ring.add("with-crlf\r\n");
  ring.add("\n");          // 只有换行 ⇒ 空行，不占容量
  ring.add("");
  CHECK_EQ(ring.size(), std::size_t{2});
  const std::vector<std::string> tail = ring.tail(2);
  CHECK_TRUE(tail[0] == "with-lf");
  CHECK_TRUE(tail[1] == "with-crlf");
}

HICAR7_TEST(log_ring_truncates_long_lines_and_counts_them) {
  LogRing ring(4, 16);
  ring.add(std::string(100, 'x'));
  const std::vector<std::string> tail = ring.tail(1);
  CHECK_EQ(tail.size(), std::size_t{1});
  CHECK_TRUE(tail[0].size() > 16);                       // 16 字节正文 + ASCII 标记
  CHECK_TRUE(ends_with(tail[0], "...[truncated]"));
  CHECK_TRUE(tail[0].compare(0, 16, std::string(16, 'x')) == 0);
  CHECK_EQ(ring.truncated(), std::uint64_t{1});

  ring.add("short");
  CHECK_EQ(ring.truncated(), std::uint64_t{1});          // 短行不计数
}

// 切口必须落在 UTF-8 边界上：切在多字节中间会让应用侧查不到字模（画不出来）✗
HICAR7_TEST(log_ring_never_splits_a_utf8_character) {
  LogRing ring(4, 10);
  // "中" = 3 字节；4 个字 = 12 字节 ⇒ 上限 10 只能保住 3 个字（9 字节）
  const std::string chinese = "\xE4\xB8\xAD\xE4\xB8\xAD\xE4\xB8\xAD\xE4\xB8\xAD";
  const std::string mark = " ...[truncated]";   // 与实现里的标记逐字一致（注意前导空格）
  ring.add(chinese);
  const std::string got = ring.tail(1)[0];
  CHECK_TRUE(ends_with(got, mark));
  const std::size_t body = got.size() - mark.size();
  CHECK_EQ(body, std::size_t{9});                        // 3 个完整字符，不是 10 字节
  CHECK_TRUE(got.compare(0, 9, chinese.substr(0, 9)) == 0);
}

HICAR7_TEST(log_ring_clear_resets_everything) {
  LogRing ring(2, 64);
  ring.add("a");
  ring.add("b");
  ring.add("c");
  CHECK_EQ(ring.evicted(), std::uint64_t{1});
  ring.clear();
  CHECK_EQ(ring.size(), std::size_t{0});
  CHECK_EQ(ring.added(), std::uint64_t{0});
  CHECK_EQ(ring.evicted(), std::uint64_t{0});
  CHECK_EQ(ring.tail(5).size(), std::size_t{0});
}

HICAR7_TEST(log_ring_capacity_is_never_exceeded_under_concurrent_writers) {
  LogRing ring(64, 128);
  std::vector<std::thread> writers;
  for (int t = 0; t < 4; ++t) {
    writers.emplace_back([&ring, t] {
      for (int i = 0; i < 250; ++i) ring.add("t" + std::to_string(t) + "-" + std::to_string(i));
    });
  }
  std::size_t seen_max = 0;
  for (int i = 0; i < 200; ++i) {
    const std::size_t now = ring.size();
    if (now > seen_max) seen_max = now;
    (void)ring.tail(8);
  }
  for (std::thread& writer : writers) writer.join();
  CHECK_EQ(ring.added(), std::uint64_t{1000});
  CHECK_TRUE(ring.size() <= std::size_t{64});
  CHECK_TRUE(seen_max <= std::size_t{64});               // 读的人从没看到超容量
  CHECK_TRUE(ring.tail(64).size() <= std::size_t{64});
}

// 钩子：服务启动时挂上，日志才会进环形缓冲；**没挂时不能崩**（默认状态）✓
HICAR7_TEST(logf_out_reaches_the_attached_ring_and_nothing_when_detached) {
  set_global_log_ring(nullptr);
  CHECK_TRUE(global_log_ring() == nullptr);
  logf_out("detached %d\n", 1);                          // 不该崩

  LogRing ring(8, 128);
  set_global_log_ring(&ring);
  CHECK_TRUE(global_log_ring() == &ring);
  logf_out("hello %d\n", 7);
  logf_err("bad %s\n", "thing");

  const std::vector<std::string> tail = ring.tail(8);
  CHECK_EQ(tail.size(), std::size_t{2});
  CHECK_TRUE(ends_with(tail[0], "hello 7"));              // 前缀是时间，只看后缀
  CHECK_TRUE(ends_with(tail[1], "bad thing"));
  CHECK_TRUE(tail[0].find("hello 7\n") == std::string::npos);   // 换行已去掉

  set_global_log_ring(nullptr);
  CHECK_TRUE(global_log_ring() == nullptr);
}
