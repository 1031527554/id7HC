// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/auth/crypto/AuthCrypto.kt（AesGcm）、
// core/auth/hichain/KeyAgreement.kt（encryptPayload/decryptPayload）。
#include "auth/aes_gcm.h"

#include "common/aes.h"
#include "common/error.h"

#include <array>
#include <cstring>

namespace hicar7::auth {
namespace {

using common::Bytes;

// GF(2^128) 乘法（GCM 的 GHASH）：X、H 都是 16 字节大端位串，
// 约化多项式 x^128 + x^7 + x^2 + x + 1（右移后异或 0xE1）。
void gf_mul(const std::uint8_t* x, const std::uint8_t* h, std::uint8_t* out) {
  std::uint8_t z[16] = {0};
  std::uint8_t v[16];
  std::memcpy(v, h, 16);
  for (int i = 0; i < 128; ++i) {
    const int byte = i / 8;
    const int bit = 7 - (i % 8);
    if ((x[byte] >> bit) & 1u) {
      for (int j = 0; j < 16; ++j) z[j] ^= v[j];
    }
    const bool lsb = (v[15] & 1u) != 0;
    for (int j = 15; j > 0; --j) {
      v[j] = static_cast<std::uint8_t>((v[j] >> 1) | ((v[j - 1] & 1u) << 7));
    }
    v[0] >>= 1;
    if (lsb) v[0] ^= 0xE1u;
  }
  std::memcpy(out, z, 16);
}

// GHASH：Y = (Y ^ block) * H
void ghash_update(std::uint8_t* y, const std::uint8_t* h, const std::uint8_t* block) {
  std::uint8_t tmp[16];
  for (int i = 0; i < 16; ++i) tmp[i] = static_cast<std::uint8_t>(y[i] ^ block[i]);
  gf_mul(tmp, h, y);
}

void ghash_bytes(std::uint8_t* y, const std::uint8_t* h, const std::uint8_t* data, std::size_t size) {
  std::size_t i = 0;
  while (i + 16 <= size) {
    ghash_update(y, h, data + i);
    i += 16;
  }
  if (i < size) {
    std::uint8_t last[16] = {0};
    std::memcpy(last, data + i, size - i);
    ghash_update(y, h, last);
  }
}

void inc32(std::uint8_t* counter) {
  for (int i = 15; i >= 12; --i) {
    if (++counter[i] != 0) break;
  }
}

void put_u64_be(std::uint8_t* out, std::uint64_t v) {
  for (int i = 0; i < 8; ++i) out[i] = static_cast<std::uint8_t>(v >> (56 - 8 * i));
}

// 计算 GCM 的认证标签（J0 的 AES 输出 异或 GHASH）
void compute_tag(const common::Aes128& aes, const std::uint8_t* nonce, const std::uint8_t* aad,
                 std::size_t aad_size, const std::uint8_t* cipher, std::size_t cipher_size,
                 std::uint8_t* tag_out) {
  std::uint8_t h[16] = {0};
  std::uint8_t zero[16] = {0};
  aes.encrypt_block(zero, h);

  std::uint8_t y[16] = {0};
  ghash_bytes(y, h, aad, aad_size);
  ghash_bytes(y, h, cipher, cipher_size);
  std::uint8_t lens[16];
  put_u64_be(lens, static_cast<std::uint64_t>(aad_size) * 8u);
  put_u64_be(lens + 8, static_cast<std::uint64_t>(cipher_size) * 8u);
  ghash_update(y, h, lens);

  std::uint8_t j0[16] = {0};
  std::memcpy(j0, nonce, 12);
  j0[15] = 1;
  std::uint8_t ek0[16];
  aes.encrypt_block(j0, ek0);
  for (int i = 0; i < 16; ++i) tag_out[i] = static_cast<std::uint8_t>(ek0[i] ^ y[i]);
}

void ctr_xor(const common::Aes128& aes, const std::uint8_t* nonce, const std::uint8_t* in,
             std::size_t size, std::uint8_t* out) {
  std::uint8_t counter[16] = {0};
  std::memcpy(counter, nonce, 12);
  counter[15] = 1;
  std::uint8_t keystream[16];
  std::size_t at = 0;
  while (at < size) {
    inc32(counter);
    aes.encrypt_block(counter, keystream);
    const std::size_t take = (size - at < 16) ? (size - at) : 16;
    for (std::size_t i = 0; i < take; ++i) out[at + i] = static_cast<std::uint8_t>(in[at + i] ^ keystream[i]);
    at += take;
  }
}

bool tags_equal(const std::uint8_t* a, const std::uint8_t* b) {
  std::uint8_t diff = 0;
  for (int i = 0; i < 16; ++i) diff = static_cast<std::uint8_t>(diff | (a[i] ^ b[i]));
  return diff == 0;
}

void require_length(const Bytes& v, std::size_t want, const char* what) {
  if (v.size() != want) {
    throw common::RangeError(std::string(what) + " 长度必须是 " + std::to_string(want) +
                             "，实际 " + std::to_string(v.size()));
  }
}

} // namespace

Bytes AesGcm::encrypt(const Bytes& key, const Bytes& nonce, const Bytes& aad, const Bytes& plain) {
  require_length(key, KEY_BYTES, "GCM key");
  require_length(nonce, NONCE_BYTES, "GCM nonce");
  const common::Aes128 aes(key.data(), key.size());

  Bytes out(plain.size() + TAG_BYTES);
  ctr_xor(aes, nonce.data(), plain.data(), plain.size(), out.data());
  compute_tag(aes, nonce.data(), aad.data(), aad.size(), out.data(), plain.size(),
              out.data() + plain.size());
  return out;
}

std::optional<Bytes> AesGcm::decrypt(const Bytes& key, const Bytes& nonce, const Bytes& aad,
                                     const Bytes& cipher_and_tag) {
  if (key.size() != KEY_BYTES || nonce.size() != NONCE_BYTES) return std::nullopt;
  if (cipher_and_tag.size() < TAG_BYTES) return std::nullopt;
  const std::size_t cipher_size = cipher_and_tag.size() - TAG_BYTES;
  const common::Aes128 aes(key.data(), key.size());

  std::uint8_t tag[16];
  compute_tag(aes, nonce.data(), aad.data(), aad.size(), cipher_and_tag.data(), cipher_size, tag);
  if (!tags_equal(tag, cipher_and_tag.data() + cipher_size)) return std::nullopt;

  Bytes plain(cipher_size);
  if (cipher_size > 0) ctr_xor(aes, nonce.data(), cipher_and_tag.data(), cipher_size, plain.data());
  return plain;
}

Bytes encrypt_payload(const Bytes& key, const Bytes& plain, const Bytes& aad, RandomSource& random) {
  const Bytes nonce = random.next(AesGcm::NONCE_BYTES);
  const Bytes body = AesGcm::encrypt(key, nonce, aad, plain);
  Bytes out;
  out.reserve(nonce.size() + body.size());
  out.insert(out.end(), nonce.begin(), nonce.end());
  out.insert(out.end(), body.begin(), body.end());
  return out;
}

std::optional<Bytes> decrypt_payload(const Bytes& key, const Bytes& payload, const Bytes& aad,
                                     std::size_t max_plain) {
  constexpr std::size_t kOverhead = AesGcm::NONCE_BYTES + AesGcm::TAG_BYTES;
  if (payload.size() < kOverhead) return std::nullopt;
  const std::size_t cipher_size = payload.size() - kOverhead;
  // KeyAgreement.kt:102：明文超过 maxPlain 直接拒绝（长度等价于密文长度）
  if (cipher_size > max_plain) return std::nullopt;
  Bytes nonce(payload.begin(), payload.begin() + static_cast<std::ptrdiff_t>(AesGcm::NONCE_BYTES));
  Bytes body(payload.begin() + static_cast<std::ptrdiff_t>(AesGcm::NONCE_BYTES), payload.end());
  return AesGcm::decrypt(key, nonce, aad, body);
}

// KeyAgreement.kt:89：不足 16 字节的挑战值补零到 16。
Bytes padded16(const Bytes& in) {
  Bytes out = in;
  if (out.size() < 16) out.resize(16, 0);
  return out;
}

} // namespace hicar7::auth
