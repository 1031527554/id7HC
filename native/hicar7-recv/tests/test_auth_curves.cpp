// SPDX-License-Identifier: GPL-3.0-only
// auth 曲线/哈希切片的标准向量测试：SHA-512（FIPS 180-4）、X25519（RFC 7748）、
// Ed25519（RFC 8032 §7.1）。
//
// 向量来源与独立复核（见 docs/auth-curves.md）：
//  · SHA-512 期望值由 Python hashlib（独立实现）算出，并与 FIPS 180-4 / NIST 公开向量一致；
//  · X25519 §5.2/§6.1 与 Ed25519 §7.1 的期望值在写入前用**两个独立实现**核对过：
//    Node 的 crypto（OpenSSL）与一份纯 Python 的 RFC 7748 参考实现。
// 因此这些常量不是"凭记忆抄的"。
#include "auth/ed25519.h"
#include "auth/sha512.h"
#include "auth/x25519.h"
#include "common/bytes.h"
#include "common/error.h"

#include "check.h"

#include <cstdint>
#include <string>
#include <vector>

using hicar7::auth::Ed25519;
using hicar7::auth::Sha512;
using hicar7::auth::X25519;
using hicar7::common::Bytes;
using hicar7::common::from_hex;
using hicar7::common::to_hex;

namespace {

std::uint64_t rng_state = 0x9E3779B97F4A7C15ull;

std::uint64_t rng_next() {
  rng_state ^= rng_state << 13;
  rng_state ^= rng_state >> 7;
  rng_state ^= rng_state << 17;
  return rng_state;
}

Bytes random_bytes(std::size_t n) {
  Bytes out(n);
  for (std::size_t i = 0; i < n; ++i) out[i] = static_cast<std::uint8_t>(rng_next() & 0xFFu);
  return out;
}

} // namespace

// ------------------------------------------------------------------ SHA-512

HICAR7_TEST(sha512_nist_vectors) {
  struct Vec {
    const char* text;
    const char* digest;
    const char* what;
  };
  // 前两条是 FIPS 180-4 的样例；第三条 448 位、第四条 896 位（NIST 边界用例）。
  const Vec vecs[] = {
      {"", "cf83e1357eefb8bdf1542850d66d8007d620e4050b5715dc83f4a921d36ce9ce47d0d13c5d85f2b0ff8318d2877eec2f63b931bd47417a81a538327af927da3e", "empty"},
      {"abc", "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f", "abc"},
      {"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", "204a8fc6dda82f0a0ced7beb8e08a41657c16ef468b228a8279be331a703c33596fd15c13b1b07f9aa1d3bea57789ca031ad85c7a71dd70354ec631238ca3445", "448-bit"},
      {"abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu", "8e959b75dae313da8cf4f72814fc143f8f7779c6eb9f7fa17299aeadb6889018501d289e4900f7e4331b99dec4b5433ac7d329eeb6dd26545e96e55b874be909", "896-bit"},
  };
  for (const auto& v : vecs) {
    CHECK_EQ(to_hex(Sha512::hash(std::string(v.text))), std::string(v.digest));
  }
}

HICAR7_TEST(sha512_million_a) {
  // NIST 的长消息用例：1,000,000 个 'a'（覆盖多块与填充跨块）
  Bytes msg(1000000, static_cast<std::uint8_t>('a'));
  CHECK_EQ(to_hex(Sha512::hash(msg)),
           std::string("e718483d0ce769644e2e42c7bc15b4638e1f98b13b2044285632a803afa973ebde0ff244877ea60a4cb0432ce577c31beb009c5c2c49aa2e4eadb217ad8cc09b"));
}

HICAR7_TEST(sha512_hash_to_matches_hash) {
  const std::string text = "hicar7";
  std::uint8_t raw[64];
  Sha512::hash_to(reinterpret_cast<const std::uint8_t*>(text.data()), text.size(), raw);
  const Bytes via_raw(raw, raw + 64);
  CHECK_EQ(via_raw, Sha512::hash(text));
  CHECK_EQ(via_raw.size(), std::size_t{64});
}

// ------------------------------------------------------------------ X25519

HICAR7_TEST(x25519_rfc7748_scalarmult_vectors) {
  struct Vec {
    const char* scalar;
    const char* point;
    const char* expected;
  };
  const Vec vecs[] = {
      {"a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4",
       "e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c",
       "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552"},
      {"4b66e9d4d1b4673c5ad22691957d6af5c11b6421e0ea01d42ca4169e7918ba0d",
       "e5210f12786811d3f4b7959d0538ae2c31dbe7106fc03c3efc4cd549c715a493",
       "95cbde9476e8907d7aade45cb4b873f88b595a68799fa152e6f8f7647aac7957"},
  };
  for (const auto& v : vecs) {
    std::uint8_t out[32];
    const Bytes scalar = from_hex(v.scalar);
    const Bytes point = from_hex(v.point);
    X25519::scalarmult(out, scalar.data(), point.data());
    CHECK_EQ(to_hex(out, 32), std::string(v.expected));
  }
}

HICAR7_TEST(x25519_rfc7748_diffie_hellman) {
  const Bytes alice_priv = from_hex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
  const Bytes bob_priv = from_hex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");
  const char* alice_pub_expected = "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a";
  const char* bob_pub_expected = "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f";
  const char* shared_expected = "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742";

  std::uint8_t alice_pub[32];
  std::uint8_t bob_pub[32];
  X25519::base(alice_pub, alice_priv.data());
  X25519::base(bob_pub, bob_priv.data());
  CHECK_EQ(to_hex(alice_pub, 32), std::string(alice_pub_expected));
  CHECK_EQ(to_hex(bob_pub, 32), std::string(bob_pub_expected));

  std::uint8_t s1[32];
  std::uint8_t s2[32];
  X25519::scalarmult(s1, alice_priv.data(), bob_pub);
  X25519::scalarmult(s2, bob_priv.data(), alice_pub);
  CHECK_EQ(to_hex(s1, 32), std::string(shared_expected));
  CHECK_EQ(to_hex(s2, 32), std::string(shared_expected)); // 两个方向必须一致
}

HICAR7_TEST(x25519_round_trips_random_scalars) {
  // 自洽性：随机私钥各自算公钥，双方共享密钥一致（不是标准向量，但能抓进位/约减错误）
  for (int i = 0; i < 8; ++i) {
    const Bytes a = random_bytes(32);
    const Bytes b = random_bytes(32);
    const Bytes a_pub = X25519::base(a);
    const Bytes b_pub = X25519::base(b);
    CHECK_EQ(X25519::scalarmult(a, b_pub), X25519::scalarmult(b, a_pub));
  }
}

HICAR7_TEST(x25519_rejects_bad_lengths) {
  CHECK_THROWS(hicar7::common::RangeError, X25519::base(Bytes(31)));
  CHECK_THROWS(hicar7::common::RangeError, X25519::scalarmult(Bytes(32), Bytes(16)));
}

// ----------------------------------------------------------------- Ed25519

HICAR7_TEST(ed25519_rfc8032_test1) {
  const Bytes seed = from_hex("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60");
  const char* pub_expected = "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a";
  const char* sig_expected =
      "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b";
  const Bytes msg; // 空消息

  std::uint8_t pub[32];
  Ed25519::public_key(pub, seed.data());
  CHECK_EQ(to_hex(pub, 32), std::string(pub_expected));

  std::uint8_t sig[64];
  Ed25519::sign(sig, seed.data(), msg.data(), msg.size());
  CHECK_EQ(to_hex(sig, 64), std::string(sig_expected));

  CHECK_TRUE(Ed25519::verify(pub, msg.data(), msg.size(), sig));
}

HICAR7_TEST(ed25519_rfc8032_test2) {
  const Bytes seed = from_hex("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb");
  const Bytes msg = from_hex("72");
  const char* pub_expected = "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c";
  const char* sig_expected =
      "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00";

  std::uint8_t pub[32];
  Ed25519::public_key(pub, seed.data());
  CHECK_EQ(to_hex(pub, 32), std::string(pub_expected));

  std::uint8_t sig[64];
  Ed25519::sign(sig, seed.data(), msg.data(), msg.size());
  CHECK_EQ(to_hex(sig, 64), std::string(sig_expected));
  CHECK_TRUE(Ed25519::verify(pub, msg.data(), msg.size(), sig));
}

HICAR7_TEST(ed25519_rfc8032_test3) {
  const Bytes seed = from_hex("c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7");
  const Bytes msg = from_hex("af82");
  const char* pub_expected = "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025";
  const char* sig_expected =
      "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a";

  std::uint8_t pub[32];
  Ed25519::public_key(pub, seed.data());
  CHECK_EQ(to_hex(pub, 32), std::string(pub_expected));

  std::uint8_t sig[64];
  Ed25519::sign(sig, seed.data(), msg.data(), msg.size());
  CHECK_EQ(to_hex(sig, 64), std::string(sig_expected));
  CHECK_TRUE(Ed25519::verify(pub, msg.data(), msg.size(), sig));
}

HICAR7_TEST(ed25519_rfc8032_sha_abc_vector) {
  // RFC 8032 §7.3 的 SHA-512("abc") —— 与 FIPS 180-4 的 abc 向量一致，这里再锁一次
  const Bytes digest = Sha512::hash(std::string("abc"));
  CHECK_EQ(to_hex(digest),
           std::string("ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f"));
}

HICAR7_TEST(ed25519_tampered_signature_and_message_fail) {
  const Bytes seed = from_hex("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb");
  const Bytes msg = from_hex("72");
  std::uint8_t pub[32];
  std::uint8_t sig[64];
  Ed25519::public_key(pub, seed.data());
  Ed25519::sign(sig, seed.data(), msg.data(), msg.size());
  CHECK_TRUE(Ed25519::verify(pub, msg.data(), msg.size(), sig));

  // 篡改签名：翻转 S 的最后一个字节
  std::uint8_t bad[64];
  for (int i = 0; i < 64; ++i) bad[i] = sig[i];
  bad[63] ^= 0x01;
  CHECK_TRUE(!Ed25519::verify(pub, msg.data(), msg.size(), bad));

  // 篡改签名：改 R 的一个字节
  for (int i = 0; i < 64; ++i) bad[i] = sig[i];
  bad[0] ^= 0x80;
  CHECK_TRUE(!Ed25519::verify(pub, msg.data(), msg.size(), bad));

  // 篡改消息
  const Bytes msg2 = from_hex("73");
  CHECK_TRUE(!Ed25519::verify(pub, msg2.data(), msg2.size(), sig));

  // 换公钥（另一个合法公钥）
  const Bytes other_seed = from_hex("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60");
  std::uint8_t other_pub[32];
  Ed25519::public_key(other_pub, other_seed.data());
  CHECK_TRUE(!Ed25519::verify(other_pub, msg.data(), msg.size(), sig));
}

HICAR7_TEST(ed25519_rejects_non_canonical_s_and_bad_points) {
  const Bytes seed = from_hex("4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb");
  const Bytes msg = from_hex("72");
  std::uint8_t pub[32];
  std::uint8_t sig[64];
  Ed25519::public_key(pub, seed.data());
  Ed25519::sign(sig, seed.data(), msg.data(), msg.size());

  // S = L（非规范：S 必须 < L）→ 必须拒
  std::uint8_t bad[64];
  for (int i = 0; i < 64; ++i) bad[i] = sig[i];
  const Bytes L = from_hex("edd3f55c1a631258d69cf7a2def9de1400000000000000000000000000000010");
  for (int i = 0; i < 32; ++i) bad[32 + i] = L[i];
  CHECK_TRUE(!Ed25519::verify(pub, msg.data(), msg.size(), bad));

  // 公钥不是合法点（全 0xFF 的 y 解码后不在曲线上或为非规范）→ 必须拒
  std::uint8_t bad_pub[32];
  for (int i = 0; i < 32; ++i) bad_pub[i] = 0xFF;
  CHECK_TRUE(!Ed25519::verify(bad_pub, msg.data(), msg.size(), sig));
}

HICAR7_TEST(ed25519_sign_verify_random_round_trip) {
  for (int i = 0; i < 4; ++i) {
    const Bytes seed = random_bytes(32);
    const Bytes msg = random_bytes(static_cast<std::size_t>(1 + (rng_next() % 200)));
    std::uint8_t pub[32];
    std::uint8_t sig[64];
    Ed25519::public_key(pub, seed.data());
    Ed25519::sign(sig, seed.data(), msg.data(), msg.size());
    CHECK_TRUE(Ed25519::verify(pub, msg.data(), msg.size(), sig));
    // 改一位消息必须失败
    Bytes msg2 = msg;
    msg2[0] ^= 0x01;
    CHECK_TRUE(!Ed25519::verify(pub, msg2.data(), msg2.size(), sig));
  }
}
