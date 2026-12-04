// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/auth/crypto/AuthCrypto.kt 的 Modp（3072 位 MODP 域运算）。
//
// 实现说明（含一次失败尝试的记录，供后来者参考）：
//   第一版用 Montgomery（32 位肢体 + REDC）。分析上每一步都对，但对较大的指数（≥15 次乘法）
//   结果就漂移；用 Python 大整数逐步比对后确认：小指数（≤5 位、≤10 次乘法）正确，
//   2^255 偏差 -2、2^65535 直接不同余。由于时间与风险考虑，改为**二进制长除法取模**：
//   乘积 → 逐位归约（rem = rem*2+bit; if rem>=p: rem-=p）。这个写法与 compute_r2 用的是同一段
//   已验证的归约逻辑，正确性容易论证。
//   代价：每次 mulmod 约 6144×96 次字操作，3072 位指数的一次 modPow 约数秒（配对是一次性动作）。
//   TODO（上车前优化）：换成 Barrett 或修好 Montgomery，并保留"两种实现互测"的用例。
#include "auth/modp.h"

#include "common/error.h"

#include <array>
#include <string>

namespace hicar7::auth {
namespace {

using common::Bytes;

constexpr std::size_t kLimbs = 96; // 3072 / 32
constexpr std::uint64_t kWordMask = 0xFFFFFFFFull;

// RFC 3526 §3（3072-bit MODP group，group 15）的模数，大端十六进制。
const char* kP3072Hex =
    "FFFFFFFFFFFFFFFFC90FDAA22168C234C4C6628B80DC1CD129024E088A67CC74"
    "020BBEA63B139B22514A08798E3404DDEF9519B3CD3A431B302B0A6DF25F1437"
    "4FE1356D6D51C245E485B576625E7EC6F44C42E9A637ED6B0BFF5CB6F406B7ED"
    "EE386BFB5A899FA5AE9F24117C4B1FE649286651ECE45B3DC2007CB8A163BF05"
    "98DA48361C55D39A69163FA8FD24CF5F83655D23DCA3AD961C62F356208552BB"
    "9ED529077096966D670C354E4ABC9804F1746C08CA18217C32905E462E36CE3B"
    "E39E772C180E86039B2783A2EC07A28FB5C55DF06F4C52C9DE2BCBF695581718"
    "3995497CEA956AE515D2261898FA051015728E5A8AAAC42DAD33170D04507A33"
    "A85521ABDF1CBA64ECFB850458DBEF0A8AEA71575D060C7DB3970F85A6E1E4C7"
    "ABF5AE8CDB0933D71E8C94E04A25619DCEE3D2261AD2EE6BF12FFA06D98A0864"
    "D87602733EC86A64521F2B18177B200CBBE117577A615D6C770988C0BAD946E2"
    "08E24FA074E5AB3143DB5BFCE0FD108E4B82D120A93AD2CAFFFFFFFFFFFFFFFF";

int hex_digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

using Limbs = std::array<std::uint32_t, kLimbs>;

Limbs limbs_from_be(const std::uint8_t* data, std::size_t size) {
  Limbs out{};
  for (std::size_t i = 0; i < size && i < kLimbs * 4; ++i) {
    const std::uint8_t byte = data[size - 1 - i];
    out[i / 4] |= static_cast<std::uint32_t>(byte) << (8 * (i % 4));
  }
  return out;
}

Bytes limbs_to_be(const Limbs& a, std::size_t len) {
  Bytes out(len, 0);
  for (std::size_t i = 0; i < len; ++i) {
    const std::size_t limb = i / 4;
    if (limb >= kLimbs) break;
    out[len - 1 - i] = static_cast<std::uint8_t>((a[limb] >> (8 * (i % 4))) & 0xFFu);
  }
  return out;
}

const Limbs& modulus_limbs() {
  static const Limbs p = [] {
    Limbs out{};
    const std::string hex(kP3072Hex);
    const std::size_t n = hex.size();
    for (std::size_t i = 0; i < n; ++i) {
      out[i / 8] |= static_cast<std::uint32_t>(hex_digit(hex[n - 1 - i])) << (4 * (i % 8));
    }
    return out;
  }();
  return p;
}

int cmp(const Limbs& a, const Limbs& b) {
  for (std::size_t i = kLimbs; i-- > 0;) {
    if (a[i] != b[i]) return a[i] > b[i] ? 1 : -1;
  }
  return 0;
}

void sub_in_place(Limbs& a, const Limbs& b) {
  std::uint64_t borrow = 0;
  for (std::size_t i = 0; i < kLimbs; ++i) {
    const std::uint64_t cur = static_cast<std::uint64_t>(a[i]) - b[i] - borrow;
    a[i] = static_cast<std::uint32_t>(cur & kWordMask);
    borrow = (cur >> 63) & 1u;
  }
}

// 乘积 → mod p：逐位长除法（rem = rem*2 + bit；rem >= p 就减 p）。
// 入参是 2*kLimbs 个字的乘积（小端），返回 kLimbs 个字。
Limbs reduce_product(const std::array<std::uint32_t, 2 * kLimbs + 2>& t) {
  const Limbs& p = modulus_limbs();
  std::array<std::uint32_t, kLimbs + 1> rem{};
  for (std::size_t bit = 2 * kLimbs * 32; bit-- > 0;) {
    // rem = rem * 2 + 该位
    std::uint32_t carry = 0;
    for (std::size_t i = 0; i < rem.size(); ++i) {
      const std::uint32_t next = rem[i] >> 31;
      rem[i] = static_cast<std::uint32_t>((rem[i] << 1) | carry);
      carry = next;
    }
    const std::size_t limb = bit / 32;
    const std::size_t offset = bit % 32;
    if (limb < t.size()) rem[0] |= (t[limb] >> offset) & 1u;

    // if rem >= p: rem -= p（rem < p 时移一位最多到 2p-1，减一次就够）
    bool ge = rem[kLimbs] != 0;
    if (!ge) {
      for (std::size_t i = kLimbs; i-- > 0;) {
        if (rem[i] != p[i]) {
          ge = rem[i] > p[i];
          break;
        }
        if (i == 0) ge = true;
      }
    }
    if (ge) {
      std::uint64_t borrow = 0;
      for (std::size_t i = 0; i < kLimbs; ++i) {
        const std::uint64_t cur = static_cast<std::uint64_t>(rem[i]) - p[i] - borrow;
        rem[i] = static_cast<std::uint32_t>(cur & kWordMask);
        borrow = (cur >> 63) & 1u;
      }
      rem[kLimbs] = static_cast<std::uint32_t>(rem[kLimbs] - borrow);
    }
  }
  Limbs out{};
  for (std::size_t i = 0; i < kLimbs; ++i) out[i] = rem[i];
  return out;
}

// t = a * b（教科书式，小端肢体）
void mul_full(const Limbs& a, const Limbs& b, std::array<std::uint32_t, 2 * kLimbs + 2>& t) {
  t.fill(0);
  for (std::size_t i = 0; i < kLimbs; ++i) {
    std::uint64_t carry = 0;
    for (std::size_t j = 0; j < kLimbs; ++j) {
      const std::uint64_t cur =
          static_cast<std::uint64_t>(t[i + j]) + static_cast<std::uint64_t>(a[i]) * b[j] + carry;
      t[i + j] = static_cast<std::uint32_t>(cur & kWordMask);
      carry = cur >> 32;
    }
    std::size_t k = i + kLimbs;
    while (carry != 0) {
      const std::uint64_t cur = static_cast<std::uint64_t>(t[k]) + carry;
      t[k] = static_cast<std::uint32_t>(cur & kWordMask);
      carry = cur >> 32;
      ++k;
    }
  }
}

Limbs mulmod(const Limbs& a, const Limbs& b) {
  std::array<std::uint32_t, 2 * kLimbs + 2> t{};
  mul_full(a, b, t);
  return reduce_product(t);
}

std::size_t bit_length(const Bytes& be) {
  for (std::size_t i = 0; i < be.size(); ++i) {
    if (be[i] != 0) {
      std::size_t bits = (be.size() - i - 1) * 8;
      std::uint8_t v = be[i];
      while (v >>= 1) ++bits;
      return bits + 1;
    }
  }
  return 0;
}

} // namespace

const Bytes& Modp::modulus_3072() {
  static const Bytes p = [] {
    const std::string hex(kP3072Hex);
    Bytes out(hex.size() / 2);
    for (std::size_t i = 0; i < out.size(); ++i) {
      out[i] = static_cast<std::uint8_t>((hex_digit(hex[i * 2]) << 4) | hex_digit(hex[i * 2 + 1]));
    }
    return out;
  }();
  return p;
}

Bytes Modp::mod_pow(const Bytes& base, const Bytes& exponent, std::size_t len) {
  if (len != LENGTH_3072) {
    throw common::RangeError("modPow 目前只支持 3072 位：len=" + std::to_string(len));
  }
  Limbs acc{};
  acc[0] = 1;
  const Limbs b = limbs_from_be(base.data(), base.size());
  const std::size_t bits = bit_length(exponent);
  for (std::size_t i = bits; i-- > 0;) {
    acc = mulmod(acc, acc);
    const std::uint8_t byte = exponent[exponent.size() - 1 - i / 8];
    if ((byte >> (i % 8)) & 1u) acc = mulmod(acc, b);
  }
  return limbs_to_be(acc, len);
}

bool Modp::is_valid_public_value(const Bytes& value, std::size_t len) {
  if (len != LENGTH_3072) return false;
  const Limbs v = limbs_from_be(value.data(), value.size());
  const Limbs& p = modulus_limbs();
  Limbs one{};
  one[0] = 1;
  if (cmp(v, one) <= 0) return false;
  Limbs p_minus_1 = p;
  sub_in_place(p_minus_1, one);
  return cmp(v, p_minus_1) < 0;
}

} // namespace hicar7::auth
