// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/crypto/AesCfb.kt。
#include "common/aes_cfb.h"

#include "common/aes.h"
#include "common/error.h"

#include <cstring>
#include <string>

namespace hicar7::common {
namespace {

void require_key_iv(std::size_t key_size, std::size_t iv_size) {
  if (key_size != AesCfb::KEY_BYTES) {
    throw RangeError("AES-128 密钥应为 " + std::to_string(AesCfb::KEY_BYTES) +
                     " 字节: " + std::to_string(key_size));
  }
  if (iv_size != AesCfb::IV_BYTES) {
    throw RangeError("IV 应为 " + std::to_string(AesCfb::IV_BYTES) + " 字节: " +
                     std::to_string(iv_size));
  }
}

Bytes run(bool encrypting, const std::uint8_t* key, std::size_t key_size, const std::uint8_t* iv,
          std::size_t iv_size, const std::uint8_t* data, std::size_t data_size) {
  require_key_iv(key_size, iv_size);
  if (data_size == 0) return Bytes();

  const Aes128 aes(key, key_size);
  Bytes out(data_size);
  std::uint8_t feedback[Aes128::BLOCK_BYTES];
  std::memcpy(feedback, iv, AesCfb::IV_BYTES);

  std::size_t off = 0;
  while (off < data_size) {
    std::uint8_t keystream[Aes128::BLOCK_BYTES];
    aes.encrypt_block(feedback, keystream);
    const std::size_t n = (data_size - off < Aes128::BLOCK_BYTES) ? (data_size - off) : Aes128::BLOCK_BYTES;
    for (std::size_t i = 0; i < n; ++i) {
      out[off + i] = static_cast<std::uint8_t>(data[off + i] ^ keystream[i]);
    }
    if (n == Aes128::BLOCK_BYTES) {
      // 反馈寄存器装的是**密文**：加密时是刚写出的输出，解密时是输入。
      std::memcpy(feedback, encrypting ? (out.data() + off) : (data + off), Aes128::BLOCK_BYTES);
    }
    off += n;
  }
  return out;
}

} // namespace

Bytes AesCfb::encrypt(const std::uint8_t* key, std::size_t key_size, const std::uint8_t* iv,
                      std::size_t iv_size, const std::uint8_t* data, std::size_t data_size) {
  return run(true, key, key_size, iv, iv_size, data, data_size);
}

Bytes AesCfb::decrypt(const std::uint8_t* key, std::size_t key_size, const std::uint8_t* iv,
                      std::size_t iv_size, const std::uint8_t* data, std::size_t data_size) {
  return run(false, key, key_size, iv, iv_size, data, data_size);
}

} // namespace hicar7::common
