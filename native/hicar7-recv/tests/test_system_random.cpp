// SPDX-License-Identifier: GPL-3.0-only
// 生产随机源（getrandom/urandom）的性质测试。重点不是"能取到字节"，而是**不能退化成可预测的序列**：
// 全零、重复、低熵这三种失败模式都必须被测出来——它们在生产上意味着 nonce 重复、密钥可预测。
#include "auth/system_random.h"

#include "check.h"
#include "common/bytes.h"
#include "common/error.h"

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

using hicar7::auth::SystemRandom;
using hicar7::common::Bytes;

HICAR7_TEST(system_random_fills_every_requested_length) {
  SystemRandom random;
  CHECK_TRUE(random.next(0).empty());
  for (std::size_t size : {std::size_t{1}, std::size_t{16}, std::size_t{32}, std::size_t{384}}) {
    const Bytes bytes = random.next(size);
    CHECK_EQ(bytes.size(), size);
  }
}

HICAR7_TEST(system_random_is_not_all_zeros_or_constant) {
  SystemRandom random;
  const Bytes first = random.next(64);
  bool any_nonzero = false;
  for (std::uint8_t b : first) {
    if (b != 0) any_nonzero = true;
  }
  CHECK_TRUE(any_nonzero); // 全零是最危险的失败模式（密钥会变成固定值）

  bool all_same = true;
  for (std::uint8_t b : first) {
    if (b != first[0]) all_same = false;
  }
  CHECK_TRUE(!all_same);
}

HICAR7_TEST(system_random_samples_are_distinct) {
  // 32 次 16 字节取样必须互不相同（碰撞概率约 2^-124，实际不会）
  SystemRandom random;
  std::set<std::string> seen;
  for (int i = 0; i < 32; ++i) {
    const Bytes bytes = random.next(16);
    seen.insert(std::string(bytes.begin(), bytes.end()));
  }
  CHECK_EQ(seen.size(), std::size_t{32});
}

HICAR7_TEST(system_random_bytes_are_not_skewed) {
  // 4096 字节的取值分布：应见到绝大多数字节值，且没有某个值占绝对多数
  SystemRandom random;
  const Bytes bytes = random.next(4096);
  std::map<std::uint8_t, int> histogram;
  for (std::uint8_t b : bytes) histogram[b] += 1;
  CHECK_TRUE(histogram.size() > 200); // 理论 256，允许少量未出现
  int worst = 0;
  for (const auto& entry : histogram) {
    if (entry.second > worst) worst = entry.second;
  }
  CHECK_TRUE(worst < 200); // 均匀时约 16；某个值占到 5% 就说明熵有问题
}

HICAR7_TEST(system_random_two_instances_do_not_share_a_sequence) {
  SystemRandom a;
  SystemRandom b;
  const Bytes x = a.next(32);
  const Bytes y = b.next(32);
  CHECK_TRUE(!(x == y));
}

HICAR7_TEST(system_random_reports_where_it_read_from) {
  SystemRandom random;
  (void)random.next(8);
  // 至少有一条来源被用到；两条计数都为 0 说明实现没真的取字节
  CHECK_TRUE(random.getrandom_calls() + random.urandom_reads() > 0);
}
