// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/codec/Ipv4Text.kt。
#pragma once

#include <string>

namespace hicar7::common {

// IPv4 点分十进制文本。无状态，线程安全。
struct Ipv4Text {
  // 是否规范写法：正好 4 段，每段 1..3 个 ASCII 数字、值 0..255、除 "0" 本身外不带前导 0。
  // 例：192.168.66.100 是；192.168.066.100、全角数字、1.2.3 都不是。
  static bool is_canonical(const std::string& text);
};

} // namespace hicar7::common
