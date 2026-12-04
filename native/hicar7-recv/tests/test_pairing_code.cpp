// SPDX-License-Identifier: GPL-3.0-only
// 连接码生成的测试：用**确定的数字序列**（不靠随机）验证长度、前导 0 保留、以及合法性判断。
#include "nearby/pairing_code.h"

#include "check.h"

#include <string>
#include <vector>

using hicar7::nearby::generate_pin_code;
using hicar7::nearby::is_valid_pin_code;

namespace {

/** 按给定序列吐数字；用完后回到 0。 */
std::function<int()> sequencer(std::vector<int> values) {
  auto index = std::make_shared<std::size_t>(0);
  return [values, index] {
    const int value = values[*index % values.size()];
    *index += 1;
    return value;
  };
}

} // namespace

HICAR7_TEST(pin_code_is_six_digits) {
  const std::string code = generate_pin_code(sequencer({1, 3, 5, 7, 9, 0}));
  CHECK_EQ(code, std::string("135790"));
  CHECK_EQ(code.size(), std::size_t{6});
  CHECK_TRUE(is_valid_pin_code(code));
}

HICAR7_TEST(pin_code_keeps_leading_zeros) {
  /* 刻意允许前导 0：手机照着输，长度必须是 6 */
  const std::string code = generate_pin_code(sequencer({0, 0, 0, 0, 0, 7}));
  CHECK_EQ(code, std::string("000007"));
  CHECK_EQ(code.size(), std::size_t{6});
}

HICAR7_TEST(pin_code_validation) {
  CHECK_TRUE(is_valid_pin_code("000000"));
  CHECK_TRUE(is_valid_pin_code("135790"));
  CHECK_TRUE(!is_valid_pin_code("13579"));      // 太短
  CHECK_TRUE(!is_valid_pin_code("1357901"));    // 太长
  CHECK_TRUE(!is_valid_pin_code("13579a"));     // 非数字
  CHECK_TRUE(!is_valid_pin_code(""));           // 空
}

HICAR7_TEST(pin_code_survives_a_bad_digit_source) {
  /* 防御：数字源给越界值也不能生出非法码（宁可变 0，也不产生不能显示的码） */
  const std::string code = generate_pin_code(sequencer({-3, 42, 9, 9, 9, 9}));
  CHECK_TRUE(is_valid_pin_code(code));
  CHECK_EQ(code, std::string("029999"));
}
