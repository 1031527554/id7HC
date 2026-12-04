// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/dmsdp/KeepAlive.kt。
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include "common/aes_ctr.h"
#include "common/bytes.h"

namespace hicar7::dmsdp {

enum class KeepAliveTick { NONE, SEND, TIMEOUT };

// TCP 保活（手机在加密选择里选了 TCP，或没给 UdpKA）。
//   · 加密切换后 1 秒第一轮，此后每秒一轮；时间以本轮被调用的时刻为准，主循环停顿后不追补。
//   · 每轮：上一轮以来收到过手机合法的 GET_PARAMETER 就清零计数，否则计数加一，**连续 10 轮**
//     没收到就判定失活。收到第一个 GET 之前同样计数。
//   · 收到第一个 GET 之后，每轮车机也主动发一个 GET_PARAMETER。
class TcpKeepAlive {
public:
  static constexpr std::int64_t INTERVAL_MILLIS = 1000;
  static constexpr int MAX_MISSES = 10;

  explicit TcpKeepAlive(std::int64_t start_millis)
      : next_at_(start_millis + INTERVAL_MILLIS) {}

  std::optional<std::int64_t> next_at_millis() const { return next_at_; }

  void on_peer_request() {
    alive_ = true;
    started_ = true;
  }

  KeepAliveTick tick(std::int64_t now_millis);

private:
  std::optional<std::int64_t> next_at_;
  bool alive_ = false;
  int misses_ = 0;
  bool started_ = false;
};

// UDP 保活（手机选了 `UdpKA: 1` 并给了端口）。
//   明文固定 16 字节：`BE32(0) ‖ BE16(10) ‖ 10 字节`；扩展格式是 `0a de ‖ BE32(30) ‖ 4 字节 0`。
//   线上是 `0xAB ‖ BE16(32) ‖ IV(16) ‖ 密文(16)`，共 35 字节，每个数据报独立 IV。
//   · 车机先发兼容格式；收到扩展格式才改发扩展格式，收到其它合法包回到兼容格式。
//   · 每轮间隔 = 周期参数 × 500 毫秒，偶数轮连发两个包。
//   · 检测窗口：轮数超过「周期参数 × retry ÷ 2」时检查窗口内是否收到过合法包。
class UdpKeepAlive {
public:
  static constexpr int PLAIN_BYTES = 16;
  static constexpr int DATAGRAM_BYTES =
      3 + static_cast<int>(common::AesCtr::IV_BYTES) + PLAIN_BYTES; // 35
  static constexpr int LEGACY_PERIOD = 2;
  static constexpr int EXTENDED_PERIOD = 30;
  static constexpr std::int64_t HALF_SECOND_MILLIS = 500;

  UdpKeepAlive(std::int64_t start_millis, int retry)
      : retry_(retry), next_at_(start_millis + LEGACY_PERIOD * HALF_SECOND_MILLIS) {}

  std::optional<std::int64_t> next_at_millis() const { return next_at_; }
  bool extended() const { return extended_; }

  KeepAliveTick tick(std::int64_t now_millis);

  // 记一个已解密、格式已校验的保活包；返回周期是否因此切换。
  bool on_peer_keep_alive(const common::Bytes& plain);

  // 本机当前要发的 16 字节明文。
  common::Bytes payload() const;

  // `0xAB ‖ BE16(len) ‖ IV ‖ 密文`。
  static common::Bytes seal(const common::AesCtr& cipher, common::RandomSource& random,
                            const common::Bytes& plain);

  // 拆一个保活数据报：必须是加密标志、长度与数据报一致、解密后正好 16 字节且前缀正确。
  // 只接受这一种已证实的格式；格式不对抛 MalformedMessage。
  static common::Bytes open(const common::AesCtr& cipher, const std::uint8_t* datagram,
                            std::size_t size, std::size_t offset, std::size_t length);

private:
  int retry_ = 0;
  bool extended_ = false;
  int period_ = LEGACY_PERIOD;
  int round_ = 0;
  int received_in_window_ = 0;
  std::optional<std::int64_t> next_at_;
};

} // namespace hicar7::dmsdp
