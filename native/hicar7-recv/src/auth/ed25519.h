// SPDX-License-Identifier: GPL-3.0-only
// Ed25519（RFC 8032）：公钥派生、签名、验签。
//
// 上游在 JVM 上用 Ed25519（BouncyCastle / JDK15+ 的 EdDSA）；车机是否有 libcrypto 待 M0，
// 因此自带实现，用 RFC 8032 §7.1 的 TEST 1/2/3 与 §7.3 的 SHA-512("abc") 锁住。
//
// 字节约定：种子（私钥）32 字节；公钥 32 字节（y 的规范编码 + x 的符号位在最高位）；
// 签名 64 字节 = R(32) ‖ S(32)，S 为小端且必须 < L。
//
// 复用 X25519 头文件里的 2^255-19 域运算（detail::Fe）——同一条曲线，避免两套域算术。
#pragma once

#include <cstddef>
#include <cstdint>

#include "common/bytes.h"

namespace hicar7::auth {

struct Ed25519 {
  static constexpr std::size_t SEED_BYTES = 32;
  static constexpr std::size_t PUBLIC_KEY_BYTES = 32;
  static constexpr std::size_t SIGNATURE_BYTES = 64;

  // 从 32 字节种子派生公钥。
  static void public_key(std::uint8_t out[PUBLIC_KEY_BYTES], const std::uint8_t seed[SEED_BYTES]);

  // 签名：out = R ‖ S。
  static void sign(std::uint8_t out[SIGNATURE_BYTES], const std::uint8_t seed[SEED_BYTES],
                   const std::uint8_t* msg, std::size_t msg_len);

  // 验签。返回 false 表示：S 非规范（≥ L）、公钥或 R 不是合法点、或方程不成立。
  // 采用无共因子的检查 [S]B == R + [h]A（RFC 8032 §5.1.7 的第一种）。
  static bool verify(const std::uint8_t pub[PUBLIC_KEY_BYTES], const std::uint8_t* msg,
                     std::size_t msg_len, const std::uint8_t sig[SIGNATURE_BYTES]);
};

} // namespace hicar7::auth
