// SPDX-License-Identifier: GPL-3.0-only
// SHA-256（FIPS 180-4）与 HMAC-SHA256（RFC 2104）。
//
// 上游在 JVM 上用 MessageDigest("SHA-256") 与 Mac("HmacSHA256")；
// 车机侧不假定有 libcrypto（等 M0 探测），这里自带实现，用公开测试向量锁住。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "common/bytes.h"

namespace hicar7::common {

struct Sha256 {
  static constexpr std::size_t DIGEST_BYTES = 32;
  static constexpr std::size_t BLOCK_BYTES = 64;

  static Bytes hash(const std::uint8_t* data, std::size_t size);
  static Bytes hash(const Bytes& data) { return hash(data.data(), data.size()); }
  static Bytes hash(const std::string& text) {
    return hash(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
  }

  // HMAC-SHA256：key 超过一个块时先哈希，再按 ipad/opad 处理。
  static Bytes hmac(const std::uint8_t* key, std::size_t key_size, const std::uint8_t* data,
                    std::size_t data_size);
  static Bytes hmac(const Bytes& key, const Bytes& data) {
    return hmac(key.data(), key.size(), data.data(), data.size());
  }
};

} // namespace hicar7::common
