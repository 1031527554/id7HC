// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/crypto/AesCfb.kt。
//
// AES-128-CFB，反馈 128 位（NIST SP 800-38A 6.3 的 CFB128，即 JCE 的 AES/CFB/NoPadding）。
// 按流处理，任意长度都不补齐，输出与输入等长。上游用 JCE；这里用自带 AES 核心。
//
// **模式确认**：上游 AesCfb.kt 第 8-9 行明确写的是"反馈 128 位（CFB128）"，
// 因此 NIST SP 800-38A 的 CFB128 向量（F.3.13/F.3.14）可直接套用；不是 CFB8。
#pragma once

#include <cstddef>
#include <cstdint>

#include "common/bytes.h"

namespace hicar7::common {

struct AesCfb {
  static constexpr std::size_t KEY_BYTES = 16;
  static constexpr std::size_t IV_BYTES = 16;

  // 加密 / 解密。key、iv 长度不对抛 RangeError；data 为空时返回空数组。
  static Bytes encrypt(const std::uint8_t* key, std::size_t key_size, const std::uint8_t* iv,
                       std::size_t iv_size, const std::uint8_t* data, std::size_t data_size);
  static Bytes decrypt(const std::uint8_t* key, std::size_t key_size, const std::uint8_t* iv,
                       std::size_t iv_size, const std::uint8_t* data, std::size_t data_size);

  static Bytes encrypt(const Bytes& key, const Bytes& iv, const Bytes& data) {
    return encrypt(key.data(), key.size(), iv.data(), iv.size(), data.data(), data.size());
  }
  static Bytes decrypt(const Bytes& key, const Bytes& iv, const Bytes& data) {
    return decrypt(key.data(), key.size(), iv.data(), iv.size(), data.data(), data.size());
  }
};

} // namespace hicar7::common
