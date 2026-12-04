// SPDX-License-Identifier: GPL-3.0-only
// JSON 取值的语义锁：**对象成员在 members()、数组元素在 items()**，两边互不通用。
//
// 为什么值得单独一组测试：这是"静默为空"那一类 bug——把对象当数组读（或反过来）不会崩、
// 不会报错，只会得到空集合，协议解析于是悄悄少读一段。音频切片就踩过一次
// （{"multiPolicy":{...}} 被判成空），所以把它固化成断言。
#include "common/json.h"

#include "check.h"
#include "common/error.h"

#include <string>
#include <vector>

using hicar7::common::JsonCodec;
using hicar7::common::JsonValue;
using hicar7::common::MalformedMessage;

namespace {

JsonValue parse(const std::string& text) { return JsonCodec::parse(text, "测试"); }

} // namespace

HICAR7_TEST(json_object_members_are_not_items) {
  const JsonValue object = parse("{\"a\":1,\"b\":\"two\"}");
  CHECK_TRUE(object.is_object());
  CHECK_EQ(object.members().size(), std::size_t{2}); // 对象成员在这里
  CHECK_EQ(object.items().size(), std::size_t{0});   // **不是**在这里
  CHECK_EQ(object.members()[0].first, std::string("a"));
  CHECK_EQ(object.members()[1].first, std::string("b"));

  const JsonValue* a = object.find("a");
  CHECK_TRUE(a != nullptr && a->is_number() && a->text() == "1");
  const JsonValue* b = object.find("b");
  CHECK_TRUE(b != nullptr && b->is_string() && b->text() == "two");
  CHECK_TRUE(object.find("missing") == nullptr);
}

HICAR7_TEST(json_array_items_are_not_members) {
  const JsonValue array = parse("[1,2,3]");
  CHECK_TRUE(array.is_array());
  CHECK_EQ(array.items().size(), std::size_t{3});   // 数组元素在这里
  CHECK_EQ(array.members().size(), std::size_t{0}); // **不是**在这里
  CHECK_EQ(array.items()[0].text(), std::string("1"));
  CHECK_EQ(array.items()[2].text(), std::string("3"));
  // 数组没有"成员查找"：find 必须返回 nullptr，而不是悄悄给你第一个元素
  CHECK_TRUE(array.find("0") == nullptr);
  CHECK_TRUE(array.find("a") == nullptr);
}

HICAR7_TEST(json_nested_object_is_readable_by_find) {
  // 音频切片踩到的原形状：嵌套对象里的成员只能通过它的 members() 读
  const JsonValue root = parse("{\"multiPolicy\":{\"policy\":2},\"list\":[{\"x\":1}]}");
  const JsonValue* nested = root.find("multiPolicy");
  CHECK_TRUE(nested != nullptr && nested->is_object());
  if (nested != nullptr) {
    CHECK_EQ(nested->members().size(), std::size_t{1});
    const JsonValue* policy = nested->find("policy");
    CHECK_TRUE(policy != nullptr && policy->is_number() && policy->text() == "2");
    CHECK_EQ(nested->items().size(), std::size_t{0}); // 嵌套对象也不该从 items() 读
  }
  const JsonValue* list = root.find("list");
  CHECK_TRUE(list != nullptr && list->is_array());
  if (list != nullptr) {
    CHECK_EQ(list->items().size(), std::size_t{1});
    CHECK_EQ(list->members().size(), std::size_t{0});
    const JsonValue& element = list->items()[0];
    CHECK_TRUE(element.is_object());
    CHECK_EQ(element.members().size(), std::size_t{1});
  }
}

HICAR7_TEST(json_scalars_have_neither_items_nor_members) {
  const JsonValue number = parse("42");
  const JsonValue text = parse("\"hi\"");
  const JsonValue flag = parse("true");
  const JsonValue nothing = parse("null");
  CHECK_TRUE(number.is_number() && text.is_string() && flag.is_bool() && nothing.is_null());
  CHECK_EQ(number.items().size(), std::size_t{0});
  CHECK_EQ(number.members().size(), std::size_t{0});
  CHECK_EQ(text.items().size(), std::size_t{0});
  CHECK_EQ(text.members().size(), std::size_t{0});
  CHECK_TRUE(flag.as_bool());
  CHECK_TRUE(text.find("hi") == nullptr); // 标量也不是对象
}

HICAR7_TEST(json_round_trip_keeps_member_order) {
  // 成员顺序是契约的一部分（诊断/比较都按顺序读），编解码必须保序
  const std::string text = "{\"z\":1,\"a\":2,\"m\":3}";
  const JsonValue parsed = parse(text);
  CHECK_EQ(JsonCodec::encode_compact(parsed), text);
  const JsonValue again = parse(JsonCodec::encode_compact(parsed));
  CHECK_EQ(again.members().size(), std::size_t{3});
  CHECK_EQ(again.members()[0].first, std::string("z"));
  CHECK_EQ(again.members()[2].first, std::string("m"));
}

HICAR7_TEST(json_malformed_input_is_rejected_loudly) {
  const char* bad[] = {"{", "{\"a\":}", "[1,", "{\"a\" 1}", "\"unterminated"};
  for (const char* text : bad) {
    bool threw = false;
    try {
      (void)JsonCodec::parse(text, "测试");
    } catch (const MalformedMessage&) {
      threw = true;
    }
    CHECK_TRUE(threw);
  }
}
