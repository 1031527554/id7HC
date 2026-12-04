// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/NearbyFrameCipher.kt。
//
// 控制帧载荷的加解密。每帧独立：发送方生成 8 字节随机种子，明文放在帧的标志段里，
// 载荷用由种子派生的密钥加密。
//   h1 = (constA 循环左移 3 字节) XOR constB
//   H  = (h1 循环右移 5 字节) XOR rootKey
//   E  = HMAC-SHA256(key = H, data = 种子)
//   AES-128-CFB：key = E[0, 16)，IV = E[16, 32)
// 三段密钥材料来自身份资产，长度必须相同且不少于 5 字节。
#pragma once

#include <cstddef>

#include "common/bytes.h"
#include "common/identity.h"
#include "nearby/frame.h"

namespace hicar7::nearby {

class NearbyFrameCipher {
public:
  static constexpr std::size_t MIN_KEY_MATERIAL = 5;

  explicit NearbyFrameCipher(const hicar7::common::NearbyKeyMaterial& keys);

  hicar7::common::Bytes encrypt(const hicar7::common::Bytes& plain,
                                const hicar7::common::Bytes& seed) const;
  hicar7::common::Bytes decrypt(const hicar7::common::Bytes& ciphertext,
                                const hicar7::common::Bytes& seed) const;

  // 用 seed 加密 plain 并组成加密帧。
  NearbyFrame seal(int outer_type, const hicar7::common::Bytes& plain,
                   const hicar7::common::Bytes& seed) const;

  // 取出帧的明文载荷：明文帧原样返回，加密帧用帧里的种子解密。
  hicar7::common::Bytes open(const NearbyFrame& frame) const;

  // 只给测试核对推导结果用。
  const hicar7::common::Bytes& derived_root() const { return derived_root_; }

  std::string describe() const { return "NearbyFrameCipher(内容不显示)"; }

private:
  hicar7::common::Bytes frame_key(const hicar7::common::Bytes& seed) const;

  hicar7::common::Bytes derived_root_;
};

} // namespace hicar7::nearby
