// SPDX-License-Identifier: GPL-3.0-only
// 镜像 OpenHC (GPL-3.0-only) 的 Kotlin 测试：core/common 的 CodecTest.kt、
// codec/EaTest.kt、codec/Crc16ArcTest.kt。期望值逐条照抄上游。
//
// 记录在案的两处差异（见 docs/porting-notes.md）：
//  1) 上游用 java.util.Random(seed) 生成随机用例；C++ 没有同款 PRNG，这里改用
//     本地确定性 xorshift，验证的是"同一段数据下查表结果 == 逐位定义结果"（等价命题），
//     而不是复现 Java 的那串字节。
//  2) 上游的 info/error 文案保留为中文原文，便于与上游日志对照。
#include "common/byte_reader.h"
#include "common/byte_writer.h"
#include "common/bytes.h"
#include "common/crc16_arc.h"
#include "common/ea.h"
#include "common/error.h"

#include "check.h"

#include <cstdint>
#include <string>
#include <vector>

using hicar7::common::ByteReader;
using hicar7::common::Bytes;
using hicar7::common::ByteWriter;
using hicar7::common::Crc16Arc;
using hicar7::common::Ea;
using hicar7::common::MalformedMessage;
using hicar7::common::RangeError;

namespace {

std::uint64_t rng_state = 88172645463325252ull;

std::uint64_t next_u64() {
  rng_state ^= rng_state << 13;
  rng_state ^= rng_state >> 7;
  rng_state ^= rng_state << 17;
  return rng_state;
}

Bytes random_bytes(std::size_t n) {
  Bytes out(n);
  for (std::size_t i = 0; i < n; ++i) out[i] = static_cast<std::uint8_t>(next_u64() & 0xFFu);
  return out;
}

} // namespace

// ---------------------------------------------------------------- CodecTest

HICAR7_TEST(codec_hex_round_trip) {
  const Bytes data = {0x00, 0x0F, 0x7F, 0x80, 0xFF};
  CHECK_EQ(hicar7::common::to_hex(data), std::string("000f7f80ff"));
  CHECK_EQ(hicar7::common::to_hex(data, true), std::string("000F7F80FF"));
  CHECK_EQ(hicar7::common::from_hex("000F7f80ff"), data);
  CHECK_THROWS(RangeError, hicar7::common::from_hex("abc"));
  CHECK_THROWS(RangeError, hicar7::common::from_hex("zz"));
}

HICAR7_TEST(codec_base64_rfc4648_vectors) {
  struct Vec {
    const char* plain;
    const char* encoded;
  };
  const Vec vectors[] = {
      {"", ""},           {"f", "Zg=="},       {"fo", "Zm8="},
      {"foo", "Zm9v"},    {"foob", "Zm9vYg=="}, {"fooba", "Zm9vYmE="},
      {"foobar", "Zm9vYmFy"},
  };
  for (const auto& v : vectors) {
    const Bytes plain(reinterpret_cast<const std::uint8_t*>(v.plain),
                      reinterpret_cast<const std::uint8_t*>(v.plain) + std::string(v.plain).size());
    CHECK_EQ(hicar7::common::base64_encode(plain), std::string(v.encoded));
    CHECK_EQ(hicar7::common::base64_decode(v.encoded), plain);
  }
}

HICAR7_TEST(codec_base64_rejects_malformed) {
  CHECK_THROWS(RangeError, hicar7::common::base64_decode("Zg="));
  CHECK_THROWS(RangeError, hicar7::common::base64_decode("Z=g="));
  CHECK_THROWS(RangeError, hicar7::common::base64_decode("===="));
  CHECK_THROWS(RangeError, hicar7::common::base64_decode("Zm9*"));
}

HICAR7_TEST(codec_base64_all_byte_values) {
  Bytes data(256);
  for (int i = 0; i < 256; ++i) data[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i);
  CHECK_EQ(hicar7::common::base64_decode(hicar7::common::base64_encode(data)), data);
}

HICAR7_TEST(codec_reader_writer_round_trip) {
  const Bytes bytes = ByteWriter(4)
                          .u8(0xAB)
                          .u16_be(0x1234)
                          .u16_le(0x1234)
                          .u32_be(0xDEADBEEF)
                          .u32_le(0xDEADBEEF)
                          .bytes(Bytes{1, 2, 3})
                          .to_bytes();
  CHECK_EQ(hicar7::common::to_hex(bytes), std::string("ab12343412deadbeefefbeadde010203"));

  ByteReader r(bytes);
  CHECK_EQ(r.u8(), 0xAB);
  CHECK_EQ(r.u16_be(), 0x1234);
  CHECK_EQ(r.u16_le(), 0x1234);
  CHECK_EQ(r.u32_be(), 0xDEADBEEFu);
  CHECK_EQ(r.u32_le(), 0xDEADBEEFu);
  CHECK_EQ(r.rest(), Bytes({1, 2, 3}));
  CHECK_EQ(r.remaining(), std::size_t{0});
}

HICAR7_TEST(codec_reader_throws_on_short_data) {
  const Bytes data = {1, 2, 3};
  ByteReader r(data, 1);
  CHECK_EQ(r.remaining(), std::size_t{2});
  CHECK_THROWS(MalformedMessage, r.u32_be());
  CHECK_EQ(r.position(), std::size_t{1}); // 越界时不应移动读位置
  CHECK_THROWS(MalformedMessage, r.bytes(3));
}

HICAR7_TEST(codec_writer_rejects_out_of_range) {
  CHECK_THROWS(RangeError, ByteWriter().u8(256));
  // u16_be/u16_le 形参为无符号，-1 在 C++ 侧不成立；改用超上界的 0x10000 验证同一条规则。
  CHECK_THROWS(RangeError, ByteWriter().u16_be(0x10000));
  CHECK_THROWS(RangeError, ByteWriter().u16_le(0x10000));
}

// ------------------------------------------------------------- Crc16ArcTest

HICAR7_TEST(crc16_standard_check_value) {
  const std::string s = "123456789";
  CHECK_EQ(Crc16Arc::compute(reinterpret_cast<const std::uint8_t*>(s.data()), s.size()),
           static_cast<std::uint16_t>(0xBB3D));
  CHECK_EQ(Crc16Arc::compute(nullptr, 0), static_cast<std::uint16_t>(0));
  CHECK_EQ(Crc16Arc::compute((const std::uint8_t*)nullptr, 0, 0, 0), static_cast<std::uint16_t>(0));
}

HICAR7_TEST(crc16_synthetic_pattern_vector) {
  // 第 i 个字节 = (7i + 3) mod 256，共 64 字节；期望值来自上游测试。
  Bytes pattern(64);
  for (int i = 0; i < 64; ++i) pattern[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>((i * 7 + 3) & 0xFF);
  CHECK_EQ(Crc16Arc::compute(pattern.data(), pattern.size()), static_cast<std::uint16_t>(0x412E));
}

HICAR7_TEST(crc16_honours_offset_and_length) {
  const std::string s = "123456789";
  Bytes padded = {9, 9};
  padded.insert(padded.end(), s.begin(), s.end());
  padded.push_back(9);
  CHECK_EQ(Crc16Arc::compute(padded.data(), padded.size(), 2, 9), static_cast<std::uint16_t>(0xBB3D));
  Bytes tail(padded.begin() + 2, padded.end());
  CHECK_EQ(Crc16Arc::compute(padded.data(), padded.size(), 2, padded.size() - 2),
           Crc16Arc::compute(tail.data(), tail.size()));
  CHECK_EQ(Crc16Arc::compute(padded.data(), padded.size(), padded.size(), 0),
           static_cast<std::uint16_t>(0));
}

HICAR7_TEST(crc16_matches_bitwise_definition) {
  const std::size_t sizes[] = {1, 2, 15, 16, 17, 255, 1000};
  for (std::size_t n : sizes) {
    const Bytes data = random_bytes(n);
    std::uint16_t crc = 0;
    for (std::uint8_t b : data) {
      crc = static_cast<std::uint16_t>(crc ^ b);
      for (int i = 0; i < 8; ++i) {
        crc = (crc & 1u) ? static_cast<std::uint16_t>((crc >> 1) ^ 0xA001u)
                         : static_cast<std::uint16_t>(crc >> 1);
      }
    }
    CHECK_EQ(Crc16Arc::compute(data.data(), data.size()), crc);
  }
}

HICAR7_TEST(crc16_rejects_bad_range) {
  const Bytes data(4);
  CHECK_THROWS(RangeError, Crc16Arc::compute(data.data(), data.size(), 0, 5));
  CHECK_THROWS(RangeError, Crc16Arc::compute(data.data(), data.size(), 3, 2));
  CHECK_THROWS(RangeError, Crc16Arc::compute(data.data(), data.size(), 4, 1));
}

// ------------------------------------------------------------------- EaTest

HICAR7_TEST(ea_encode_and_decode_vectors) {
  struct Vec {
    std::int32_t value;
    const char* encoded;
  };
  const Vec vectors[] = {
      {0, "80"},          {1, "81"},          {2, "82"},
      {101, "e5"},        {105, "e9"},        {127, "ff"},
      {128, "0081"},      {155, "1b81"},      {300, "2c82"},
      {16383, "7fff"},    {16384, "000081"},  {65535, "7f7f83"},
      {2097151, "7f7fff"},{2097152, "00000081"},{268435455, "7f7f7fff"},
  };
  for (const auto& v : vectors) {
    const Bytes encoded = hicar7::common::from_hex(v.encoded);
    CHECK_EQ(hicar7::common::to_hex(Ea::encode(v.value)), std::string(v.encoded));
    CHECK_EQ(Ea::encoded_size(v.value), static_cast<int>(encoded.size()));
    CHECK_EQ(hicar7::common::to_hex(ByteWriter().ea(v.value).to_bytes()), std::string(v.encoded));

    const std::int64_t packed = Ea::decode(encoded.data(), encoded.size(), 0, encoded.size());
    CHECK_EQ(Ea::value_of(packed), v.value);
    CHECK_EQ(Ea::size_of(packed), static_cast<int>(encoded.size()));

    // 前后夹着别的字节：只读自己那几个。
    Bytes padded = {0x55};
    padded.insert(padded.end(), encoded.begin(), encoded.end());
    padded.push_back(0x81);
    const std::int64_t inner = Ea::decode(padded.data(), padded.size(), 1, padded.size());
    CHECK_EQ(Ea::value_of(inner), v.value);
    CHECK_EQ(Ea::size_of(inner), static_cast<int>(encoded.size()));

    ByteReader reader(padded, 1);
    CHECK_EQ(reader.ea(), v.value);
    CHECK_EQ(reader.position(), std::size_t{1} + encoded.size());
  }
}

HICAR7_TEST(ea_constants) {
  CHECK_EQ(Ea::MAX_VALUE, static_cast<std::int32_t>((1 << 28) - 1));
  CHECK_EQ(Ea::MAX_BYTES, 4);
}

HICAR7_TEST(ea_need_more_vs_unterminated) {
  const Bytes empty;
  CHECK_EQ(Ea::decode(nullptr, 0, 0, 0), Ea::NEED_MORE);
  const Bytes one = hicar7::common::from_hex("00");
  CHECK_EQ(Ea::decode(one.data(), one.size(), 0, 1), Ea::NEED_MORE);
  const Bytes three = hicar7::common::from_hex("000000");
  CHECK_EQ(Ea::decode(three.data(), three.size(), 0, 3), Ea::NEED_MORE);
  const Bytes two = hicar7::common::from_hex("0081");
  CHECK_EQ(Ea::decode(two.data(), two.size(), 0, 1), Ea::NEED_MORE);
  CHECK_EQ(Ea::decode(two.data(), two.size(), 1, 1), Ea::NEED_MORE);
  const Bytes four = hicar7::common::from_hex("00000000");
  CHECK_EQ(Ea::decode(four.data(), four.size(), 0, 4), Ea::UNTERMINATED);
  const Bytes five = hicar7::common::from_hex("7f7f7f7f81");
  CHECK_EQ(Ea::decode(five.data(), five.size(), 0, 5), Ea::UNTERMINATED);
  const Bytes five2 = hicar7::common::from_hex("aa7f7f7f7f");
  CHECK_EQ(Ea::decode(five2.data(), five2.size(), 1, 5), Ea::UNTERMINATED);
}

HICAR7_TEST(ea_decode_rejects_bad_range) {
  const Bytes two(2);
  CHECK_THROWS(RangeError, Ea::decode(two.data(), two.size(), 0, 3));
}

HICAR7_TEST(ea_non_minimal_encodings_are_accepted) {
  // ByteReader 不持有缓冲区：必须用具名 Bytes（`ByteReader(from_hex(...))` 已被删除重载拦下）
  const Bytes two_bytes = hicar7::common::from_hex("0080");
  ByteReader two_reader(two_bytes);
  CHECK_EQ(two_reader.ea(), 0);
  const Bytes three_bytes = hicar7::common::from_hex("050080");
  ByteReader three_reader(three_bytes);
  CHECK_EQ(three_reader.ea(), 5);
  const Bytes four = hicar7::common::from_hex("00000080");
  const std::int64_t packed = Ea::decode(four.data(), four.size(), 0, 4);
  CHECK_EQ(Ea::value_of(packed), 0);
  CHECK_EQ(Ea::size_of(packed), 4);
}

HICAR7_TEST(ea_encode_rejects_out_of_range) {
  const std::int32_t bad[] = {-1, Ea::MAX_VALUE + 1, 2147483647};
  for (std::int32_t v : bad) {
    CHECK_THROWS(RangeError, Ea::encode(v));
    CHECK_THROWS(RangeError, Ea::encoded_size(v));
    CHECK_THROWS(RangeError, ByteWriter().ea(v));
  }
}

HICAR7_TEST(ea_reader_failures_keep_position) {
  // 注意：ByteReader 不持有缓冲区（见 byte_reader.h 的生命周期说明），
  // 这里必须把字节放进具名局部变量，不能直接传 from_hex(...) 的临时对象。
  const Bytes truncated_bytes = hicar7::common::from_hex("aa0000");
  ByteReader truncated(truncated_bytes, 1);
  bool caught = false;
  try {
    (void)truncated.ea();
  } catch (const MalformedMessage& e) {
    caught = true;
    CHECK_EQ(std::string(e.what()), std::string("EA 变长整数被截断（位置 3）"));
  }
  CHECK_TRUE(caught);
  CHECK_EQ(truncated.position(), std::size_t{1});

  const Bytes unterminated_bytes = hicar7::common::from_hex("7f7f7f7f81");
  ByteReader unterminated(unterminated_bytes);
  caught = false;
  try {
    (void)unterminated.ea();
  } catch (const MalformedMessage& e) {
    caught = true;
    CHECK_EQ(std::string(e.what()), std::string("EA 变长整数连续 4 字节都没有终止位（位置 4）"));
  }
  CHECK_TRUE(caught);
  CHECK_EQ(unterminated.position(), std::size_t{0});

  const Bytes none;
  ByteReader empty(none);
  CHECK_THROWS(MalformedMessage, empty.ea());
}

HICAR7_TEST(ea_random_values_round_trip) {
  const std::int32_t specials[] = {0, 127, 128, Ea::MAX_VALUE};
  std::vector<std::int32_t> values;
  values.reserve(2000);
  for (std::int32_t v : specials) values.push_back(v);
  while (values.size() < 2000) {
    values.push_back(static_cast<std::int32_t>(next_u64() % (static_cast<std::uint64_t>(Ea::MAX_VALUE) + 1)));
  }
  ByteWriter w;
  for (std::int32_t v : values) w.ea(v);
  const Bytes encoded = w.to_bytes(); // 具名：ByteReader 不持有缓冲区
  ByteReader r(encoded);
  for (std::int32_t v : values) CHECK_EQ(r.ea(), v);
  CHECK_EQ(r.remaining(), std::size_t{0});
}
