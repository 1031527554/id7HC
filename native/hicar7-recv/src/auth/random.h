// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/auth（KeyAgreement.kt 的随机源用法与测试里的 FixedSecureRandom）。
//
// 随机源接口：协议里"取一段随机字节"的地方都走它，便于用固定序列回放向量。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "common/bytes.h"
#include "common/error.h"

namespace hicar7::auth {

using common::Bytes;
using common::RangeError;

// 与 Kotlin 的 SecureRandom 对位：next_bytes 必须填满 count 字节。
class RandomSource {
public:
  virtual ~RandomSource() = default;
  virtual void next_bytes(std::uint8_t* out, std::size_t count) = 0;
  Bytes next(std::size_t count) {
    Bytes out(count);
    if (count > 0) next_bytes(out.data(), count);
    return out;
  }
};

// 固定序列：每次 next_bytes 消耗一段，长度必须与请求一致（与 core 测试的 FixedSecureRandom 同构）。
class FixedRandom : public RandomSource {
public:
  explicit FixedRandom(std::vector<Bytes> chunks) : chunks_(std::move(chunks)) {}
  void next_bytes(std::uint8_t* out, std::size_t count) override {
    if (chunks_.empty()) {
      throw RangeError("固定随机序列已用完");
    }
    const Bytes chunk = chunks_.front();
    chunks_.erase(chunks_.begin());
    if (chunk.size() != count) {
      throw RangeError("需要 " + std::to_string(count) + " 字节，序列里是 " +
                       std::to_string(chunk.size()) + " 字节");
    }
    for (std::size_t i = 0; i < count; ++i) out[i] = chunk[i];
  }

private:
  std::vector<Bytes> chunks_;
};

} // namespace hicar7::auth
