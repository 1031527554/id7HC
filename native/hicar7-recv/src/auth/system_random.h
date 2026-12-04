// SPDX-License-Identifier: GPL-3.0-only
// 生产用随机源：协议里的 nonce、SPEKE 私钥、AES-GCM IV 都从这里取。
//
// 为什么必须有它：移植过来的唯一实现是 `FixedRandom`（为了让向量可回放）。**生产上用它等于每台车、
// 每次会话都用同一串随机数**——nonce 会重复、密钥可预测。这个类只做一件事：从操作系统的密码学随机源
// 取字节（`getrandom(2)`，退回 `/dev/urandom`），并且**取不到就抛异常，绝不静默返回全零**。
#pragma once

#include <cstddef>
#include <cstdint>

#include "auth/random.h"

namespace hicar7::auth {

class SystemRandom : public RandomSource {
public:
  // 打开 /dev/urandom 作为兜底；只有 getrandom(2) 不可用且兜底也打不开时才会在取字节时抛错。
  SystemRandom();
  ~SystemRandom() override;

  SystemRandom(const SystemRandom&) = delete;
  SystemRandom& operator=(const SystemRandom&) = delete;

  // 必须填满 count 字节；任何形态的失败都抛 common::RangeError。
  void next_bytes(std::uint8_t* out, std::size_t count) override;

  bool urandom_available() const { return fd_ >= 0; }
  std::uint64_t getrandom_calls() const { return getrandom_calls_; }
  std::uint64_t urandom_reads() const { return urandom_reads_; }

private:
  int fd_ = -1;
  std::uint64_t getrandom_calls_ = 0;
  std::uint64_t urandom_reads_ = 0;
};

} // namespace hicar7::auth
