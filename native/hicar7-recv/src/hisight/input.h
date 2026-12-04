// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/hisight/HiSightInput.kt。
//
// 交给回控编码器的输入。
//
// **坐标约定（这就是 media-input-path.md §3.2 在等的结论）**：
// Touch 的坐标是**手机视频画面里的像素**（左上角原点），调用方从车机显示坐标换算好再传进来；
// width/height 是换算时依据的**视频宽高**，只用于范围检查（0 ≤ x < width，0 ≤ y < height），不会发给手机。
// 镜像模式下实际编码尺寸可能与协商值不同，应按解码器输出的实际尺寸填。
//
// 手势语义：一组手势从 DOWN 开始（没有按下的触点时才能发）、以 UP 结束；中间手指增减用 MOVE 表达
// （每个 MOVE 带当时全部按着的触点，手机按前后差别把新出现的当按下、消失的当抬起）；
// UP 只能带 1 个当前按着的触点，它结束整组手势，其余按着的触点由手机一并抬起。
#pragma once

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace hicar7::hisight {

// 触点编号 0..31。
struct Point {
  int id = 0;
  int x = 0;
  int y = 0;
};

struct Touch {
  enum class Action { DOWN, UP, MOVE };
  Action action = Action::DOWN;
  std::vector<Point> points;
  int width = 0;
  int height = 0;
};

// 物理按键：key_code 是安卓键码（0..65535），meta_state 是安卓修饰键位图（无符号 32 位）。
// 同一个键可以连续按下（自动重复），抬起前必须按下过。
struct Key {
  enum class Action { DOWN, UP };
  Action action = Action::DOWN;
  int key_code = 0;
  std::uint32_t meta_state = 0;
};

// 实验：一段成文输入，UTF-8 编码后 1..472 字节，不能含 NUL。
struct Text {
  std::string text;
};

using Input = std::variant<Touch, Key, Text>;

} // namespace hicar7::hisight
