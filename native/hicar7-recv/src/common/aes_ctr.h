// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/crypto/AesCtr.kt。
//
// AES-128-CTR（NIST SP 800-38A 6.5）。
// · 计数器：初始计数器块就是 16 字节 IV；每处理一块按 128 位**大端**整体加一，溢出回绕到 0。
// · 加密与解密是同一个运算（异或密钥流），无填充、无认证标签，输出与输入等长。
// · seal/open 处理自带 IV 的加密单元：IV(16) ‖ 密文。
//
// 与上游的差异（已在 docs/porting-notes.md 记录）：上游复用实例内缓冲区，因此**非线程安全**；
// 这里每次调用用局部缓冲，实例可并发使用，输出完全相同。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "common/aes.h"
#include "common/bytes.h"

namespace hicar7::common {

// 随机字节源（对应上游注入的 java.security.SecureRandom），便于测试注入确定性序列。
class RandomSource {
public:
  virtual ~RandomSource() = default;
  virtual void next_bytes(std::uint8_t* out, std::size_t count) = 0;
};

class AesCtr {
public:
  static constexpr std::size_t KEY_BYTES = 16;
  static constexpr std::size_t IV_BYTES = 16;

  // key 必须正好 16 字节；否则抛 RangeError。
  AesCtr(const std::uint8_t* key, std::size_t key_size);
  explicit AesCtr(const Bytes& key) : AesCtr(key.data(), key.size()) {}

  // CTR 变换（加解密相同）：output[outOffset+i] = input[inOffset+i] XOR keystream[i]，
  // 密钥流从 iv[ivOffset, ivOffset+16) 这个计数器开始。
  // 输出区可与输入区完全重合（原地变换），但不能错位重叠。IV 在变换前就复制走。
  void transform(const std::uint8_t* iv, std::size_t iv_size, std::size_t iv_offset,
                 const std::uint8_t* input, std::size_t input_size, std::size_t in_offset,
                 std::size_t length, std::uint8_t* output, std::size_t output_size,
                 std::size_t out_offset) const;

  // 加密 plain[offset, offset+length)，返回 IV(16) ‖ 密文。IV 由 random 生成：
  // 每次调用正好取一次 16 字节（明文为空时也取）。
  Bytes seal(RandomSource& random, const std::uint8_t* plain, std::size_t plain_size,
             std::size_t offset, std::size_t length) const;
  Bytes seal(RandomSource& random, const Bytes& plain) const {
    return seal(random, plain.data(), plain.size(), 0, plain.size());
  }

  // 解开 sealed[offset, offset+length) 这个 IV(16) ‖ 密文 单元，返回明文。
  // 不足 16 字节抛 MalformedMessage。
  Bytes open(const std::uint8_t* sealed, std::size_t sealed_size, std::size_t offset,
             std::size_t length) const;
  Bytes open(const Bytes& sealed) const {
    return open(sealed.data(), sealed.size(), 0, sealed.size());
  }

  // 与上游 toString() 等价：不打印密钥。
  std::string describe() const { return "AesCtr(密钥不显示)"; }

private:
  Aes128 aes_;
};

} // namespace hicar7::common
