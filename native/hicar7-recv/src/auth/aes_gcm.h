// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/auth/crypto/AuthCrypto.kt（AesGcm）与
// core/auth/hichain/KeyAgreement.kt（encryptPayload/decryptPayload、padded16、draw）。
//
// AES-128-GCM：
//   encrypt(key, nonce, aad, plain) → 密文 || 16 字节标签（**不含 nonce**，与上游一致）
//   decrypt(key, nonce, aad, cipher||tag) → 明文；标签不符/长度不足返回 nullopt
// 载荷封装（KeyAgreement 用）：
//   encrypt_payload(key, plain, aad, random) → 12 字节随机 nonce || 密文 || 标签
//   decrypt_payload(key, payload, aad, max_plain) → 明文；过短、标签不符或明文超长返回 nullopt
#pragma once

#include <cstddef>
#include <optional>

#include "auth/random.h"
#include "common/bytes.h"

namespace hicar7::auth {

struct AesGcm {
  static constexpr std::size_t KEY_BYTES = 16;
  static constexpr std::size_t NONCE_BYTES = 12;
  static constexpr std::size_t TAG_BYTES = 16;

  static common::Bytes encrypt(const common::Bytes& key, const common::Bytes& nonce,
                               const common::Bytes& aad, const common::Bytes& plain);

  // cipher_and_tag = 密文 || 16 字节标签
  static std::optional<common::Bytes> decrypt(const common::Bytes& key, const common::Bytes& nonce,
                                              const common::Bytes& aad,
                                              const common::Bytes& cipher_and_tag);
};

// KeyAgreement.kt:92-95：nonce 由随机源给出，输出 nonce || 密文 || 标签。
common::Bytes encrypt_payload(const common::Bytes& key, const common::Bytes& plain,
                              const common::Bytes& aad, RandomSource& random);

// KeyAgreement.kt:98-103：明文超过 max_plain 时返回 nullopt（先解密长度再判）。
std::optional<common::Bytes> decrypt_payload(const common::Bytes& key, const common::Bytes& payload,
                                             const common::Bytes& aad, std::size_t max_plain);

// KeyAgreement.kt:89：不足 16 字节的挑战值补零到 16。
common::Bytes padded16(const common::Bytes& in);

} // namespace hicar7::auth
