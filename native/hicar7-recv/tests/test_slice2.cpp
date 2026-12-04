// SPDX-License-Identifier: GPL-3.0-only
// 镜像 OpenHC (GPL-3.0-only) 的 Kotlin 测试（切片 2）：
//   core/common/codec/Utf8Test.kt、Ipv4TextTest.kt、JsonCodecTest.kt、ReceiveBufferTest.kt
// 期望值逐条照抄上游。两处记录在案的差异：
//   1) 随机用例用本地确定性 xorshift，而非 java.util.Random(seed)（PRNG 不同）。
//   2) 上游 assertSame(first, buffer.array) 检查的是 Kotlin 数组对象同一性；C++
//      改为检查底层存储指针：搬移不换存储、扩容换存储。
#include "common/byte_reader.h"
#include "common/bytes.h"
#include "common/error.h"
#include "common/ipv4_text.h"
#include "common/json.h"
#include "common/receive_buffer.h"
#include "common/utf8.h"

#include "check.h"

#include <cstdint>
#include <string>
#include <vector>

using hicar7::common::Bytes;
using hicar7::common::IndexError;
using hicar7::common::Ipv4Text;
using hicar7::common::JsonCodec;
using hicar7::common::JsonValue;
using hicar7::common::MalformedMessage;
using hicar7::common::RangeError;
using hicar7::common::ReceiveBuffer;
using hicar7::common::Utf8;
using hicar7::common::Utf8Error;

namespace {

std::uint64_t rng_state2 = 0x2545F4914F6CDD1Dull;

std::uint64_t rng_next() {
  rng_state2 ^= rng_state2 << 13;
  rng_state2 ^= rng_state2 >> 7;
  rng_state2 ^= rng_state2 << 17;
  return rng_state2;
}

std::uint32_t rng_below(std::uint32_t bound) {
  return bound == 0 ? 0 : static_cast<std::uint32_t>(rng_next() % bound);
}

} // namespace

// ------------------------------------------------------------------ Utf8Test

HICAR7_TEST(utf8_decodes_valid_text) {
  const Bytes empty;
  CHECK_EQ(Utf8::decode_strict(empty), std::string(""));
  CHECK_EQ(Utf8::decode_strict(Bytes{'O', 'p', 'e', 'n', 'H', 'C'}), std::string("OpenHC"));
  const Bytes cjk = hicar7::common::from_hex("e6b58be8af95"); // "测试"
  CHECK_EQ(Utf8::decode_strict(cjk), std::string("测试"));
  const Bytes emoji = hicar7::common::from_hex("f09f9880"); // U+1F600
  CHECK_EQ(Utf8::decode_strict(emoji), std::string("\U0001F600"));
}

HICAR7_TEST(utf8_honours_offset_and_length) {
  Bytes data{0xFF};
  const Bytes cjk = hicar7::common::from_hex("e8bda6e69cba"); // "车机"
  data.insert(data.end(), cjk.begin(), cjk.end());
  data.push_back(0xFF);
  CHECK_EQ(Utf8::decode_strict(data.data(), data.size(), 1, data.size() - 2), std::string("车机"));
  CHECK_EQ(Utf8::decode_strict(data.data(), data.size(), 1, 0), std::string(""));
}

HICAR7_TEST(utf8_rejects_malformed_sequences) {
  const char* bad[] = {
      "ff",       // 不可能出现的字节
      "80",       // 孤立的后续字节
      "c0af",     // 非最短编码
      "eda080",   // 代理项码位 U+D800
      "e6b5",     // 截断的三字节字符
      "f4908080", // 超过 U+10FFFF
      "41ff42",   // 中间夹着坏字节
  };
  for (const char* hex : bad) {
    const Bytes data = hicar7::common::from_hex(hex);
    CHECK_THROWS(Utf8Error, Utf8::decode_strict(data));
  }
}

HICAR7_TEST(utf8_rejects_bad_range) {
  const Bytes three(3);
  CHECK_THROWS(RangeError, Utf8::decode_strict(three.data(), three.size(), 2, 2));
}

// -------------------------------------------------------------- Ipv4TextTest

HICAR7_TEST(ipv4_accepts_canonical_dotted_decimal) {
  const char* good[] = {"0.0.0.0",       "192.0.2.10",       "192.168.66.100",
                        "10.123.200.254", "255.255.255.255", "1.2.3.4"};
  for (const char* ip : good) CHECK_TRUE(Ipv4Text::is_canonical(ip));
}

HICAR7_TEST(ipv4_rejects_everything_else) {
  const char* bad[] = {
      "",            "1.2.3",        "1.2.3.4.5",     "1..3.4",      ".1.2.3",
      "1.2.3.",      "192.168.066.100", "01.2.3.4",   "00.1.1.1",    "256.1.1.1",
      "1.2.3.999",   "1000.1.1.1",   ("\uFF11" "92.168.66.100"), // 全角数字１（U+FF11）
      "1.2.3.a",     "+1.2.3.4",     "-1.2.3.4",      " 1.2.3.4",    "1.2.3.4 ",
  };
  for (const char* ip : bad) CHECK_TRUE(!Ipv4Text::is_canonical(ip));
}

// ------------------------------------------------------------- JsonCodecTest

HICAR7_TEST(json_parses_any_element) {
  const JsonValue one = JsonCodec::parse("1", "数字");
  CHECK_TRUE(one.is_number());
  CHECK_EQ(one.text(), std::string("1"));

  const JsonValue arr = JsonCodec::parse("[1, \"a\"]", "数组");
  CHECK_TRUE(arr.is_array());
  CHECK_EQ(arr.items().size(), std::size_t{2});

  const JsonValue obj = JsonCodec::parse_object(" {\"k\": \"中文\", \"n\": 2} ", "对象");
  CHECK_TRUE(obj.is_object());
  const JsonValue* k = obj.find("k");
  CHECK_TRUE(k != nullptr);
  if (k != nullptr) CHECK_EQ(k->text(), std::string("中文"));
  const JsonValue* n = obj.find("n");
  CHECK_TRUE(n != nullptr);
  if (n != nullptr) CHECK_EQ(n->text(), std::string("2"));
}

HICAR7_TEST(json_malformed_text_reported_without_original) {
  const char* bad[] = {"{\"secret\":", "", "{} {}", "{'a':1}", "[1,]"};
  for (const char* text : bad) {
    bool caught = false;
    try {
      (void)JsonCodec::parse(text, "测试消息");
    } catch (const MalformedMessage& e) {
      caught = true;
      CHECK_EQ(std::string(e.what()), std::string("测试消息 不是合法 JSON"));
    }
    CHECK_TRUE(caught);
  }
  bool caught = false;
  try {
    (void)JsonCodec::parse_object("{\"secret-token\"", "测试消息");
  } catch (const MalformedMessage& e) {
    caught = true;
    CHECK_TRUE(std::string(e.what()).find("secret") == std::string::npos);
  }
  CHECK_TRUE(caught);
}

HICAR7_TEST(json_parse_object_rejects_other_elements) {
  const char* other[] = {"[]", "1", "\"s\"", "null", "true"};
  for (const char* text : other) {
    bool caught = false;
    try {
      (void)JsonCodec::parse_object(text, "测试消息");
    } catch (const MalformedMessage& e) {
      caught = true;
      CHECK_EQ(std::string(e.what()), std::string("测试消息 不是 JSON 对象"));
    }
    CHECK_TRUE(caught);
  }
}

HICAR7_TEST(json_encodes_compact_utf8) {
  JsonValue json = JsonValue::make_object();
  json.put("cmdId", JsonValue::make_string("9"));
  json.put("name", JsonValue::make_string("车机 \"A\""));
  json.put("n", JsonValue::make_number("-1"));
  const std::string expected = "{\"cmdId\":\"9\",\"name\":\"车机 \\\"A\\\"\",\"n\":-1}";
  const Bytes bytes = JsonCodec::encode_to_utf8(json);
  CHECK_EQ(std::string(bytes.begin(), bytes.end()), expected);
  CHECK_TRUE(JsonCodec::parse(expected, "回读") == json);
}

HICAR7_TEST(json_escapes_control_chars_and_round_trips_unicode_escapes) {
  JsonValue s = JsonValue::make_string(std::string("a\nb\tc"));
  CHECK_EQ(JsonCodec::encode_compact(s), std::string("\"a\\nb\\tc\""));

  // \u 转义：BMP 与代理项对（U+1F600）
  const JsonValue bmp = JsonCodec::parse("\"\\u4e2d\"", "转义");
  CHECK_EQ(bmp.text(), std::string("中"));
  const JsonValue pair = JsonCodec::parse("\"\\ud83d\\ude00\"", "代理项对");
  CHECK_EQ(pair.text(), std::string("\U0001F600"));
  // 孤立低代理项非法
  CHECK_THROWS(MalformedMessage, JsonCodec::parse("\"\\ude00\"", "坏代理项"));
  // 数字字面量保持原样
  CHECK_EQ(JsonCodec::encode_compact(JsonCodec::parse("1.50e2", "数字")), std::string("1.50e2"));
}

// ---------------------------------------------------------- ReceiveBufferTest

HICAR7_TEST(rb_compacts_before_growing) {
  ReceiveBuffer buffer(8);
  const std::uint8_t* first = buffer.array().data();
  Bytes six(6);
  for (int i = 0; i < 6; ++i) six[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i);
  buffer.append(six);
  buffer.consume(4);
  CHECK_EQ(buffer.start(), std::size_t{4});
  // 剩 2 字节 + 新来 5 字节 = 7，不超过 8：搬到开头，不换数组。
  buffer.append(Bytes{10, 11, 12, 13, 14});
  CHECK_TRUE(first == buffer.array().data());
  CHECK_EQ(buffer.start(), std::size_t{0});
  CHECK_EQ(buffer.end(), std::size_t{7});
  CHECK_EQ(buffer.copy(0, 7), Bytes({4, 5, 10, 11, 12, 13, 14}));
}

HICAR7_TEST(rb_grows_by_doubling) {
  ReceiveBuffer buffer(4);
  const std::uint8_t* first = buffer.array().data();
  Bytes data(1000);
  for (int i = 0; i < 1000; ++i) data[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i);
  buffer.append(data.data(), data.size(), 0, 3);
  buffer.consume(1);
  // 剩 2 字节 + 新来 9 字节 = 11：容量 4 → 8 → 16。
  buffer.append(data.data(), data.size(), 3, 9);
  CHECK_TRUE(first != buffer.array().data());
  CHECK_EQ(buffer.array().size(), std::size_t{16});
  CHECK_EQ(buffer.size(), std::size_t{11});
  Bytes expect(data.begin() + 1, data.begin() + 12);
  CHECK_EQ(buffer.copy(0, 11), expect);
}

HICAR7_TEST(rb_reads_are_relative_to_start) {
  ReceiveBuffer buffer;
  buffer.append(hicar7::common::from_hex("ff0102030405060708"));
  buffer.consume(1);
  CHECK_EQ(buffer.byte_at(0), 1);
  CHECK_EQ(buffer.byte_at(7), 8);
  CHECK_EQ(buffer.u32_le(0), 0x04030201u);
  CHECK_EQ(buffer.u32_be(4), 0x05060708u);
  CHECK_EQ(buffer.copy(2, 2), Bytes({3, 4}));
  CHECK_EQ(buffer.array()[buffer.start()], static_cast<std::uint8_t>(1));
  CHECK_EQ(buffer.end(), buffer.start() + 8);
}

HICAR7_TEST(rb_unsigned_reads) {
  ReceiveBuffer buffer;
  buffer.append(hicar7::common::from_hex("ffffffff80"));
  CHECK_EQ(buffer.byte_at(0), 0xFF);
  CHECK_EQ(buffer.u32_le(0), 0xFFFFFFFFu);
  CHECK_EQ(buffer.u32_be(1), 0xFFFFFF80u);
}

HICAR7_TEST(rb_consuming_everything_rewinds) {
  ReceiveBuffer buffer(16);
  buffer.append(Bytes(10));
  buffer.consume(10);
  CHECK_EQ(buffer.size(), std::size_t{0});
  CHECK_EQ(buffer.start(), std::size_t{0});
  CHECK_EQ(buffer.end(), std::size_t{0});
  buffer.append(Bytes(3));
  buffer.clear();
  CHECK_EQ(buffer.size(), std::size_t{0});
  CHECK_EQ(buffer.start(), std::size_t{0});
}

HICAR7_TEST(rb_append_honours_offset_and_length) {
  ReceiveBuffer buffer;
  buffer.append(Bytes{1, 2, 3, 4, 5}.data(), 5, 1, 3);
  buffer.append(Bytes{9}.data(), 1, 1, 0);
  CHECK_EQ(buffer.copy(0, buffer.size()), Bytes({2, 3, 4}));
}

HICAR7_TEST(rb_random_operations_match_model) {
  ReceiveBuffer buffer(16);
  Bytes model;
  int next = 0;
  for (int iter = 0; iter < 2000; ++iter) {
    if (rng_below(3) != 0) {
      const std::uint32_t n = rng_below(300);
      Bytes chunk(n);
      for (std::uint32_t i = 0; i < n; ++i) chunk[i] = static_cast<std::uint8_t>(next + static_cast<int>(i));
      next += static_cast<int>(n);
      buffer.append(chunk);
      model.insert(model.end(), chunk.begin(), chunk.end());
    } else if (!model.empty()) {
      const std::uint32_t n = rng_below(static_cast<std::uint32_t>(model.size()) + 1);
      CHECK_EQ(buffer.copy(0, n), Bytes(model.begin(), model.begin() + n));
      buffer.consume(n);
      model.erase(model.begin(), model.begin() + n);
    }
    CHECK_EQ(buffer.size(), model.size());
  }
  CHECK_EQ(buffer.copy(0, buffer.size()), model);
}

HICAR7_TEST(rb_rejects_bad_arguments) {
  CHECK_THROWS(RangeError, ReceiveBuffer(0));
  ReceiveBuffer buffer;
  const Bytes four(4);
  CHECK_THROWS(RangeError, buffer.append(four.data(), four.size(), 3, 2));
  CHECK_THROWS(RangeError, buffer.append(four.data(), four.size(), 5, 1));
  CHECK_THROWS(RangeError, buffer.append(four.data(), four.size(), 1, 99));
  buffer.append(four);
  CHECK_THROWS(RangeError, buffer.consume(5));
  CHECK_THROWS(IndexError, buffer.byte_at(4));
  CHECK_THROWS(IndexError, buffer.u32_le(1));
  CHECK_THROWS(IndexError, buffer.u32_be(1));
  CHECK_THROWS(IndexError, buffer.copy(2, 3));
  CHECK_EQ(buffer.size(), std::size_t{4});
}
