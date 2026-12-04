// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/codec/Ipv4Text.kt。
#include "common/ipv4_text.h"

#include <cstddef>
#include <vector>

namespace hicar7::common {

bool Ipv4Text::is_canonical(const std::string& text) {
  std::vector<std::string> parts;
  std::string cur;
  for (char c : text) {
    if (c == '.') {
      parts.push_back(cur);
      cur.clear();
    } else {
      cur.push_back(c);
    }
  }
  parts.push_back(cur);
  if (parts.size() != 4) return false;

  for (const std::string& p : parts) {
    if (p.empty() || p.size() > 3) return false;
    for (char c : p) {
      if (c < '0' || c > '9') return false; // 全角数字等非 ASCII 数字在这里被拒
    }
    if (p.size() > 1 && p[0] == '0') return false; // 前导 0
    int value = 0;
    for (char c : p) value = value * 10 + (c - '0');
    if (value > 255) return false;
  }
  return true;
}

} // namespace hicar7::common
