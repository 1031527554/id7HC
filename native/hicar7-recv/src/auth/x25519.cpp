// SPDX-License-Identifier: GPL-3.0-only
// X25519（RFC 7748）与 2^255-19 域运算（5×51 位 limb）。
//
// 说明：这里**没有**做成恒定时间（无分支的完整版本）；见 docs/auth-curves.md 的诚实声明。
// 阶梯本身按 RFC 7748 §5 的伪代码写，cswap 用位掩码而非分支。
#include "auth/x25519.h"

#include "common/error.h"

#include <cstring>

namespace hicar7::auth {
namespace detail {
namespace {

// __int128 是 GCC/Clang 扩展；用 __extension__ 免得 -Wpedantic 报"ISO C++ 不支持"。
__extension__ typedef unsigned __int128 u128;

constexpr std::uint64_t kMask51 = (1ULL << 51) - 1;
// fe_sub 用的偏置：2p 的 limb 形式（每个 limb 加 2^54 再减，保证非负）
constexpr std::uint64_t kTwo54m152 = (1ULL << 54) - 152;
constexpr std::uint64_t kTwo54m8 = (1ULL << 54) - 8;

inline void carry_chain(std::uint64_t v[5]) {
  v[1] += v[0] >> 51;
  v[0] &= kMask51;
  v[2] += v[1] >> 51;
  v[1] &= kMask51;
  v[3] += v[2] >> 51;
  v[2] &= kMask51;
  v[4] += v[3] >> 51;
  v[3] &= kMask51;
  v[0] += 19 * (v[4] >> 51);
  v[4] &= kMask51;
  v[1] += v[0] >> 51;
  v[0] &= kMask51;
  v[2] += v[1] >> 51;
  v[1] &= kMask51;
  v[3] += v[2] >> 51;
  v[2] &= kMask51;
  v[4] += v[3] >> 51;
  v[3] &= kMask51;
  v[0] += 19 * (v[4] >> 51);
  v[4] &= kMask51;
}

} // namespace

void fe_0(Fe& h) { std::memset(h.v, 0, sizeof(h.v)); }

void fe_1(Fe& h) {
  std::memset(h.v, 0, sizeof(h.v));
  h.v[0] = 1;
}

void fe_copy(Fe& h, const Fe& f) { std::memcpy(h.v, f.v, sizeof(h.v)); }

void fe_from_int(Fe& h, std::uint32_t x) {
  std::memset(h.v, 0, sizeof(h.v));
  h.v[0] = x & kMask51;
  h.v[1] = (static_cast<std::uint64_t>(x) >> 51) & kMask51;
}

void fe_frombytes(Fe& h, const std::uint8_t s[32]) {
  auto load8 = [](const std::uint8_t* p) -> std::uint64_t {
    std::uint64_t r = 0;
    for (int i = 7; i >= 0; --i) r = (r << 8) | p[i];
    return r;
  };
  h.v[0] = load8(s) & kMask51;
  h.v[1] = (load8(s + 6) >> 3) & kMask51;
  h.v[2] = (load8(s + 12) >> 6) & kMask51;
  h.v[3] = (load8(s + 19) >> 1) & kMask51;
  // 最高位（bit 255）落在 v[4] 的第 51 位上，被掩码丢掉——正是 RFC 7748 要求的"忽略最高位"
  h.v[4] = (load8(s + 24) >> 12) & kMask51;
}

void fe_tobytes(std::uint8_t s[32], const Fe& h) {
  std::uint64_t t[5];
  std::memcpy(t, h.v, sizeof(t));
  carry_chain(t);

  // 条件减 p：q = 1 表示 t >= p
  std::uint64_t q = (t[0] + 19) >> 51;
  q = (t[1] + q) >> 51;
  q = (t[2] + q) >> 51;
  q = (t[3] + q) >> 51;
  q = (t[4] + q) >> 51;
  t[0] += 19 * q;
  t[1] += t[0] >> 51;
  t[0] &= kMask51;
  t[2] += t[1] >> 51;
  t[1] &= kMask51;
  t[3] += t[2] >> 51;
  t[2] &= kMask51;
  t[4] += t[3] >> 51;
  t[3] &= kMask51;
  t[4] &= kMask51;

  // 打包：value = t0 + t1·2^51 + t2·2^102 + t3·2^153 + t4·2^204
  const std::uint64_t w0 = t[0] | (t[1] << 51);
  const std::uint64_t w1 = (t[1] >> 13) | (t[2] << 38);
  const std::uint64_t w2 = (t[2] >> 26) | (t[3] << 25);
  const std::uint64_t w3 = (t[3] >> 39) | (t[4] << 12);
  const std::uint64_t words[4] = {w0, w1, w2, w3};
  for (int wi = 0; wi < 4; ++wi) {
    for (int b = 0; b < 8; ++b) {
      s[wi * 8 + b] = static_cast<std::uint8_t>(words[wi] >> (8 * b));
    }
  }
}

void fe_add(Fe& h, const Fe& f, const Fe& g) {
  for (int i = 0; i < 5; ++i) h.v[i] = f.v[i] + g.v[i];
  // 归一化到 < 2^51：fe_mul 的进位链假设输入 limb 不会太大，
  // 否则 19*carry 可能溢出 64 位（Ed25519 的加/倍点链上会踩到）。
  carry_chain(h.v);
}

void fe_sub(Fe& h, const Fe& f, const Fe& g) {
  h.v[0] = f.v[0] + kTwo54m152 - g.v[0];
  h.v[1] = f.v[1] + kTwo54m8 - g.v[1];
  h.v[2] = f.v[2] + kTwo54m8 - g.v[2];
  h.v[3] = f.v[3] + kTwo54m8 - g.v[3];
  h.v[4] = f.v[4] + kTwo54m8 - g.v[4];
  carry_chain(h.v);
}

void fe_neg(Fe& h, const Fe& f) {
  Fe zero;
  fe_0(zero);
  fe_sub(h, zero, f);
}

void fe_mul(Fe& h, const Fe& f, const Fe& g) {
  const std::uint64_t f0 = f.v[0], f1 = f.v[1], f2 = f.v[2], f3 = f.v[3], f4 = f.v[4];
  const std::uint64_t g0 = g.v[0], g1 = g.v[1], g2 = g.v[2], g3 = g.v[3], g4 = g.v[4];
  const std::uint64_t g1_19 = g1 * 19, g2_19 = g2 * 19, g3_19 = g3 * 19, g4_19 = g4 * 19;

  u128 t0 = (u128)f0 * g0 + (u128)f1 * g4_19 +
                         (u128)f2 * g3_19 + (u128)f3 * g2_19 +
                         (u128)f4 * g1_19;
  u128 t1 = (u128)f0 * g1 + (u128)f1 * g0 +
                         (u128)f2 * g4_19 + (u128)f3 * g3_19 +
                         (u128)f4 * g2_19;
  u128 t2 = (u128)f0 * g2 + (u128)f1 * g1 +
                         (u128)f2 * g0 + (u128)f3 * g4_19 +
                         (u128)f4 * g3_19;
  u128 t3 = (u128)f0 * g3 + (u128)f1 * g2 +
                         (u128)f2 * g1 + (u128)f3 * g0 +
                         (u128)f4 * g4_19;
  u128 t4 = (u128)f0 * g4 + (u128)f1 * g3 +
                         (u128)f2 * g2 + (u128)f3 * g1 +
                         (u128)f4 * g0;

  std::uint64_t r0, r1, r2, r3, r4;
  t1 += static_cast<std::uint64_t>(t0 >> 51);
  r0 = static_cast<std::uint64_t>(t0) & kMask51;
  t2 += static_cast<std::uint64_t>(t1 >> 51);
  r1 = static_cast<std::uint64_t>(t1) & kMask51;
  t3 += static_cast<std::uint64_t>(t2 >> 51);
  r2 = static_cast<std::uint64_t>(t2) & kMask51;
  t4 += static_cast<std::uint64_t>(t3 >> 51);
  r3 = static_cast<std::uint64_t>(t3) & kMask51;
  std::uint64_t carry = static_cast<std::uint64_t>(t4 >> 51);
  r4 = static_cast<std::uint64_t>(t4) & kMask51;

  r0 += 19 * carry;
  r1 += r0 >> 51;
  r0 &= kMask51;
  r2 += r1 >> 51;
  r1 &= kMask51;
  r3 += r2 >> 51;
  r2 &= kMask51;
  r4 += r3 >> 51;
  r3 &= kMask51;
  r0 += 19 * (r4 >> 51);
  r4 &= kMask51;
  r1 += r0 >> 51;
  r0 &= kMask51;

  h.v[0] = r0;
  h.v[1] = r1;
  h.v[2] = r2;
  h.v[3] = r3;
  h.v[4] = r4;
}

void fe_sq(Fe& h, const Fe& f) { fe_mul(h, f, f); }

void fe_mul_small(Fe& h, const Fe& f, std::uint32_t s) {
  u128 t0 = (u128)f.v[0] * s;
  u128 t1 = (u128)f.v[1] * s;
  u128 t2 = (u128)f.v[2] * s;
  u128 t3 = (u128)f.v[3] * s;
  u128 t4 = (u128)f.v[4] * s;

  std::uint64_t r0, r1, r2, r3, r4;
  t1 += static_cast<std::uint64_t>(t0 >> 51);
  r0 = static_cast<std::uint64_t>(t0) & kMask51;
  t2 += static_cast<std::uint64_t>(t1 >> 51);
  r1 = static_cast<std::uint64_t>(t1) & kMask51;
  t3 += static_cast<std::uint64_t>(t2 >> 51);
  r2 = static_cast<std::uint64_t>(t2) & kMask51;
  t4 += static_cast<std::uint64_t>(t3 >> 51);
  r3 = static_cast<std::uint64_t>(t3) & kMask51;
  std::uint64_t carry = static_cast<std::uint64_t>(t4 >> 51);
  r4 = static_cast<std::uint64_t>(t4) & kMask51;

  r0 += 19 * carry;
  r1 += r0 >> 51;
  r0 &= kMask51;
  r2 += r1 >> 51;
  r1 &= kMask51;
  r3 += r2 >> 51;
  r2 &= kMask51;
  r4 += r3 >> 51;
  r3 &= kMask51;
  r0 += 19 * (r4 >> 51);
  r4 &= kMask51;
  r1 += r0 >> 51;
  r0 &= kMask51;

  h.v[0] = r0;
  h.v[1] = r1;
  h.v[2] = r2;
  h.v[3] = r3;
  h.v[4] = r4;
}

void fe_pow(Fe& out, const Fe& base, const std::uint8_t exp[32]) {
  Fe r;
  fe_1(r);
  for (int i = 255; i >= 0; --i) {
    fe_sq(r, r);
    if ((exp[i / 8] >> (i % 8)) & 1) fe_mul(r, r, base);
  }
  fe_copy(out, r);
}

void fe_invert(Fe& out, const Fe& z) {
  // p - 2 = 2^255 - 21：小端低字节 0xeb，中间 0xff，最高字节 0x7f
  // （2^255-1 的最高字节是 0x7f，不是 0xff——32 字节全 0xff 是 2^256-1）
  std::uint8_t e[32];
  std::memset(e, 0xff, sizeof(e));
  e[0] = 0xeb;
  e[31] = 0x7f;
  fe_pow(out, z, e);
}

void fe_cswap(Fe& f, Fe& g, std::uint64_t b) {
  const std::uint64_t mask = 0 - b; // b==1 → 全 1
  for (int i = 0; i < 5; ++i) {
    const std::uint64_t x = mask & (f.v[i] ^ g.v[i]);
    f.v[i] ^= x;
    g.v[i] ^= x;
  }
}

void fe_cmov(Fe& f, const Fe& g, std::uint64_t b) {
  const std::uint64_t mask = 0 - b;
  for (int i = 0; i < 5; ++i) {
    f.v[i] ^= mask & (f.v[i] ^ g.v[i]);
  }
}

int fe_isnegative(const Fe& f) {
  Fe t;
  fe_copy(t, f);
  carry_chain(t.v);
  return static_cast<int>(t.v[0] & 1);
}

int fe_iszero(const Fe& f) {
  Fe t;
  fe_copy(t, f);
  carry_chain(t.v);
  return (t.v[0] | t.v[1] | t.v[2] | t.v[3] | t.v[4]) == 0;
}

int fe_equal(const Fe& f, const Fe& g) {
  Fe a, b;
  fe_copy(a, f);
  fe_copy(b, g);
  carry_chain(a.v);
  carry_chain(b.v);
  for (int i = 0; i < 5; ++i) {
    if (a.v[i] != b.v[i]) return 0;
  }
  return 1;
}

} // namespace detail

void X25519::scalarmult(std::uint8_t out[KEY_BYTES], const std::uint8_t scalar[KEY_BYTES],
                        const std::uint8_t point[KEY_BYTES]) {
  using detail::Fe;

  std::uint8_t k[32];
  std::memcpy(k, scalar, 32);
  k[0] &= 248;
  k[31] &= 127;
  k[31] |= 64;

  Fe x1, x2, z2, x3, z3;
  detail::fe_frombytes(x1, point);
  detail::fe_1(x2);
  detail::fe_0(z2);
  detail::fe_copy(x3, x1);
  detail::fe_1(z3);

  std::uint64_t swap = 0;
  for (int t = 254; t >= 0; --t) {
    const std::uint64_t kt = (k[t / 8] >> (t % 8)) & 1;
    swap ^= kt;
    detail::fe_cswap(x2, x3, swap);
    detail::fe_cswap(z2, z3, swap);
    swap = kt;

    Fe a, aa, b, bb, e, c, d, da, cb, t0, t1;
    detail::fe_add(a, x2, z2);
    detail::fe_sq(aa, a);
    detail::fe_sub(b, x2, z2);
    detail::fe_sq(bb, b);
    detail::fe_sub(e, aa, bb);
    detail::fe_add(c, x3, z3);
    detail::fe_sub(d, x3, z3);
    detail::fe_mul(da, d, a);
    detail::fe_mul(cb, c, b);
    detail::fe_add(t0, da, cb);
    detail::fe_sq(t1, t0); // (DA + CB)^2
    detail::fe_copy(x3, t1);
    detail::fe_sub(t0, da, cb);
    detail::fe_sq(t0, t0);
    detail::fe_mul(z3, x1, t0);
    detail::fe_mul(x2, aa, bb);
    // z2 = E * (AA + 121665*E)
    detail::fe_mul_small(t0, e, 121665);
    detail::fe_add(t0, aa, t0);
    detail::fe_mul(z2, e, t0);
  }
  detail::fe_cswap(x2, x3, swap);
  detail::fe_cswap(z2, z3, swap);

  Fe out_fe, zinv;
  detail::fe_invert(zinv, z2);
  detail::fe_mul(out_fe, x2, zinv);
  detail::fe_tobytes(out, out_fe);
}

void X25519::base(std::uint8_t out[KEY_BYTES], const std::uint8_t scalar[KEY_BYTES]) {
  std::uint8_t nine[32];
  std::memset(nine, 0, sizeof(nine));
  nine[0] = 9;
  scalarmult(out, scalar, nine);
}

hicar7::common::Bytes X25519::scalarmult(const hicar7::common::Bytes& scalar,
                                         const hicar7::common::Bytes& point) {
  if (scalar.size() != KEY_BYTES || point.size() != KEY_BYTES) {
    throw hicar7::common::RangeError("X25519 需要 32 字节标量与 32 字节 u 坐标");
  }
  hicar7::common::Bytes out(KEY_BYTES);
  scalarmult(out.data(), scalar.data(), point.data());
  return out;
}

hicar7::common::Bytes X25519::base(const hicar7::common::Bytes& scalar) {
  if (scalar.size() != KEY_BYTES) {
    throw hicar7::common::RangeError("X25519 需要 32 字节标量");
  }
  hicar7::common::Bytes out(KEY_BYTES);
  base(out.data(), scalar.data());
  return out;
}

} // namespace hicar7::auth
