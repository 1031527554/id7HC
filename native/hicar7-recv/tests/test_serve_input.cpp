// SPDX-License-Identifier: GPL-3.0-only
// 应用输入 op → 会话层输入的映射：坐标归一化、多指编号、按键，以及**cancel 必须被丢弃**
// （docs/app-shell.md §3：cancel 表示"抬起没看到、手指没了"，既不能当 tap 也不能在该位置 release）。
#include "service/serve_bridge.h"

#include "check.h"
#include "common/json.h"
#include "session/session_types.h"

#include <optional>
#include <string>

using hicar7::common::JsonCodec;
using hicar7::common::JsonValue;
using hicar7::service::input_from_op;
using hicar7::session::HiSightInput;

namespace {

JsonValue op_of(const std::string& json) { return JsonCodec::parse(json, "test op"); }

std::optional<HiSightInput> parse(const std::string& json, std::string* why = nullptr) {
  return input_from_op(op_of(json), why);
}

} // namespace

HICAR7_TEST(serve_input_finger_down_move_up) {
  const auto down = parse(R"({"op":"input","input":{"kind":"finger","phase":"down","id":1,"x":0.25,"y":0.75}})");
  CHECK_TRUE(down.has_value());
  if (down.has_value()) {
    CHECK_TRUE(down->kind == HiSightInput::Kind::TOUCH);
    CHECK_TRUE(down->phase == HiSightInput::Phase::DOWN);
    CHECK_EQ(down->id, 1);
    CHECK_TRUE(down->x > 0.24 && down->x < 0.26);
    CHECK_TRUE(down->y > 0.74 && down->y < 0.76);
  }
  const auto move = parse(R"({"op":"input","input":{"kind":"finger","phase":"move","id":1,"x":0.5,"y":0.5}})");
  CHECK_TRUE(move.has_value() && move->phase == HiSightInput::Phase::MOVE);
  const auto up = parse(R"({"op":"input","input":{"kind":"finger","phase":"up","id":1,"x":0.5,"y":0.5}})");
  CHECK_TRUE(up.has_value() && up->phase == HiSightInput::Phase::UP);
}

HICAR7_TEST(serve_input_single_touch_defaults_to_finger_zero) {
  const auto touch = parse(R"({"op":"input","input":{"kind":"touch","phase":"down","x":0.1,"y":0.2}})");
  CHECK_TRUE(touch.has_value());
  if (touch.has_value()) {
    CHECK_TRUE(touch->kind == HiSightInput::Kind::TOUCH);
    CHECK_EQ(touch->id, 0);
  }
}

HICAR7_TEST(serve_input_cancel_is_dropped) {
  // 这是契约里明确的一条：cancel 必须被丢弃
  std::string why;
  const auto cancelled = parse(
      R"({"op":"input","input":{"kind":"finger","phase":"cancel","id":0,"x":0.5,"y":0.5}})", &why);
  CHECK_TRUE(!cancelled.has_value());
  CHECK_TRUE(why.find("cancel") != std::string::npos);
}

HICAR7_TEST(serve_input_key_carries_its_code) {
  const auto key = parse(R"({"op":"input","input":{"kind":"key","keyCode":79,"phase":"down"}})");
  CHECK_TRUE(key.has_value());
  if (key.has_value()) {
    CHECK_TRUE(key->kind == HiSightInput::Kind::KEY);
    CHECK_EQ(key->key_code, 79);
    CHECK_TRUE(key->phase == HiSightInput::Phase::DOWN);
  }
  const auto released = parse(R"({"op":"input","input":{"kind":"key","keyCode":79,"phase":"up"}})");
  CHECK_TRUE(released.has_value() && released->phase == HiSightInput::Phase::UP);
}

HICAR7_TEST(serve_input_rejects_bad_payloads_with_a_reason) {
  const char* bad[] = {
      R"({"op":"input"})",                                              // 没有 input 对象
      R"({"op":"input","input":[]})",                                   // input 不是对象
      R"({"op":"input","input":{"kind":"finger","phase":"down","id":0}})", // 没有坐标
      R"({"op":"input","input":{"kind":"finger","phase":"sideways","id":0,"x":0.5,"y":0.5}})", // phase 不认识
      R"({"op":"input","input":{"kind":"stylus","phase":"down","x":0.5,"y":0.5}})", // kind 不认识
      R"({"op":"input","input":{"kind":"finger","phase":"down","id":"0","x":0.5,"y":0.5}})", // id 不是数字
      R"({"op":"input","input":{"kind":"finger","phase":"down","id":0,"x":1.5,"y":0.5}})",   // 坐标越界
      R"({"op":"input","input":{"kind":"finger","phase":"down","id":0,"x":-0.1,"y":0.5}})",  // 坐标越界
      R"({"op":"input","input":{"kind":"finger","phase":"down","id":0,"x":0.5,"y":"0.5"}})", // 坐标类型不对
      R"({"op":"input","input":{"kind":"key","phase":"down"}})",        // key 没有 keyCode
  };
  for (const char* json : bad) {
    std::string why;
    const auto parsed = parse(json, &why);
    CHECK_TRUE(!parsed.has_value());
    CHECK_TRUE(!why.empty()); // 必须给出原因，界面才好显示/排查
  }
}
