// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/NearbyFrameCipher.kt。
#include "nearby/frame_cipher.h"

#include "common/aes_cfb.h"
#include "common/error.h"
#include "common/sha256.h"

#include <string>

namespace hicar7::nearby {

using hicar7::common::AesCfb;
using hicar7::common::Bytes;
using hicar7::common::NearbyKeyMaterial;
using hicar7::common::RangeError;
using hicar7::common::Sha256;

NearbyFrameCipher::NearbyFrameCipher(const NearbyKeyMaterial& keys) {
  const Bytes& a = keys.const_a();
  const Bytes& b = keys.const_b();
  const Bytes& root = keys.root_key();
  const std::size_t n = root.size();
  if (n < MIN_KEY_MATERIAL) {
    throw RangeError("nearby 密钥材料每段至少 " + std::to_string(MIN_KEY_MATERIAL) + " 字节，实际 " +
                     std::to_string(n) + " 字节");
  }
  Bytes h1(n);
  for (std::size_t i = 0; i < n; ++i) {
    h1[i] = static_cast<std::uint8_t>(a[(i + 3) % n] ^ b[i]);
  }
  derived_root_.assign(n, 0);
  for (std::size_t i = 0; i < n; ++i) {
    derived_root_[i] = static_cast<std::uint8_t>(h1[(i + n - 5) % n] ^ root[i]);
  }
  // 中间值清零（h1 只是推导用的临时量）。
  for (auto& byte : h1) byte = 0;
}

Bytes NearbyFrameCipher::frame_key(const Bytes& seed) const {
  if (seed.size() != NearbyFrame::SEED_LENGTH) {
    throw RangeError("种子应为 " + std::to_string(NearbyFrame::SEED_LENGTH) + " 字节");
  }
  return Sha256::hmac(derived_root_.data(), derived_root_.size(), seed.data(), seed.size());
}

Bytes NearbyFrameCipher::encrypt(const Bytes& plain, const Bytes& seed) const {
  const Bytes e = frame_key(seed);
  const Bytes key(e.begin(), e.begin() + 16);
  const Bytes iv(e.begin() + 16, e.begin() + 32);
  return AesCfb::encrypt(key, iv, plain);
}

Bytes NearbyFrameCipher::decrypt(const Bytes& ciphertext, const Bytes& seed) const {
  const Bytes e = frame_key(seed);
  const Bytes key(e.begin(), e.begin() + 16);
  const Bytes iv(e.begin() + 16, e.begin() + 32);
  return AesCfb::decrypt(key, iv, ciphertext);
}

NearbyFrame NearbyFrameCipher::seal(int outer_type, const Bytes& plain, const Bytes& seed) const {
  return NearbyFrame::encrypted(outer_type, encrypt(plain, seed), seed);
}

Bytes NearbyFrameCipher::open(const NearbyFrame& frame) const {
  if (!frame.is_encrypted()) return frame.payload();
  return decrypt(frame.payload(), frame.seed());
}

} // namespace hicar7::nearby
