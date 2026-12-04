// SPDX-License-Identifier: GPL-3.0-only
// 镜像 OpenHC (GPL-3.0-only) 的 Kotlin 测试（切片 3）：
//   core/common/crypto/AesCtrTest.kt、AesCfbTest.kt
// 另加两组**独立标准向量**：FIPS-197 C.1（AES-128 单块）与 NIST SP 800-38A F.5.1/F.5.2（CTR）、
// F.3.13/F.3.14（CFB128）。上游测试用 JCE 作为参照实现；C++ 侧没有 JCE，改为：
//   · AES 核心正确性 ← FIPS-197 与 SP 800-38A 标准向量（来自标准，不是自家实现）；
//   · 计数器/分段逻辑  ← 测试内独立实现的「(IV + i) mod 2^128 逐块加密」参考密钥流。
// 记录在案的差异：随机用例用本地确定性 xorshift，而非 java.util.Random(seed)。
#include "common/aes.h"
#include "common/aes_cfb.h"
#include "common/aes_ctr.h"
#include "common/bytes.h"
#include "common/error.h"

#include "check.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using hicar7::common::Aes128;
using hicar7::common::AesCfb;
using hicar7::common::AesCtr;
using hicar7::common::Bytes;
using hicar7::common::MalformedMessage;
using hicar7::common::RandomSource;
using hicar7::common::RangeError;

namespace {

const char* kNistKeyHex = "2b7e151628aed2a6abf7158809cf4f3c";
const char* kNistCtrIvHex = "f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff";
const char* kNistCfbIvHex = "000102030405060708090a0b0c0d0e0f";
const char* kNistPlainHex =
    "6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51"
    "30c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710";
const char* kNistCtrCipherHex =
    "874d6191b620e3261bef6864990db6ce9806f66b7970fdff8617187bb9fffdff"
    "5ae4df3edbd5d35e5b4f09020db03eab1e031dda2fbe03d1792170a0f3009cee";
const char* kNistCfbCipherHex =
    "3b3fd92eb72dad20333449f8e83cfb4ac8a64537a0b3a93fcde3cdad9f1ce58b"
    "26751f67a3cbb140b1808cf187a4f4dfc04b05357c5d1c0eeac4c66f9ff7f2e6";

// 按顺序吐出给定字节，并记下每次要了多少（对应上游 RecordingRandom）。
class RecordingRandom : public RandomSource {
public:
  explicit RecordingRandom(Bytes fill) : fill_(std::move(fill)) {}
  void next_bytes(std::uint8_t* out, std::size_t count) override {
    requests.push_back(count);
    const std::size_t n = std::min(fill_.size(), count);
    if (n > 0) std::memcpy(out, fill_.data(), n);
    if (n < count) std::memset(out + n, 0, count - n);
  }
  std::vector<std::size_t> requests;

private:
  Bytes fill_;
};

std::uint64_t rng3 = 0x9E3779B97F4A7C15ull;
std::uint64_t rng3_next() {
  rng3 ^= rng3 << 13;
  rng3 ^= rng3 >> 7;
  rng3 ^= rng3 << 17;
  return rng3;
}

// 128 位大端整数加 addend（就地），与 AesCtr 的内部进位实现相互独立。
void add_u128_be(std::uint8_t* counter, std::uint64_t addend) {
  unsigned carry = 0;
  for (std::size_t i = 16; i-- > 0;) {
    const unsigned add = static_cast<unsigned>(addend & 0xFFu) + carry;
    const unsigned v = static_cast<unsigned>(counter[i]) + add;
    counter[i] = static_cast<std::uint8_t>(v & 0xFFu);
    carry = v >> 8;
    addend >>= 8;
    if (addend == 0 && carry == 0) break;
  }
}

// 独立参考密钥流：AES-ECB 逐块加密 (IV + i) mod 2^128。
Bytes reference_keystream(const Bytes& key, const Bytes& iv, std::size_t blocks) {
  const Aes128 aes(key.data(), key.size());
  Bytes out(blocks * 16);
  std::uint8_t counter[16];
  for (std::size_t b = 0; b < blocks; ++b) {
    std::memcpy(counter, iv.data(), 16);
    add_u128_be(counter, b);
    aes.encrypt_block(counter, out.data() + b * 16);
  }
  return out;
}

std::uint64_t bytes_value(const Bytes& b) {
  std::uint64_t v = 0;
  for (std::uint8_t x : b) v = (v << 8) | x;
  return v;
}

} // namespace

// ------------------------------------------------------- AES 核心（FIPS-197）

HICAR7_TEST(aes_fips197_single_block) {
  // FIPS-197 附录 C.1
  const Bytes key = hicar7::common::from_hex("000102030405060708090a0b0c0d0e0f");
  const Bytes plain = hicar7::common::from_hex("00112233445566778899aabbccddeeff");
  const Bytes expected = hicar7::common::from_hex("69c4e0d86a7b0430d8cdb78070b4c55a");
  const Aes128 aes(key.data(), key.size());
  Bytes out(16);
  aes.encrypt_block(plain.data(), out.data());
  CHECK_EQ(out, expected);
}

// ---------------------------------------------------------------- AesCtrTest

HICAR7_TEST(aesctr_nist_vectors) {
  const Bytes key = hicar7::common::from_hex(kNistKeyHex);
  const Bytes counter = hicar7::common::from_hex(kNistCtrIvHex);
  const Bytes plain = hicar7::common::from_hex(kNistPlainHex);
  const Bytes cipher = hicar7::common::from_hex(kNistCtrCipherHex);
  const AesCtr ctr(key);
  const std::size_t lengths[] = {64, 63, 33, 17, 16, 15, 1, 0};
  for (std::size_t n : lengths) {
    Bytes encrypted(n);
    ctr.transform(counter.data(), counter.size(), 0, plain.data(), plain.size(), 0, n,
                  encrypted.data(), encrypted.size(), 0);
    CHECK_EQ(encrypted, Bytes(cipher.begin(), cipher.begin() + static_cast<std::ptrdiff_t>(n)));

    Bytes decrypted(n);
    ctr.transform(counter.data(), counter.size(), 0, cipher.data(), cipher.size(), 0, n,
                  decrypted.data(), decrypted.size(), 0);
    CHECK_EQ(decrypted, Bytes(plain.begin(), plain.begin() + static_cast<std::ptrdiff_t>(n)));

    Bytes unit = counter;
    unit.insert(unit.end(), cipher.begin(), cipher.begin() + static_cast<std::ptrdiff_t>(n));
    CHECK_EQ(ctr.open(unit), Bytes(plain.begin(), plain.begin() + static_cast<std::ptrdiff_t>(n)));
  }
}

HICAR7_TEST(aesctr_counter_carries_across_all_128_bits) {
  const Bytes key = hicar7::common::from_hex("000102030405060708090a0b0c0d0e0f");
  const char* iv_hexes[] = {
      "000000000000000000000000fffffffe",
      "0000000000000000ffffffffffffffff",
      "00000000ffffffffffffffffffffffff",
      "ffffffffffffffffffffffffffffffff",
      "fffffffffffffffffffffffffffffffd",
  };
  const AesCtr ctr(key);
  for (const char* iv_hex : iv_hexes) {
    const Bytes iv = hicar7::common::from_hex(iv_hex);
    Bytes ours(80);
    const Bytes zeros(80);
    ctr.transform(iv.data(), iv.size(), 0, zeros.data(), zeros.size(), 0, 80, ours.data(),
                  ours.size(), 0);
    CHECK_EQ(ours, reference_keystream(key, iv, 5));
  }
  // 低 64 位溢出后第二块的计数器是 00..01 00..00。
  Bytes second(16);
  const Bytes iv2 = hicar7::common::from_hex("00000000000000010000000000000000");
  const Bytes zeros16(16);
  ctr.transform(iv2.data(), iv2.size(), 0, zeros16.data(), zeros16.size(), 0, 16, second.data(),
                second.size(), 0);
  Bytes run(32);
  const Bytes iv1 = hicar7::common::from_hex("0000000000000000ffffffffffffffff");
  const Bytes zeros32(32);
  ctr.transform(iv1.data(), iv1.size(), 0, zeros32.data(), zeros32.size(), 0, 32, run.data(),
                run.size(), 0);
  CHECK_EQ(Bytes(run.begin() + 16, run.end()), second);
}

HICAR7_TEST(aesctr_long_data_matches_reference) {
  // 跨越内部分段（4 KiB）的长数据、各种不对齐的长度。
  const Bytes key = hicar7::common::from_hex("000102030405060708090a0b0c0d0e0f");
  const AesCtr ctr(key);
  const std::size_t lengths[] = {4095, 4096, 4097, 8192 + 15, 100003};
  for (std::size_t n : lengths) {
    Bytes iv(16);
    Bytes plain(n);
    for (std::size_t i = 0; i < 16; ++i) iv[i] = static_cast<std::uint8_t>(rng3_next() & 0xFFu);
    for (std::size_t i = 0; i < n; ++i) plain[i] = static_cast<std::uint8_t>(rng3_next() & 0xFFu);

    const std::size_t blocks = (n + 15) / 16;
    const Bytes keystream = reference_keystream(key, iv, blocks);

    Bytes out(n);
    ctr.transform(iv.data(), iv.size(), 0, plain.data(), plain.size(), 0, n, out.data(), out.size(),
                  0);
    Bytes expected(n);
    for (std::size_t i = 0; i < n; ++i) expected[i] = static_cast<std::uint8_t>(plain[i] ^ keystream[i]);
    CHECK_EQ(out, expected);
  }
}

HICAR7_TEST(aesctr_offsets_and_in_place) {
  const Bytes key = hicar7::common::from_hex(kNistKeyHex);
  const Bytes counter = hicar7::common::from_hex(kNistCtrIvHex);
  const Bytes plain = hicar7::common::from_hex(kNistPlainHex);
  const Bytes cipher = hicar7::common::from_hex(kNistCtrCipherHex);
  const AesCtr ctr(key);

  // IV、输入、输出都在更大的数组里。
  Bytes iv_holder{1, 2};
  iv_holder.insert(iv_holder.end(), counter.begin(), counter.end());
  iv_holder.push_back(3);
  Bytes input{9, 9, 9};
  input.insert(input.end(), plain.begin(), plain.end());
  Bytes output(5 + 64);
  ctr.transform(iv_holder.data(), iv_holder.size(), 2, input.data(), input.size(), 3, 64,
                output.data(), output.size(), 5);
  CHECK_EQ(Bytes(output.begin() + 5, output.begin() + 69), cipher);
  CHECK_EQ(Bytes(output.begin(), output.begin() + 5), Bytes(5));

  // 原地变换。
  Bytes in_place = plain;
  ctr.transform(counter.data(), counter.size(), 0, in_place.data(), in_place.size(), 0, 64,
                in_place.data(), in_place.size(), 0);
  CHECK_EQ(in_place, cipher);

  // IV 和密文在同一个数组里、原地解密。
  Bytes unit = counter;
  unit.insert(unit.end(), cipher.begin(), cipher.end());
  ctr.transform(unit.data(), unit.size(), 0, unit.data(), unit.size(), 16, 64, unit.data(),
                unit.size(), 16);
  CHECK_EQ(Bytes(unit.begin() + 16, unit.begin() + 80), plain);
}

HICAR7_TEST(aesctr_seal_draws_one_iv_and_open_reverses) {
  const Bytes key = hicar7::common::from_hex(kNistKeyHex);
  const Bytes counter = hicar7::common::from_hex(kNistCtrIvHex);
  const Bytes plain = hicar7::common::from_hex(kNistPlainHex);
  const Bytes cipher = hicar7::common::from_hex(kNistCtrCipherHex);
  const AesCtr ctr(key);

  std::vector<Bytes> plains = {plain, Bytes(plain.begin(), plain.begin() + 17), Bytes()};
  for (const Bytes& p : plains) {
    RecordingRandom random(counter);
    const Bytes sealed = ctr.seal(random, p);
    CHECK_EQ(random.requests.size(), std::size_t{1});
    if (!random.requests.empty()) CHECK_EQ(random.requests[0], std::size_t{16});
    Bytes expect = counter;
    expect.insert(expect.end(), cipher.begin(), cipher.begin() + static_cast<std::ptrdiff_t>(p.size()));
    CHECK_EQ(sealed, expect);
    CHECK_EQ(ctr.open(sealed), p);
  }

  // 只加密数组里的一段；只解开数组里的一段。
  Bytes longer{7};
  longer.insert(longer.end(), plain.begin(), plain.end());
  longer.push_back(7);
  RecordingRandom random(counter);
  const Bytes sealed = ctr.seal(random, longer.data(), longer.size(), 1, 64);
  Bytes expect = counter;
  expect.insert(expect.end(), cipher.begin(), cipher.end());
  CHECK_EQ(sealed, expect);

  Bytes framed{0, 0};
  framed.insert(framed.end(), sealed.begin(), sealed.end());
  framed.push_back(0);
  CHECK_EQ(ctr.open(framed.data(), framed.size(), 2, sealed.size()), plain);
}

HICAR7_TEST(aesctr_open_rejects_unit_without_full_iv) {
  const Bytes key = hicar7::common::from_hex("000102030405060708090a0b0c0d0e0f");
  const AesCtr ctr(key);
  const Bytes b15(15);
  const Bytes b20(20);
  const Bytes b16(16);
  CHECK_THROWS(MalformedMessage, ctr.open(b15));
  CHECK_THROWS(MalformedMessage, ctr.open(b20.data(), b20.size(), 10, 10));
  CHECK_EQ(ctr.open(b16).size(), std::size_t{0});
}

HICAR7_TEST(aesctr_rejects_bad_arguments) {
  CHECK_THROWS(RangeError, AesCtr(Bytes(15)));
  CHECK_THROWS(RangeError, AesCtr(Bytes(32)));
  const Bytes key = hicar7::common::from_hex("000102030405060708090a0b0c0d0e0f");
  const AesCtr ctr(key);
  Bytes b1(1);
  Bytes b2(2);
  CHECK_THROWS(RangeError, ctr.transform(Bytes(15).data(), 15, 0, b1.data(), 1, 0, 1, b1.data(), 1, 0));
  CHECK_THROWS(RangeError, ctr.transform(Bytes(16).data(), 16, 1, b1.data(), 1, 0, 1, b1.data(), 1, 0));
  CHECK_THROWS(RangeError, ctr.transform(Bytes(16).data(), 16, 0, b1.data(), 1, 0, 2, b2.data(), 2, 0));
  CHECK_THROWS(RangeError, ctr.transform(Bytes(16).data(), 16, 0, b2.data(), 2, 0, 2, b2.data(), 2, 1));
  RecordingRandom random(Bytes(16));
  const Bytes four(4);
  CHECK_THROWS(RangeError, ctr.seal(random, four.data(), four.size(), 3, 2));
  const Bytes b20(20);
  CHECK_THROWS(RangeError, ctr.open(b20.data(), b20.size(), 10, 11));
}

HICAR7_TEST(aesctr_describe_hides_key) {
  const Bytes key = hicar7::common::from_hex(kNistKeyHex);
  const std::string text = AesCtr(key).describe();
  CHECK_EQ(text, std::string("AesCtr(密钥不显示)"));
  CHECK_TRUE(text.find("2b7e") == std::string::npos);
}

// ---------------------------------------------------------------- AesCfbTest

HICAR7_TEST(aescfb_nist_encrypt) {
  const Bytes key = hicar7::common::from_hex(kNistKeyHex);
  const Bytes iv = hicar7::common::from_hex(kNistCfbIvHex);
  const Bytes plain = hicar7::common::from_hex(kNistPlainHex);
  const Bytes cipher = hicar7::common::from_hex(kNistCfbCipherHex);
  CHECK_EQ(AesCfb::encrypt(key, iv, plain), cipher);
}

HICAR7_TEST(aescfb_nist_decrypt) {
  const Bytes key = hicar7::common::from_hex(kNistKeyHex);
  const Bytes iv = hicar7::common::from_hex(kNistCfbIvHex);
  const Bytes plain = hicar7::common::from_hex(kNistPlainHex);
  const Bytes cipher = hicar7::common::from_hex(kNistCfbCipherHex);
  CHECK_EQ(AesCfb::decrypt(key, iv, cipher), plain);
}

HICAR7_TEST(aescfb_partial_lengths_are_prefixes) {
  const Bytes key = hicar7::common::from_hex(kNistKeyHex);
  const Bytes iv = hicar7::common::from_hex(kNistCfbIvHex);
  const Bytes plain = hicar7::common::from_hex(kNistPlainHex);
  const Bytes cipher = hicar7::common::from_hex(kNistCfbCipherHex);
  const std::size_t lengths[] = {1, 15, 16, 17, 20, 63};
  for (std::size_t n : lengths) {
    Bytes p(plain.begin(), plain.begin() + static_cast<std::ptrdiff_t>(n));
    Bytes c(cipher.begin(), cipher.begin() + static_cast<std::ptrdiff_t>(n));
    CHECK_EQ(AesCfb::encrypt(key, iv, p), c);
    CHECK_EQ(AesCfb::decrypt(key, iv, c), p);
  }
  CHECK_EQ(AesCfb::encrypt(key, iv, Bytes()).size(), std::size_t{0});
  CHECK_EQ(AesCfb::decrypt(key, iv, Bytes()).size(), std::size_t{0});
}

HICAR7_TEST(aescfb_input_is_not_modified) {
  const Bytes key = hicar7::common::from_hex(kNistKeyHex);
  const Bytes iv = hicar7::common::from_hex(kNistCfbIvHex);
  const Bytes plain = hicar7::common::from_hex(kNistPlainHex);
  const Bytes cipher = hicar7::common::from_hex(kNistCfbCipherHex);
  Bytes input = plain;
  const Bytes out = AesCfb::encrypt(key, iv, input);
  CHECK_EQ(input, plain);
  CHECK_TRUE(out != plain);
  CHECK_EQ(out, cipher);
}

HICAR7_TEST(aescfb_rejects_bad_key_or_iv) {
  const Bytes key = hicar7::common::from_hex(kNistKeyHex);
  const Bytes iv = hicar7::common::from_hex(kNistCfbIvHex);
  const Bytes plain = hicar7::common::from_hex(kNistPlainHex);
  CHECK_THROWS(RangeError, AesCfb::encrypt(Bytes(15), iv, plain));
  CHECK_THROWS(RangeError, AesCfb::encrypt(Bytes(32), iv, plain));
  CHECK_THROWS(RangeError, AesCfb::decrypt(key, Bytes(8), plain));
  CHECK_THROWS(RangeError, AesCfb::decrypt(key, Bytes(17), Bytes()));
}

HICAR7_TEST(aescfb_bytes_value_helper_is_sane) {
  // 保证上面的辅助函数没有静默出错（仅用于自检）。
  CHECK_EQ(bytes_value(hicar7::common::from_hex("0102")), static_cast<std::uint64_t>(0x0102));
}
