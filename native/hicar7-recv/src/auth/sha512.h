// SPDX-License-Identifier: GPL-3.0-only
// SHA-512（FIPS 180-4）。派生自 OpenHC (GPL-3.0-only) core/auth 的哈希用法：
// 上游在 JVM 上用 MessageDigest("SHA-512")（Ed25519 与 HKDF 都用它）。
//
// 车机是否有 libcrypto 要等 M0 探测，因此这里自带实现，用 FIPS 180-4 / NIST 公开向量锁住。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "common/bytes.h"

namespace hicar7::auth {

using Bytes = hicar7::common::Bytes;

struct Sha512 {
  static constexpr std::size_t DIGEST_BYTES = 64;
  static constexpr std::size_t BLOCK_BYTES = 128;

  static Bytes hash(const std::uint8_t* data, std::size_t size);
  static Bytes hash(const hicar7::common::Bytes& data) { return hash(data.data(), data.size()); }
  static Bytes hash(const std::string& text) {
    return hash(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
  }

  // 一次拿出 64 字节摘要（Ed25519 内部用，避免调用方再拷一次）。
  static void hash_to(const std::uint8_t* data, std::size_t size, std::uint8_t out[DIGEST_BYTES]);
};

} // namespace hicar7::auth
