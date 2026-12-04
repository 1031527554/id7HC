// SPDX-License-Identifier: GPL-3.0-only
// 服务主循环的胶水层：把**编排器的事件**翻成**应用能看懂的行分隔 JSON**，
// 并在两个线程之间安全地传递（协议线程产出事件、主线程写 socket）。
//
// 为什么需要单独一层：
//   · 事件在 `SocketRunner` 的协议线程上产生，而 `AppLink::send_event` 只能由主线程调用
//     （它直接操作 fd 与发送缓冲，不是线程安全的）→ 需要一个有界队列。
//   · 事件字段（`text`/`reason.detail`）里有的**必须**进界面（连接码），有的**绝不**能进
//     （密钥、设备标识）→ 映射表一处写好，测试锁死。
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>

#include "common/json.h"
#include "session/session_types.h"

namespace hicar7::service {

// 事件 → 应用报文。契约见 docs/app-shell.md §3：
//   ev=pin/authenticated/ended/frame 是原契约；listening/phone/control/auth/device/projection/
//   projectionPaused/video/log 是本项目扩展（应用侧对未知 ev 应当忽略）。
common::JsonValue app_event_for(const session::SessionEvent& event);

// 应用的输入 op → 会话层输入（坐标归一化 0..1）。
// 返回 nullopt 表示**不转发**，why 里是给界面看的原因：
//   · `phase=cancel` 必须被丢弃（"抬起没看到、手指没了"，不能当成 tap 或在该位置 release）；
//   · 字段缺失/类型不对/坐标越界/kind 不认识。
std::optional<session::HiSightInput> input_from_op(const common::JsonValue& op, std::string* why);

// 有界、线程安全的事件队列：协议线程 push、主线程 pop 后交给 AppLink。
// 满了丢**最旧**的一条并计数（事件是状态通知，丢旧的无害；日志里能看见计数）。
class EventQueue {
public:
  explicit EventQueue(std::size_t capacity = 256);

  void push(common::JsonValue event);
  bool pop(common::JsonValue& out);
  std::size_t size() const;
  std::uint64_t pushed() const;
  std::uint64_t dropped() const;

private:
  mutable std::mutex mutex_;
  std::deque<common::JsonValue> items_;
  std::size_t capacity_;
  std::uint64_t pushed_ = 0;
  std::uint64_t dropped_ = 0;
};

} // namespace hicar7::service
