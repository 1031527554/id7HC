// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/auth/crypto/AuthCrypto.kt 的 Modp。
//
// 3072 位 MODP（RFC 3526 §3，group 15）：SPEKE/PAKE 用的素数域。
// modPow 输出定长大端（默认 384 字节）；isValidPublicValue 要求 1 < v < p-1。
//
// 实现：32 位肢体 + Montgomery 乘法（模幂不做除法），加法链为平方-乘。
#pragma once

#include <cstddef>

#include "common/bytes.h"

namespace hicar7::auth {

struct Modp {
  static constexpr std::size_t LENGTH_3072 = 384;

  // 3072 位模数（384 字节大端）。
  static const common::Bytes& modulus_3072();

  // base^exponent mod p3072，大端定长输出（len 字节）。
  static common::Bytes mod_pow(const common::Bytes& base, const common::Bytes& exponent,
                               std::size_t len = LENGTH_3072);

  // PAKE 只接受 1 < v < p-1 的公钥值。
  static bool is_valid_public_value(const common::Bytes& value, std::size_t len = LENGTH_3072);
};

} // namespace hicar7::auth
