// SPDX-License-Identifier: GPL-3.0-only
// SHA-256（FIPS 180-4）与 HMAC-SHA256（RFC 2104）的自带实现。
#include "common/sha256.h"

#include "common/error.h"

#include <array>
#include <cstring>

namespace hicar7::common {
namespace {

constexpr std::uint32_t K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u,
    0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu,
    0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu,
    0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
    0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u,
    0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u,
    0xc67178f2u,
};

inline std::uint32_t rotr(std::uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

void compress(std::array<std::uint32_t, 8>& h, const std::uint8_t block[64]) {
  std::uint32_t w[64];
  for (int i = 0; i < 16; ++i) {
    w[i] = (static_cast<std::uint32_t>(block[i * 4]) << 24) |
           (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16) |
           (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8) |
           static_cast<std::uint32_t>(block[i * 4 + 3]);
  }
  for (int i = 16; i < 64; ++i) {
    const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
    const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
  std::uint32_t e = h[4], f = h[5], g = h[6], k = h[7];
  for (int i = 0; i < 64; ++i) {
    const std::uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
    const std::uint32_t ch = (e & f) ^ (~e & g);
    const std::uint32_t t1 = k + s1 + ch + K[i] + w[i];
    const std::uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
    const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
    const std::uint32_t t2 = s0 + maj;
    k = g;
    g = f;
    f = e;
    e = d + t1;
    d = c;
    c = b;
    b = a;
    a = t1 + t2;
  }
  h[0] += a;
  h[1] += b;
  h[2] += c;
  h[3] += d;
  h[4] += e;
  h[5] += f;
  h[6] += g;
  h[7] += k;
}

} // namespace

Bytes Sha256::hash(const std::uint8_t* data, std::size_t size) {
  std::array<std::uint32_t, 8> h = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                                    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
  const std::uint64_t bit_length = static_cast<std::uint64_t>(size) * 8u;

  std::size_t offset = 0;
  std::uint8_t block[64];
  while (size - offset >= 64) {
    compress(h, data + offset);
    offset += 64;
  }

  std::size_t rest = size - offset;
  std::memset(block, 0, sizeof(block));
  if (rest > 0) std::memcpy(block, data + offset, rest);
  block[rest] = 0x80;
  if (rest >= 56) {
    compress(h, block);
    std::memset(block, 0, sizeof(block));
  }
  for (int i = 0; i < 8; ++i) {
    block[56 + i] = static_cast<std::uint8_t>(bit_length >> (56 - 8 * i));
  }
  compress(h, block);

  Bytes out(DIGEST_BYTES);
  for (int i = 0; i < 8; ++i) {
    out[static_cast<std::size_t>(i) * 4] = static_cast<std::uint8_t>(h[static_cast<std::size_t>(i)] >> 24);
    out[static_cast<std::size_t>(i) * 4 + 1] = static_cast<std::uint8_t>(h[static_cast<std::size_t>(i)] >> 16);
    out[static_cast<std::size_t>(i) * 4 + 2] = static_cast<std::uint8_t>(h[static_cast<std::size_t>(i)] >> 8);
    out[static_cast<std::size_t>(i) * 4 + 3] = static_cast<std::uint8_t>(h[static_cast<std::size_t>(i)]);
  }
  return out;
}

Bytes Sha256::hmac(const std::uint8_t* key, std::size_t key_size, const std::uint8_t* data,
                   std::size_t data_size) {
  std::array<std::uint8_t, BLOCK_BYTES> padded{};
  if (key_size > BLOCK_BYTES) {
    const Bytes hashed = hash(key, key_size);
    std::memcpy(padded.data(), hashed.data(), hashed.size());
  } else if (key_size > 0) {
    std::memcpy(padded.data(), key, key_size);
  }

  std::array<std::uint8_t, BLOCK_BYTES> ipad{};
  std::array<std::uint8_t, BLOCK_BYTES> opad{};
  for (std::size_t i = 0; i < BLOCK_BYTES; ++i) {
    ipad[i] = static_cast<std::uint8_t>(padded[i] ^ 0x36u);
    opad[i] = static_cast<std::uint8_t>(padded[i] ^ 0x5Cu);
  }

  Bytes inner;
  inner.reserve(BLOCK_BYTES + data_size);
  inner.insert(inner.end(), ipad.begin(), ipad.end());
  inner.insert(inner.end(), data, data + data_size);
  const Bytes inner_hash = hash(inner.data(), inner.size());

  Bytes outer;
  outer.reserve(BLOCK_BYTES + inner_hash.size());
  outer.insert(outer.end(), opad.begin(), opad.end());
  outer.insert(outer.end(), inner_hash.begin(), inner_hash.end());
  return hash(outer.data(), outer.size());
}

} // namespace hicar7::common
