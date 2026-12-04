// SPDX-License-Identifier: GPL-3.0-only
// Ed25519（RFC 8032 §5）。域运算复用 auth/x25519.
//
// 标量运算（mod L）用一个小而直白的任意精度实现：16×32 位 limb + 二进制长除法的
// 移位减法。握手频率下性能无关紧要，可读性与可验证性优先。
//
// **未做恒定时间**：标量乘用分支的 double-and-add、比较用普通比较。见 docs/auth-curves.md。
#include "auth/ed25519.h"

#include "auth/sha512.h"
#include "auth/x25519.h"
#include "common/error.h"

#include <cstring>
#include <vector>

namespace hicar7::auth {
namespace {

using detail::Fe;

// ------------------------------------------------------------------ 常量

struct Params {
  Fe d;      // -121665/121666
  Fe d2;     // 2d
  Fe sqrtm1; // 2^((p-1)/4)，即 -1 的平方根
  std::uint8_t exp_p58[32]; // (p-5)/8 = 2^252 - 3
};

const Params& params() {
  static const Params p = [] {
    Params out{};
    // (p-5)/8 = 2^252 - 3
    std::memset(out.exp_p58, 0xff, sizeof(out.exp_p58));
    out.exp_p58[0] = 0xfd;
    out.exp_p58[31] = 0x0f;
    // sqrtm1 = 2^((p-1)/4)，(p-1)/4 = 2^253 - 5
    std::uint8_t exp_sqrtm1[32];
    std::memset(exp_sqrtm1, 0xff, sizeof(exp_sqrtm1));
    exp_sqrtm1[0] = 0xfb;
    exp_sqrtm1[31] = 0x1f;
    Fe two;
    detail::fe_from_int(two, 2);
    detail::fe_pow(out.sqrtm1, two, exp_sqrtm1);
    // d = -121665 * inv(121666)
    Fe n, den, inv;
    detail::fe_from_int(n, 121665);
    detail::fe_from_int(den, 121666);
    detail::fe_invert(inv, den);
    detail::fe_mul(out.d, n, inv);
    detail::fe_neg(out.d, out.d);
    detail::fe_add(out.d2, out.d, out.d);
    return out;
  }();
  return p;
}

// 基点 B：y = 4/5，x 为偶（RFC 8032 §5.1 给出的规范编码）
const std::uint8_t kBaseEncoding[32] = {
    0x58, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66};

// ------------------------------------------------------------------ 点运算（扩展坐标）

struct Ge {
  Fe X, Y, Z, T;
};

void ge_identity(Ge& p) {
  detail::fe_0(p.X);
  detail::fe_1(p.Y);
  detail::fe_1(p.Z);
  detail::fe_0(p.T);
}

void ge_copy(Ge& r, const Ge& p) {
  detail::fe_copy(r.X, p.X);
  detail::fe_copy(r.Y, p.Y);
  detail::fe_copy(r.Z, p.Z);
  detail::fe_copy(r.T, p.T);
}

void ge_neg(Ge& r, const Ge& p) {
  detail::fe_neg(r.X, p.X);
  detail::fe_copy(r.Y, p.Y);
  detail::fe_copy(r.Z, p.Z);
  detail::fe_neg(r.T, p.T);
}

// RFC 8032 §5.1.4 的加法（统一公式，用 d2 = 2d）
void ge_add(Ge& r, const Ge& p, const Ge& q) {
  const Params& pr = params();
  Fe a, b, c, dd, e, f, g, h, t0, t1;
  detail::fe_sub(t0, p.Y, p.X);
  detail::fe_sub(t1, q.Y, q.X);
  detail::fe_mul(a, t0, t1);
  detail::fe_add(t0, p.Y, p.X);
  detail::fe_add(t1, q.Y, q.X);
  detail::fe_mul(b, t0, t1);
  detail::fe_mul(t0, p.T, q.T);
  detail::fe_mul(c, t0, pr.d2);
  detail::fe_mul(t0, p.Z, q.Z);
  detail::fe_add(dd, t0, t0);
  detail::fe_sub(e, b, a);
  detail::fe_sub(f, dd, c);
  detail::fe_add(g, dd, c);
  detail::fe_add(h, b, a);
  detail::fe_mul(r.X, e, f);
  detail::fe_mul(r.Y, g, h);
  detail::fe_mul(r.T, e, h);
  detail::fe_mul(r.Z, f, g);
}

// RFC 8032 §5.1.4 的倍点
void ge_double(Ge& r, const Ge& p) {
  Fe a, b, c, e, f, g, h, t0;
  detail::fe_sq(a, p.X);
  detail::fe_sq(b, p.Y);
  detail::fe_sq(c, p.Z);
  detail::fe_add(c, c, c);
  detail::fe_add(h, a, b);
  detail::fe_add(t0, p.X, p.Y);
  detail::fe_sq(t0, t0);
  detail::fe_sub(e, h, t0); // E = H - (X+Y)^2
  detail::fe_sub(g, a, b);
  detail::fe_add(f, c, g);
  detail::fe_mul(r.X, e, f);
  detail::fe_mul(r.Y, g, h);
  detail::fe_mul(r.T, e, h);
  detail::fe_mul(r.Z, f, g);
}

// r = scalar * p（MSB-first double-and-add；未做恒定时间）
void ge_scalarmult(Ge& r, const Ge& p, const std::uint8_t scalar[32]) {
  Ge q;
  ge_identity(q);
  for (int i = 255; i >= 0; --i) {
    ge_double(q, q);
    if ((scalar[i / 8] >> (i % 8)) & 1) ge_add(q, q, p);
  }
  ge_copy(r, q);
}

void ge_tobytes(std::uint8_t s[32], const Ge& p) {
  Fe zi, x, y;
  detail::fe_invert(zi, p.Z);
  detail::fe_mul(x, p.X, zi);
  detail::fe_mul(y, p.Y, zi);
  detail::fe_tobytes(s, y);
  s[31] = static_cast<std::uint8_t>(s[31] ^ (detail::fe_isnegative(x) << 7));
}

// 解码公钥/R：还原 x，拒绝非规范 y 与不在曲线上的点（RFC 8032 §5.1.3）
bool ge_frombytes(Ge& p, const std::uint8_t s[32]) {
  const Params& pr = params();
  Fe y, u, v, v3, x, check, one;
  detail::fe_frombytes(y, s);
  detail::fe_1(one);

  // y 必须规范（y < p）：重新编码应等于输入的低 255 位
  std::uint8_t yb[32];
  detail::fe_tobytes(yb, y);
  for (int i = 0; i < 31; ++i) {
    if (yb[i] != s[i]) return false;
  }
  if ((yb[31] & 0x7f) != (s[31] & 0x7f)) return false;

  const int sign = s[31] >> 7;

  // x^2 = (y^2 - 1) / (d y^2 + 1)
  detail::fe_sq(u, y);
  detail::fe_mul(v, u, pr.d);
  detail::fe_sub(u, u, one);
  detail::fe_add(v, v, one);

  // 候选 x = u v^3 (u v^7)^((p-5)/8)
  // 注意：指数底数是 u·v^7，不是 (u·v^3)^2·v（后者等于 u^2 v^7，会算错）。
  detail::fe_sq(v3, v);
  detail::fe_mul(v3, v3, v); // v^3
  detail::fe_mul(x, v3, u);  // u v^3
  detail::fe_sq(check, v3);  // v^6
  detail::fe_mul(check, check, v);
  detail::fe_mul(check, check, u); // u v^7
  detail::fe_pow(check, check, pr.exp_p58);
  detail::fe_mul(x, x, check);

  // 校验 v x^2 == u；否则乘 sqrt(-1) 再试
  detail::fe_sq(check, x);
  detail::fe_mul(check, check, v);
  if (!detail::fe_equal(check, u)) {
    detail::fe_mul(x, x, pr.sqrtm1);
    detail::fe_sq(check, x);
    detail::fe_mul(check, check, v);
    if (!detail::fe_equal(check, u)) return false;
  }

  if (detail::fe_isnegative(x) != sign) detail::fe_neg(x, x);
  if (detail::fe_iszero(x) && sign) return false; // x=0 时符号位必须是 0

  detail::fe_copy(p.X, x);
  detail::fe_copy(p.Y, y);
  detail::fe_1(p.Z);
  detail::fe_mul(p.T, x, y);
  return true;
}

const Ge& base_point() {
  static const Ge b = [] {
    Ge p;
    if (!ge_frombytes(p, kBaseEncoding)) {
      // 常量写错了：这里只能崩，别静默算出错误结果
      throw hicar7::common::RangeError("Ed25519 基点编码解码失败（实现错误）");
    }
    return p;
  }();
  return b;
}

// ------------------------------------------------------------------ 标量（mod L）

// L = 2^252 + 27742317777372353535851937790883648493（小端字节）
const std::uint8_t kLbytes[32] = {0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58,
                                  0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                                  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10};

struct L { // L 的 8 个 32 位 limb
  std::uint32_t w[8];
};

const L& order() {
  static const L l = [] {
    L out{};
    for (int i = 0; i < 8; ++i) {
      out.w[i] = static_cast<std::uint32_t>(kLbytes[i * 4]) |
                 (static_cast<std::uint32_t>(kLbytes[i * 4 + 1]) << 8) |
                 (static_cast<std::uint32_t>(kLbytes[i * 4 + 2]) << 16) |
                 (static_cast<std::uint32_t>(kLbytes[i * 4 + 3]) << 24);
    }
    return out;
  }();
  return l;
}

/** S 是否规范：按小端无符号与 L 比较，必须 < L。 */
bool scalar_is_canonical(const std::uint8_t s[32]) {
  const L& l = order();
  for (int i = 7; i >= 0; --i) {
    const std::uint32_t v = static_cast<std::uint32_t>(s[i * 4]) |
                            (static_cast<std::uint32_t>(s[i * 4 + 1]) << 8) |
                            (static_cast<std::uint32_t>(s[i * 4 + 2]) << 16) |
                            (static_cast<std::uint32_t>(s[i * 4 + 3]) << 24);
    if (v < l.w[i]) return true;
    if (v > l.w[i]) return false;
  }
  return false; // 等于 L：非规范
}

/** x（16 limb，512 位）mod L，结果写回 x 的低 8 limb。使用二进制长除法的移位减法。 */
void reduce_512(std::uint32_t x[16]) {
  const L& l = order();
  // 商最多 260 位（512 - 252）
  for (int bit = 259; bit >= 0; --bit) {
    const int limb_shift = bit / 32;
    const int bit_shift = bit % 32;
    std::uint32_t y[16];
    std::memset(y, 0, sizeof(y));
    for (int i = 0; i < 8; ++i) {
      const std::uint64_t v = static_cast<std::uint64_t>(l.w[i]) << bit_shift;
      const int at = i + limb_shift;
      if (at < 16) {
        y[at] |= static_cast<std::uint32_t>(v);
        if (at + 1 < 16) y[at + 1] |= static_cast<std::uint32_t>(v >> 32);
      }
    }
    // x >= y ?
    bool ge = true;
    for (int i = 15; i >= 0; --i) {
      if (x[i] > y[i]) {
        ge = true;
        break;
      }
      if (x[i] < y[i]) {
        ge = false;
        break;
      }
      if (i == 0) ge = true; // 相等
    }
    if (!ge) continue;
    // x -= y
    std::uint64_t borrow = 0;
    for (int i = 0; i < 16; ++i) {
      const std::uint64_t sub = static_cast<std::uint64_t>(y[i]) + borrow;
      const std::uint64_t cur = static_cast<std::uint64_t>(x[i]);
      x[i] = static_cast<std::uint32_t>(cur - sub);
      borrow = (cur < sub) ? 1 : 0;
    }
  }
}

void scalar_from_bytes(std::uint32_t out[8], const std::uint8_t s[32]) {
  for (int i = 0; i < 8; ++i) {
    out[i] = static_cast<std::uint32_t>(s[i * 4]) | (static_cast<std::uint32_t>(s[i * 4 + 1]) << 8) |
             (static_cast<std::uint32_t>(s[i * 4 + 2]) << 16) |
             (static_cast<std::uint32_t>(s[i * 4 + 3]) << 24);
  }
}

void scalar_to_bytes(std::uint8_t s[32], const std::uint32_t in[8]) {
  for (int i = 0; i < 8; ++i) {
    s[i * 4] = static_cast<std::uint8_t>(in[i]);
    s[i * 4 + 1] = static_cast<std::uint8_t>(in[i] >> 8);
    s[i * 4 + 2] = static_cast<std::uint8_t>(in[i] >> 16);
    s[i * 4 + 3] = static_cast<std::uint8_t>(in[i] >> 24);
  }
}

/** 64 字节小端 → mod L → 32 字节。 */
void sc_reduce32(std::uint8_t out[32], const std::uint8_t in[64]) {
  std::uint32_t x[16];
  for (int i = 0; i < 16; ++i) {
    x[i] = static_cast<std::uint32_t>(in[i * 4]) | (static_cast<std::uint32_t>(in[i * 4 + 1]) << 8) |
           (static_cast<std::uint32_t>(in[i * 4 + 2]) << 16) |
           (static_cast<std::uint32_t>(in[i * 4 + 3]) << 24);
  }
  reduce_512(x);
  scalar_to_bytes(out, x);
}

/** out = (a * b + c) mod L，三个入参都是 32 字节小端（a、b、c 各自可 ≥ L）。 */
void sc_muladd(std::uint8_t out[32], const std::uint8_t a[32], const std::uint8_t b[32],
               const std::uint8_t c[32]) {
  std::uint32_t av[8], bv[8], cv[8];
  scalar_from_bytes(av, a);
  scalar_from_bytes(bv, b);
  scalar_from_bytes(cv, c);

  std::uint32_t prod[16];
  std::memset(prod, 0, sizeof(prod));
  for (int i = 0; i < 8; ++i) {
    std::uint64_t carry = 0;
    for (int j = 0; j < 8; ++j) {
      const std::uint64_t cur = static_cast<std::uint64_t>(prod[i + j]) +
                                static_cast<std::uint64_t>(av[i]) * bv[j] + carry;
      prod[i + j] = static_cast<std::uint32_t>(cur);
      carry = cur >> 32;
    }
    int k = i + 8;
    while (carry != 0 && k < 16) {
      const std::uint64_t cur = static_cast<std::uint64_t>(prod[k]) + carry;
      prod[k] = static_cast<std::uint32_t>(cur);
      carry = cur >> 32;
      ++k;
    }
  }
  // + c
  std::uint64_t carry = 0;
  for (int i = 0; i < 8; ++i) {
    const std::uint64_t cur = static_cast<std::uint64_t>(prod[i]) + cv[i] + carry;
    prod[i] = static_cast<std::uint32_t>(cur);
    carry = cur >> 32;
  }
  for (int i = 8; i < 16 && carry != 0; ++i) {
    const std::uint64_t cur = static_cast<std::uint64_t>(prod[i]) + carry;
    prod[i] = static_cast<std::uint32_t>(cur);
    carry = cur >> 32;
  }
  reduce_512(prod);
  scalar_to_bytes(out, prod);
}

/** 把若干段拼起来做一次 SHA-512（消息都很短，拼接最简单也最不容易错）。 */
void sha512_concat(std::uint8_t out[64], const std::uint8_t* a, std::size_t alen,
                   const std::uint8_t* b, std::size_t blen, const std::uint8_t* c, std::size_t clen) {
  std::vector<std::uint8_t> buf;
  buf.reserve(alen + blen + clen);
  if (alen) buf.insert(buf.end(), a, a + alen);
  if (blen) buf.insert(buf.end(), b, b + blen);
  if (clen) buf.insert(buf.end(), c, c + clen);
  Sha512::hash_to(buf.data(), buf.size(), out);
}

} // namespace

// ------------------------------------------------------------------ 对外接口

void Ed25519::public_key(std::uint8_t out[PUBLIC_KEY_BYTES], const std::uint8_t seed[SEED_BYTES]) {
  std::uint8_t h[64];
  Sha512::hash_to(seed, 32, h);
  h[0] &= 248;
  h[31] &= 127;
  h[31] |= 64;

  Ge a_point;
  ge_scalarmult(a_point, base_point(), h);
  ge_tobytes(out, a_point);
}

void Ed25519::sign(std::uint8_t out[SIGNATURE_BYTES], const std::uint8_t seed[SEED_BYTES],
                   const std::uint8_t* msg, std::size_t msg_len) {
  std::uint8_t h[64];
  Sha512::hash_to(seed, 32, h);
  const std::uint8_t prefix[32] = {h[32], h[33], h[34], h[35], h[36], h[37], h[38], h[39],
                                   h[40], h[41], h[42], h[43], h[44], h[45], h[46], h[47],
                                   h[48], h[49], h[50], h[51], h[52], h[53], h[54], h[55],
                                   h[56], h[57], h[58], h[59], h[60], h[61], h[62], h[63]};
  std::uint8_t a_scalar[32];
  std::memcpy(a_scalar, h, 32);
  a_scalar[0] &= 248;
  a_scalar[31] &= 127;
  a_scalar[31] |= 64;

  Ge a_point;
  ge_scalarmult(a_point, base_point(), a_scalar); // 注意：clamp 后的 h 就是私钥标量
  std::uint8_t a_enc[32];
  ge_tobytes(a_enc, a_point);

  // r = SHA512(prefix ‖ M) mod L
  std::uint8_t rh[64];
  sha512_concat(rh, prefix, 32, msg, msg_len, nullptr, 0);
  std::uint8_t r[32];
  sc_reduce32(r, rh);

  Ge r_point;
  ge_scalarmult(r_point, base_point(), r);
  std::uint8_t r_enc[32];
  ge_tobytes(r_enc, r_point);

  // k = SHA512(R ‖ A ‖ M) mod L
  std::uint8_t kh[64];
  sha512_concat(kh, r_enc, 32, a_enc, 32, msg, msg_len);
  std::uint8_t k[32];
  sc_reduce32(k, kh);

  // S = (k*a + r) mod L
  std::uint8_t s[32];
  sc_muladd(s, k, a_scalar, r);

  std::memcpy(out, r_enc, 32);
  std::memcpy(out + 32, s, 32);
}

bool Ed25519::verify(const std::uint8_t pub[PUBLIC_KEY_BYTES], const std::uint8_t* msg,
                     std::size_t msg_len, const std::uint8_t sig[SIGNATURE_BYTES]) {
  if (!scalar_is_canonical(sig + 32)) return false;

  Ge a_point, r_point;
  if (!ge_frombytes(a_point, pub)) return false;
  if (!ge_frombytes(r_point, sig)) return false;

  std::uint8_t kh[64];
  sha512_concat(kh, sig, 32, pub, 32, msg, msg_len);
  std::uint8_t k[32];
  sc_reduce32(k, kh);

  Ge sb, ka, neg_ka, lhs;
  ge_scalarmult(sb, base_point(), sig + 32);
  ge_scalarmult(ka, a_point, k);
  ge_neg(neg_ka, ka);
  ge_add(lhs, sb, neg_ka);

  std::uint8_t enc[32];
  ge_tobytes(enc, lhs);
  return std::memcmp(enc, sig, 32) == 0;
}

} // namespace hicar7::auth
