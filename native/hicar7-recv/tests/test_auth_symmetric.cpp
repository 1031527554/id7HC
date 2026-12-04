// SPDX-License-Identifier: GPL-3.0-only
// 切片 auth（对称/大数）的测试：
//   · HKDF-SHA256：RFC 5869 A.1/A.2/A.3 的公开向量
//   · AES-128-GCM：McGrew & Viega 的 Test Case 1/2/3（IV、PT、CT、标签逐字节）
//   · 载荷封装：encrypt_payload / decrypt_payload（固定随机源）
//   · MODP-3072：Miller-Rabin 素数性（校验我抄的模数没抄错）、Fermat、指数交换律、公钥值边界
// 与上游实现的一致性由 oracle 向量（auth/crypto）另行逐字节核对。
#include "auth/aes_gcm.h"
#include "auth/hkdf.h"
#include "auth/modp.h"
#include "auth/random.h"

#include "common/bytes.h"
#include "common/error.h"

#include "check.h"

#include <cstdint>
#include <string>
#include <vector>

using hicar7::auth::AesGcm;
using hicar7::auth::FixedRandom;
using hicar7::auth::Hkdf;
using hicar7::auth::Modp;
using hicar7::common::Bytes;
using hicar7::common::from_hex;
using hicar7::common::to_hex;

namespace {

Bytes h(const char* hex) { return from_hex(hex); }

// Miller-Rabin：用 Modp 自己的模幂验证 3072 位模数是素数（抄错一个数字几乎必然失败）
bool is_probably_prime(const Bytes& p, const std::vector<int>& bases) {
  const Bytes one = h("01");
  const Bytes two = h("02");
  Bytes n_minus_1 = p;
  // n-1
  {
    std::int64_t borrow = 0;
    for (std::size_t i = n_minus_1.size(); i-- > 0;) {
      std::int64_t cur = static_cast<std::int64_t>(n_minus_1[i]) - (i == n_minus_1.size() - 1 ? 1 : 0) - borrow;
      if (cur < 0) {
        cur += 256;
        borrow = 1;
      } else {
        borrow = 0;
      }
      n_minus_1[i] = static_cast<std::uint8_t>(cur);
    }
  }
  // n-1 = d * 2^s
  int s = 0;
  Bytes d = n_minus_1;
  while (!d.empty() && (d.back() & 1u) == 0) {
    // 除以 2
    int carry = 0;
    for (std::size_t i = 0; i < d.size(); ++i) {
      const int cur = (carry << 8) | d[i];
      d[i] = static_cast<std::uint8_t>(cur >> 1);
      carry = cur & 1;
    }
    ++s;
  }
  for (int a : bases) {
    const Bytes base = {static_cast<std::uint8_t>(a)};
    Bytes x = Modp::mod_pow(base, d);
    // 注意：mod_pow 返回定长 384 字节，而 one 只有 1 字节——**不能**直接比 Bytes（长度不同必然不等），
    // 这里比十六进制字符串。
    if (to_hex(x) == std::string(766, '0') + "01" || x == n_minus_1) continue;
    bool witness = true;
    for (int i = 1; i < s; ++i) {
      x = Modp::mod_pow(x, two);
      if (x == n_minus_1) {
        witness = false;
        break;
      }
    }
    if (witness) return false;
  }
  return true;
}

} // namespace

// ------------------------------------------------------------------- HKDF

HICAR7_TEST(hkdf_rfc5869_vectors) {
  // A.1（SHA-256）
  CHECK_EQ(to_hex(Hkdf::sha256(h("0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b"),
                              h("000102030405060708090a0b0c"),
                              h("f0f1f2f3f4f5f6f7f8f9"), 42)),
           std::string("3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf"
                       "34007208d5b887185865"));
  // A.2（长输入）
  CHECK_EQ(to_hex(Hkdf::sha256(
               h("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f"
                 "202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f"
                 "404142434445464748494a4b4c4d4e4f"),
               h("606162636465666768696a6b6c6d6e6f707172737475767778797a7b7c7d7e7f"
                 "808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f"
                 "a0a1a2a3a4a5a6a7a8a9aaabacadaeaf"),
               h("b0b1b2b3b4b5b6b7b8b9babbbcbdbebfc0c1c2c3c4c5c6c7c8c9cacbcccdcecf"
                 "d0d1d2d3d4d5d6d7d8d9dadbdcdddedfe0e1e2e3e4e5e6e7e8e9eaebecedeeef"
                 "f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff"),
               82)),
           std::string("b11e398dc80327a1c8e7f78c596a49344f012eda2d4efad8a050cc4c19afa97c"
                       "59045a99cac7827271cb41c65e590e09da3275600c2f09b8367793a9aca3db71"
                       "cc30c58179ec3e87c14c01d5c1f3434f1d87"));
  // A.3（空 salt 与 info）
  CHECK_EQ(to_hex(Hkdf::sha256(h("0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b"), Bytes(),
                              Bytes(), 42)),
           std::string("8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2d"
                       "9d201395faa4b61a96c8"));
  // 输出过长要拒绝（RFC 5869 的 L 上限）
  CHECK_THROWS(hicar7::common::RangeError, Hkdf::sha256(Bytes{1, 2, 3}, Bytes(), Bytes(), 255 * 32 + 1));
}

// -------------------------------------------------------------------- GCM

HICAR7_TEST(aes_gcm_mcgrew_vega_test_cases) {
  // Test Case 1：空明文、空 AAD
  {
    const Bytes key = h("00000000000000000000000000000000");
    const Bytes iv = h("000000000000000000000000");
    const Bytes out = AesGcm::encrypt(key, iv, Bytes(), Bytes());
    CHECK_EQ(to_hex(out), std::string("58e2fccefa7e3061367f1d57a4e7455a"));
  }
  // Test Case 2：一个零块
  {
    const Bytes key = h("00000000000000000000000000000000");
    const Bytes iv = h("000000000000000000000000");
    const Bytes pt = h("00000000000000000000000000000000");
    const Bytes out = AesGcm::encrypt(key, iv, Bytes(), pt);
    CHECK_EQ(to_hex(out), std::string("0388dace60b6a392f328c2b971b2fe78"
                                      "ab6e47d42cec13bdf53a67b21257bddf"));
    const auto back = AesGcm::decrypt(key, iv, Bytes(), out);
    CHECK_TRUE(back.has_value());
    if (back) CHECK_EQ(to_hex(*back), to_hex(pt));
  }
  // Test Case 3：64 字节明文、空 AAD
  {
    const Bytes key = h("feffe9928665731c6d6a8f9467308308");
    const Bytes iv = h("cafebabefacedbaddecaf888");
    const Bytes pt = h("d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a72"
                       "1c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b391aafd255");
    const Bytes out = AesGcm::encrypt(key, iv, Bytes(), pt);
    CHECK_EQ(to_hex(out),
             std::string("42831ec2217774244b7221b784d0d49ce3aa212f2c02a4e035c17e2329aca12e"
                         "21d514b25466931c7d8f6a5aac84aa051ba30b396a0aac973d58e091473f5985"
                         "4d5c2af327cd64a62cf35abd2ba6fab4"));
  }
  // Test Case 4：60 字节明文 + AAD
  {
    const Bytes key = h("feffe9928665731c6d6a8f9467308308");
    const Bytes iv = h("cafebabefacedbaddecaf888");
    const Bytes aad = h("feedfacedeadbeeffeedfacedeadbeefabaddad2");
    const Bytes pt = h("d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a72"
                       "1c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b39");
    const Bytes out = AesGcm::encrypt(key, iv, aad, pt);
    CHECK_EQ(to_hex(out),
             std::string("42831ec2217774244b7221b784d0d49ce3aa212f2c02a4e035c17e2329aca12e"
                         "21d514b25466931c7d8f6a5aac84aa051ba30b396a0aac973d58e091"
                         "5bc94fbc3221a5db94fae95ae7121a47"));
  }
}

HICAR7_TEST(aes_gcm_rejects_tampered_and_short) {
  const Bytes key = h("00000000000000000000000000000000");
  const Bytes iv = h("000000000000000000000000");
  const Bytes out = AesGcm::encrypt(key, iv, Bytes(), h("00000000000000000000000000000000"));
  Bytes tampered = out;
  tampered.back() ^= 0x01;
  CHECK_TRUE(!AesGcm::decrypt(key, iv, Bytes(), tampered).has_value());
  CHECK_TRUE(!AesGcm::decrypt(key, iv, Bytes(), h("00112233")).has_value()); // 短于标签
  Bytes wrong_aad = out;
  CHECK_TRUE(!AesGcm::decrypt(key, iv, h("00"), wrong_aad).has_value()); // AAD 变了
}

HICAR7_TEST(aes_gcm_payload_helpers) {
  const Bytes key = h("040d162028313a434c555e677079828b"); // pattern(16, mul=9, add=4)
  const Bytes aad = Bytes{'h', 'i', 'c', 'h', 'a', 'i', 'n'};
  const Bytes plain(37);
  FixedRandom random({Bytes{0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b}});
  const Bytes payload = hicar7::auth::encrypt_payload(key, plain, aad, random);
  CHECK_EQ(payload.size(), std::size_t{12} + 37 + 16);
  CHECK_EQ(to_hex(Bytes(payload.begin(), payload.begin() + 12)), std::string("202122232425262728292a2b"));
  const auto back = hicar7::auth::decrypt_payload(key, payload, aad, 300);
  CHECK_TRUE(back.has_value());
  if (back) CHECK_EQ(*back, plain);
  // 明文上限太小必须拒绝（KeyAgreement.kt:102）
  CHECK_TRUE(!hicar7::auth::decrypt_payload(key, payload, aad, 10).has_value());
  // 过短
  CHECK_TRUE(!hicar7::auth::decrypt_payload(key, h("0011"), aad, 300).has_value());
  // 序列用完要报错
  CHECK_THROWS(hicar7::common::RangeError,
               hicar7::auth::encrypt_payload(key, plain, aad, random));
}

HICAR7_TEST(padded16_pads_to_block) {
  CHECK_EQ(to_hex(hicar7::auth::padded16(h("010203"))),
           std::string("01020300000000000000000000000000"));
  CHECK_EQ(to_hex(hicar7::auth::padded16(h("0102030405060708090a0b0c0d0e0f10"))),
           std::string("0102030405060708090a0b0c0d0e0f10"));
}

// -------------------------------------------------------------------- MODP

HICAR7_TEST(modp_modulus_is_the_rfc3526_3072_group) {
  const Bytes& p = Modp::modulus_3072();
  CHECK_EQ(p.size(), Modp::LENGTH_3072);
  // 最高与最低 32 位（RFC 3526 §3 的首尾）
  CHECK_EQ(to_hex(Bytes(p.begin(), p.begin() + 4)), std::string("ffffffff"));
  CHECK_EQ(to_hex(Bytes(p.end() - 4, p.end())), std::string("ffffffff"));
  // Miller-Rabin：抄错一个十六进制数字几乎必然在这里失败
  CHECK_TRUE(is_probably_prime(p, {2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37}));
}

HICAR7_TEST(modp_fermat_and_commutativity) {
  const Bytes& p = Modp::modulus_3072();
  // p-1
  Bytes pm1 = p;
  pm1.back() = static_cast<std::uint8_t>(pm1.back() - 1);
  // 2^(p-1) ≡ 1 (mod p)
  CHECK_EQ(to_hex(Modp::mod_pow(h("02"), pm1)), to_hex(h(std::string(767, '0').append("1").c_str())));
  // (2^a)^b == (2^b)^a
  const Bytes a = h("0102");
  const Bytes b = h("0304");
  const Bytes left = Modp::mod_pow(Modp::mod_pow(h("02"), a), b);
  const Bytes right = Modp::mod_pow(Modp::mod_pow(h("02"), b), a);
  CHECK_EQ(to_hex(left), to_hex(right));
}

HICAR7_TEST(modp_public_value_bounds) {
  // isValidPublicValue：1 < v < p-1
  CHECK_TRUE(Modp::is_valid_public_value(h("02")));
  CHECK_TRUE(!Modp::is_valid_public_value(h("00")));
  CHECK_TRUE(!Modp::is_valid_public_value(h("01")));
  const Bytes& p = Modp::modulus_3072();
  CHECK_TRUE(!Modp::is_valid_public_value(p));
  Bytes pm1 = p;
  pm1.back() = static_cast<std::uint8_t>(pm1.back() - 1);
  CHECK_TRUE(!Modp::is_valid_public_value(pm1));
}
