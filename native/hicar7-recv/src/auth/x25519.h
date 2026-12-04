// SPDX-License-Identifier: GPL-3.0-only
// X25519（RFC 7748）——ECDH over Curve25519。
//
// 上游在 JVM 上用 XDH/Curve25519；车机是否有 libcrypto 要等 M0 探测，因此自带实现，
// 用 RFC 7748 §5.2 的两个标量乘法向量与 §6.1 的 Diffie-Hellman 向量锁住。
//
// 字节约定：所有 32 字节量都是**小端**（RFC 7748 §5）。私钥 32 字节（内部按 §5 clamp）；
// 公钥/u 坐标 32 字节，最高位按规范忽略。
//
// 关于 detail::Fe：2^255-19 域元素。放在公开头文件里是因为 Ed25519（另一个模块）需要同一个域，
// 而本切片的文件范围只允许 sha512/x25519/ed25519 三个模块——**不要**把 detail 当成对外 API。
#pragma once

#include <cstddef>
#include <cstdint>

#include "common/bytes.h"

namespace hicar7::auth {

namespace detail {

// 值 = Σ v[i]·2^(51i)，每个 limb 规范在 [0, 2^51)（运算中间结果可以略大）。
struct Fe {
  std::uint64_t v[5];
};

void fe_0(Fe& h);
void fe_1(Fe& h);
void fe_copy(Fe& h, const Fe& f);
void fe_from_int(Fe& h, std::uint32_t x);
void fe_frombytes(Fe& h, const std::uint8_t s[32]); // 忽略最高位
void fe_tobytes(std::uint8_t s[32], const Fe& h);   // 完全约减
void fe_add(Fe& h, const Fe& f, const Fe& g);
void fe_sub(Fe& h, const Fe& f, const Fe& g);
void fe_neg(Fe& h, const Fe& f);
void fe_mul(Fe& h, const Fe& f, const Fe& g);
void fe_sq(Fe& h, const Fe& f);
void fe_mul_small(Fe& h, const Fe& f, std::uint32_t s);
void fe_pow(Fe& out, const Fe& base, const std::uint8_t exp[32]); // exp 小端
void fe_invert(Fe& out, const Fe& z);                             // z^(p-2)
void fe_cswap(Fe& f, Fe& g, std::uint64_t b);                     // b 为 0/1
void fe_cmov(Fe& f, const Fe& g, std::uint64_t b);
int fe_isnegative(const Fe& f); // 最低位（编码时用作 x 的符号）
int fe_iszero(const Fe& f);
int fe_equal(const Fe& f, const Fe& g);

} // namespace detail

struct X25519 {
  static constexpr std::size_t KEY_BYTES = 32;

  // out = scalar * point（RFC 7748 §5 的 Montgomery 阶梯；scalar 内部 clamp）。
  static void scalarmult(std::uint8_t out[KEY_BYTES], const std::uint8_t scalar[KEY_BYTES],
                         const std::uint8_t point[KEY_BYTES]);

  // out = scalar * 基点（u = 9）。
  static void base(std::uint8_t out[KEY_BYTES], const std::uint8_t scalar[KEY_BYTES]);

  // 便捷版本；长度不是 32 抛 common::RangeError。
  static hicar7::common::Bytes scalarmult(const hicar7::common::Bytes& scalar,
                                          const hicar7::common::Bytes& point);
  static hicar7::common::Bytes base(const hicar7::common::Bytes& scalar);
};

} // namespace hicar7::auth
