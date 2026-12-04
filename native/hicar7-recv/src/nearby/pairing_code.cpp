// SPDX-License-Identifier: GPL-3.0-only
#include "nearby/pairing_code.h"

namespace hicar7::nearby {

std::string generate_pin_code(const std::function<int()>& digit) {
  std::string code;
  code.reserve(6);
  for (int i = 0; i < 6; ++i) {
    int value = digit ? digit() : 0;
    if (value < 0) value = 0;
    if (value > 9) value = value % 10;   // 防御：调用方给大了也不越界
    code.push_back(static_cast<char>('0' + value));
  }
  return code;
}

bool is_valid_pin_code(const std::string& code) {
  if (code.size() != 6) return false;
  for (const char c : code) {
    if (c < '0' || c > '9') return false;
  }
  return true;
}

} // namespace hicar7::nearby
