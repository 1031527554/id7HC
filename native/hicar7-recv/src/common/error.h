// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common：
//   MalformedMessageException.kt（对端数据不合法）
//   Kotlin 的 require(...) → IllegalArgumentException（调用方编程错误）
// 两类错误分开保留，因为收包处的处理策略不同。
#pragma once

#include <cstddef>
#include <stdexcept>
#include <string>

namespace hicar7::common {

// 对端发来的数据不合法：应当当作协议错误处理，而不是崩溃。
class MalformedMessage : public std::runtime_error {
public:
  explicit MalformedMessage(const std::string& what) : std::runtime_error(what) {}
};

// 调用方用法错误（越界参数、超范围取值）：属于代码缺陷。
class RangeError : public std::invalid_argument {
public:
  explicit RangeError(const std::string& what) : std::invalid_argument(what) {}
};

// 下标越界（对应 Kotlin 的 IndexOutOfBoundsException）：调用方算错了要读的范围。
class IndexError : public std::out_of_range {
public:
  explicit IndexError(const std::string& what) : std::out_of_range(what) {}
};

// 状态不允许（对应 Kotlin 的 IllegalStateException）：调用方用法没错，但当前状态做不了。
class StateError : public std::runtime_error {
public:
  explicit StateError(const std::string& what) : std::runtime_error(what) {}
};

} // namespace hicar7::common
