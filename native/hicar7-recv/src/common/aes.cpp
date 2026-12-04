// SPDX-License-Identifier: GPL-3.0-only
// AES-128 分组加密核心（FIPS-197）。见 aes.h 的说明。
#include "common/aes.h"

#include <string>

namespace hicar7::common {
namespace {

// GF(2^8) 上乘 2（模 x^8 + x^4 + x^3 + x + 1）
inline std::uint8_t xtime(std::uint8_t x) {
  return static_cast<std::uint8_t>((x << 1) ^ ((x & 0x80u) ? 0x1Bu : 0x00u));
}

// GF(2^8) 乘法（用于生成 S 盒的对数表）
inline std::uint8_t gf_mul(std::uint8_t a, std::uint8_t b) {
  std::uint8_t r = 0;
  while (b != 0) {
    if (b & 1u) r = static_cast<std::uint8_t>(r ^ a);
    a = xtime(a);
    b = static_cast<std::uint8_t>(b >> 1);
  }
  return r;
}

// 旋转一个字节左移 n 位
inline std::uint8_t rotl8(std::uint8_t x, unsigned n) {
  return static_cast<std::uint8_t>((x << n) | (x >> (8 - n)));
}

// S 盒：sbox[x] = Affine(Inverse(x))，其中 Inverse(0) 记为 0。
const std::array<std::uint8_t, 256>& sbox() {
  static const std::array<std::uint8_t, 256> table = [] {
    std::array<std::uint8_t, 256> log{};
    std::array<std::uint8_t, 256> antilog{};
    std::uint8_t x = 1;
    for (int i = 0; i < 255; ++i) {
      antilog[static_cast<std::size_t>(i)] = x;
      log[static_cast<std::size_t>(x)] = static_cast<std::uint8_t>(i);
      x = gf_mul(x, 3); // 3 是 GF(2^8) 的生成元
    }
    std::array<std::uint8_t, 256> s{};
    for (int v = 0; v < 256; ++v) {
      std::uint8_t inv = 0;
      if (v != 0) {
        const int l = log[static_cast<std::size_t>(v)];
        inv = antilog[static_cast<std::size_t>((255 - l) % 255)];
      }
      s[static_cast<std::size_t>(v)] = static_cast<std::uint8_t>(
          inv ^ rotl8(inv, 1) ^ rotl8(inv, 2) ^ rotl8(inv, 3) ^ rotl8(inv, 4) ^ 0x63u);
    }
    return s;
  }();
  return table;
}

const std::array<std::uint8_t, 11>& rcon() {
  static const std::array<std::uint8_t, 11> r = {0x00, 0x01, 0x02, 0x04, 0x08, 0x10,
                                                 0x20, 0x40, 0x80, 0x1B, 0x36};
  return r;
}

inline std::uint8_t mul2(std::uint8_t x) { return xtime(x); }
inline std::uint8_t mul3(std::uint8_t x) { return static_cast<std::uint8_t>(xtime(x) ^ x); }

} // namespace

Aes128::Aes128(const std::uint8_t* key, std::size_t key_size) {
  if (key_size != KEY_BYTES) {
    throw RangeError("AES-128 密钥必须是 16 字节: " + std::to_string(key_size));
  }
  // 密钥扩展：44 个 32 位字，按字节写入 round_keys_
  std::array<std::uint8_t, 176> w{}; // w[4*i .. 4*i+3] 是第 i 个字（大端）
  for (std::size_t i = 0; i < KEY_BYTES; ++i) w[i] = key[i];
  const auto& s = sbox();
  for (std::size_t word = 4; word < 44; ++word) {
    const std::size_t base = word * 4;
    std::uint8_t t0 = w[base - 4];
    std::uint8_t t1 = w[base - 3];
    std::uint8_t t2 = w[base - 2];
    std::uint8_t t3 = w[base - 1];
    if (word % 4 == 0) {
      // RotWord + SubWord + Rcon
      const std::uint8_t r0 = t0;
      t0 = static_cast<std::uint8_t>(s[t1] ^ rcon()[word / 4]);
      t1 = s[t2];
      t2 = s[t3];
      t3 = s[r0];
    }
    w[base] = static_cast<std::uint8_t>(w[base - 16] ^ t0);
    w[base + 1] = static_cast<std::uint8_t>(w[base - 15] ^ t1);
    w[base + 2] = static_cast<std::uint8_t>(w[base - 14] ^ t2);
    w[base + 3] = static_cast<std::uint8_t>(w[base - 13] ^ t3);
  }
  round_keys_ = w;
}

void Aes128::encrypt_block(const std::uint8_t* in, std::uint8_t* out) const {
  const auto& s = sbox();
  // 状态按列优先：state[r + 4c]
  std::uint8_t st[16];
  for (std::size_t i = 0; i < 16; ++i) st[i] = static_cast<std::uint8_t>(in[i] ^ round_keys_[i]);

  for (int round = 1; round <= 10; ++round) {
    for (std::size_t i = 0; i < 16; ++i) st[i] = s[st[i]]; // SubBytes

    std::uint8_t shifted[16]; // ShiftRows：第 r 行左移 r
    for (std::size_t c = 0; c < 4; ++c) {
      for (std::size_t r = 0; r < 4; ++r) {
        shifted[r + 4 * c] = st[r + 4 * ((c + r) % 4)];
      }
    }
    for (std::size_t i = 0; i < 16; ++i) st[i] = shifted[i];

    if (round != 10) { // MixColumns
      for (std::size_t c = 0; c < 4; ++c) {
        const std::uint8_t a0 = st[4 * c];
        const std::uint8_t a1 = st[4 * c + 1];
        const std::uint8_t a2 = st[4 * c + 2];
        const std::uint8_t a3 = st[4 * c + 3];
        st[4 * c] = static_cast<std::uint8_t>(mul2(a0) ^ mul3(a1) ^ a2 ^ a3);
        st[4 * c + 1] = static_cast<std::uint8_t>(a0 ^ mul2(a1) ^ mul3(a2) ^ a3);
        st[4 * c + 2] = static_cast<std::uint8_t>(a0 ^ a1 ^ mul2(a2) ^ mul3(a3));
        st[4 * c + 3] = static_cast<std::uint8_t>(mul3(a0) ^ a1 ^ a2 ^ mul2(a3));
      }
    }

    const std::size_t rk = static_cast<std::size_t>(round) * 16; // AddRoundKey
    for (std::size_t i = 0; i < 16; ++i) st[i] = static_cast<std::uint8_t>(st[i] ^ round_keys_[rk + i]);
  }

  for (std::size_t i = 0; i < 16; ++i) out[i] = st[i];
}

} // namespace hicar7::common
