// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/codec/JsonCodec.kt（上游用 kotlinx.serialization）。
//
// 对端 JSON 的解析和本机 JSON 的输出。
// · 解析失败统一抛 MalformedMessage，**异常信息只含调用方给的说明 what**：不带原文，也不挂解析库的异常
//   ——它的消息里带着 JSON 原文，可能有设备标识、名称、文件名。
// · 对象成员保持插入顺序（与 kotlinx 的 JsonObject 一致），输出紧凑、无多余空白。
// · 与 kotlinx 默认配置一致：严格模式（不接受单引号、尾逗号、注释），非 ASCII 原样输出不转义，
//   控制字符与 " \ 按 JSON 规则转义。
#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "common/bytes.h"

namespace hicar7::common {

class JsonValue {
public:
  enum class Kind { Null, Bool, Number, String, Array, Object };

  JsonValue() = default;

  static JsonValue make_null() { return JsonValue(); }
  static JsonValue make_bool(bool v);
  // literal 是数字的原始文本（解析时保留，输出时原样写回）
  static JsonValue make_number(std::string literal);
  static JsonValue make_string(std::string utf8);
  static JsonValue make_array();
  static JsonValue make_object();

  Kind kind() const { return kind_; }
  bool is_null() const { return kind_ == Kind::Null; }
  bool is_object() const { return kind_ == Kind::Object; }
  bool is_array() const { return kind_ == Kind::Array; }
  bool is_string() const { return kind_ == Kind::String; }
  bool is_number() const { return kind_ == Kind::Number; }
  bool is_bool() const { return kind_ == Kind::Bool; }

  bool as_bool() const { return bool_; }
  const std::string& text() const { return text_; } // Number 的字面量 / String 的 UTF-8 内容
  const std::vector<JsonValue>& items() const { return items_; }
  std::vector<JsonValue>& items() { return items_; }
  const std::vector<std::pair<std::string, JsonValue>>& members() const { return members_; }
  std::vector<std::pair<std::string, JsonValue>>& members() { return members_; }

  // 追加一个对象成员（保持顺序）。不是对象时抛 RangeError。
  void put(const std::string& key, JsonValue value);
  // 取对象成员；不存在或不是对象返回 nullptr。
  const JsonValue* find(const std::string& key) const;

  bool operator==(const JsonValue& other) const;

private:
  Kind kind_ = Kind::Null;
  bool bool_ = false;
  std::string text_;
  std::vector<JsonValue> items_;
  std::vector<std::pair<std::string, JsonValue>> members_;
};

struct JsonCodec {
  // 解析一段 JSON 文本（对象、数组、标量都可以）。不是合法 JSON 抛
  // MalformedMessage("<what> 不是合法 JSON")。
  static JsonValue parse(const std::string& text, const std::string& what);

  // 解析一个 JSON 对象：不是合法 JSON 抛 "…不是合法 JSON"，顶层不是对象抛 "…不是 JSON 对象"。
  static JsonValue parse_object(const std::string& text, const std::string& what);

  // 紧凑格式（键顺序保持，无空白）。
  static std::string encode_compact(const JsonValue& value);

  // 紧凑格式再编码成 UTF-8 字节。
  static Bytes encode_to_utf8(const JsonValue& value);
};

} // namespace hicar7::common
