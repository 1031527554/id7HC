// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/crypto/AesCtr.kt。
#include "common/aes_ctr.h"

#include "common/error.h"

#include <array>
#include <cstring>
#include <string>

namespace hicar7::common {
namespace {

constexpr std::size_t kBlockBytes = Aes128::BLOCK_BYTES;
// 一次生成的密钥流长度，必须是块长的整数倍（与上游一致）。
constexpr std::size_t kChunkBytes = 4096;

// 计数器按 128 位大端整数加一，溢出回绕到 0。
void increment_counter(std::uint8_t* counter) {
  for (std::size_t i = kBlockBytes; i-- > 0;) {
    const unsigned v = static_cast<unsigned>(counter[i]) + 1u;
    counter[i] = static_cast<std::uint8_t>(v);
    if (v <= 0xFFu) return;
  }
}

void require_range(std::size_t size, std::size_t offset, std::size_t length, const char* what) {
  if (length > size || offset > size - length) {
    throw RangeError(std::string(what) + "范围非法: offset=" + std::to_string(offset) +
                     " length=" + std::to_string(length) + " size=" + std::to_string(size));
  }
}

} // namespace

AesCtr::AesCtr(const std::uint8_t* key, std::size_t key_size) : aes_(key, key_size) {}

void AesCtr::transform(const std::uint8_t* iv, std::size_t iv_size, std::size_t iv_offset,
                       const std::uint8_t* input, std::size_t input_size, std::size_t in_offset,
                       std::size_t length, std::uint8_t* output, std::size_t output_size,
                       std::size_t out_offset) const {
  if (iv_size < IV_BYTES || iv_offset > iv_size - IV_BYTES) {
    throw RangeError("IV 范围非法: ivOffset=" + std::to_string(iv_offset) +
                     " size=" + std::to_string(iv_size));
  }
  require_range(input_size, in_offset, length, "输入");
  require_range(output_size, out_offset, length, "输出");
  if (length == 0) return;

  std::uint8_t counter[kBlockBytes];
  std::memcpy(counter, iv + iv_offset, IV_BYTES);

  std::array<std::uint8_t, kChunkBytes> counter_blocks{};
  std::array<std::uint8_t, kChunkBytes> keystream{};

  std::size_t done = 0;
  while (done < length) {
    const std::size_t n = (kChunkBytes < length - done) ? kChunkBytes : (length - done);
    const std::size_t blocks = (n + kBlockBytes - 1) / kBlockBytes;
    for (std::size_t b = 0; b < blocks; ++b) {
      std::memcpy(counter_blocks.data() + b * kBlockBytes, counter, kBlockBytes);
      increment_counter(counter);
    }
    for (std::size_t b = 0; b < blocks; ++b) {
      aes_.encrypt_block(counter_blocks.data() + b * kBlockBytes, keystream.data() + b * kBlockBytes);
    }
    for (std::size_t i = 0; i < n; ++i) {
      output[out_offset + done + i] =
          static_cast<std::uint8_t>(input[in_offset + done + i] ^ keystream[i]);
    }
    done += n;
  }
}

Bytes AesCtr::seal(RandomSource& random, const std::uint8_t* plain, std::size_t plain_size,
                   std::size_t offset, std::size_t length) const {
  require_range(plain_size, offset, length, "明文");
  Bytes out(IV_BYTES + length);
  random.next_bytes(out.data(), IV_BYTES);
  transform(out.data(), IV_BYTES, 0, plain, plain_size, offset, length, out.data(), out.size(),
            IV_BYTES);
  return out;
}

Bytes AesCtr::open(const std::uint8_t* sealed, std::size_t sealed_size, std::size_t offset,
                   std::size_t length) const {
  require_range(sealed_size, offset, length, "加密单元");
  if (length < IV_BYTES) {
    throw MalformedMessage("加密单元只有 " + std::to_string(length) + " 字节，不够 " +
                           std::to_string(IV_BYTES) + " 字节的 IV");
  }
  Bytes out(length - IV_BYTES);
  transform(sealed, sealed_size, offset, sealed, sealed_size, offset + IV_BYTES, out.size(),
            out.data(), out.size(), 0);
  return out;
}

} // namespace hicar7::common
