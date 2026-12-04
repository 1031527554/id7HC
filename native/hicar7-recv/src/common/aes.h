// SPDX-License-Identifier: GPL-3.0-only
// AES-128 分组加密核心（FIPS-197），自带实现，不依赖 OpenSSL/libcrypto。
//
// 为什么自带：车机（MGU）上 libcrypto 是否存在、版本是否够，要等 M0 只读探测；
// HiCar 用到的只是 AES-128 的单块加密（CTR 与 CFB 都只用正向加密），自带实现可让
// 协议核心完全不依赖运行时库，也便于离车逐字节比对。若日后确认车机有可用 libcrypto，
// 可以在此文件内部替换为 EVP 调用而不影响上层接口。
//
// S 盒在运行时由 GF(2^8) 乘法逆元 + 仿射变换算出（不手抄 256 字节表），避免转录错误；
// 正确性由 FIPS-197 与 NIST SP 800-38A 向量在 tests/test_slice3.cpp 里逐字节验证。
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "common/error.h"

namespace hicar7::common {

class Aes128 {
public:
  static constexpr std::size_t KEY_BYTES = 16;
  static constexpr std::size_t BLOCK_BYTES = 16;

  // key 必须正好 16 字节；长度不对抛 RangeError。
  explicit Aes128(const std::uint8_t* key, std::size_t key_size);

  // 就地加密一个分组：out 可与 in 指向同一处。
  void encrypt_block(const std::uint8_t* in, std::uint8_t* out) const;

private:
  std::array<std::uint8_t, 176> round_keys_{}; // 11 轮 × 16 字节
};

} // namespace hicar7::common
