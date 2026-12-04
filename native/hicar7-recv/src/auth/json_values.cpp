// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/auth/hichain/JsonValues.kt。
#include "auth/json_values.h"

#include "common/error.h"

#include <cmath>
#include <cstdlib>
#include <limits>

namespace hicar7::auth::hichain {
namespace {

constexpr char kHexLower[] = "0123456789abcdef";

char ascii_lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c; }

void quote_into(std::string& out, const std::string& value) {
  out.push_back('"');
  for (unsigned char c : value) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      default:
        if (c < 0x20) {
          out += "\\u00";
          out.push_back(kHexLower[(c >> 4) & 0x0F]);
          out.push_back(kHexLower[c & 0x0F]);
        } else {
          out.push_back(static_cast<char>(c));
        }
    }
  }
  out.push_back('"');
}

void write_into(std::string& out, const JsonValue& element) {
  switch (element.kind()) {
    case JsonValue::Kind::Null:
      out += "null";
      return;
    case JsonValue::Kind::Bool:
      out += element.as_bool() ? "true" : "false";
      return;
    case JsonValue::Kind::Number:
      out += element.text();
      return;
    case JsonValue::Kind::String:
      quote_into(out, element.text());
      return;
    case JsonValue::Kind::Array: {
      out.push_back('[');
      bool first = true;
      for (const JsonValue& item : element.items()) {
        if (!first) out.push_back(',');
        first = false;
        write_into(out, item);
      }
      out.push_back(']');
      return;
    }
    case JsonValue::Kind::Object: {
      out.push_back('{');
      bool first = true;
      for (const auto& kv : element.members()) {
        if (!first) out.push_back(',');
        first = false;
        quote_into(out, kv.first);
        out.push_back(':');
        write_into(out, kv.second);
      }
      out.push_back('}');
      return;
    }
  }
}

// Kotlin 的 content.toDoubleOrNull：只对数值型 primitive 有意义。
std::optional<double> primitive_number(const JsonValue* value) {
  if (value == nullptr || value->kind() != JsonValue::Kind::Number) return std::nullopt;
  const char* begin = value->text().c_str();
  char* end = nullptr;
  const double parsed = std::strtod(begin, &end);
  if (end == begin) return std::nullopt;
  // 允许结尾空白之外还有剩余字符时视为解析失败（与 toDoubleOrNull 的严格性一致）
  while (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r') ++end;
  if (*end != '\0') return std::nullopt;
  if (std::isnan(parsed)) return std::nullopt;
  return parsed;
}

} // namespace

JsonValue parse_json_object(const std::string& text, const std::string& what) {
  return common::JsonCodec::parse_object(text, what);
}

const JsonValue* field(const JsonValue& object, const std::string& name) {
  if (!object.is_object()) return nullptr;
  for (const auto& kv : object.members()) {
    if (kv.first.size() != name.size()) continue;
    bool same = true;
    for (std::size_t i = 0; i < name.size(); ++i) {
      if (ascii_lower(kv.first[i]) != ascii_lower(name[i])) {
        same = false;
        break;
      }
    }
    if (same) return &kv.second;
  }
  return nullptr;
}

std::optional<std::int32_t> number_as_int(const JsonValue* value) {
  const std::optional<double> parsed = primitive_number(value);
  if (!parsed) return std::nullopt;
  const double v = *parsed;
  constexpr double kMax = static_cast<double>(std::numeric_limits<std::int32_t>::max());
  constexpr double kMin = static_cast<double>(std::numeric_limits<std::int32_t>::min());
  if (v >= kMax) return std::numeric_limits<std::int32_t>::max();
  if (v <= kMin) return std::numeric_limits<std::int32_t>::min();
  return static_cast<std::int32_t>(v); // 向零截断
}

std::optional<std::int32_t> int_value(const JsonValue& object, const std::string& name) {
  return number_as_int(field(object, name));
}

std::optional<std::int32_t> strict_int(const JsonValue* value) {
  const std::optional<double> parsed = primitive_number(value);
  if (!parsed) return std::nullopt;
  const double v = *parsed;
  constexpr double kMax = static_cast<double>(std::numeric_limits<std::int32_t>::max());
  constexpr double kMin = static_cast<double>(std::numeric_limits<std::int32_t>::min());
  if (v != std::floor(v) || v > kMax || v < kMin) return std::nullopt;
  return static_cast<std::int32_t>(v);
}

std::optional<std::int32_t> strict_int_field(const JsonValue& object, const std::string& name) {
  return strict_int(field(object, name));
}

std::optional<std::string> string_or_null(const JsonValue* value) {
  if (value == nullptr || value->kind() != JsonValue::Kind::String) return std::nullopt;
  return value->text();
}

std::optional<std::string> string_value(const JsonValue& object, const std::string& name) {
  return string_or_null(field(object, name));
}

const JsonValue* object_value(const JsonValue& object, const std::string& name) {
  const JsonValue* found = field(object, name);
  return (found != nullptr && found->is_object()) ? found : nullptr;
}

std::optional<std::string> exact_string(const JsonValue& object, const std::string& name) {
  const JsonValue* found = object.is_object() ? object.find(name) : nullptr;
  return string_or_null(found);
}

std::optional<Bytes> decode_hex(const std::string& text, std::size_t max_bytes) {
  if (text.size() / 2 > max_bytes || text.size() % 2 != 0) return std::nullopt;
  Bytes out(text.size() / 2);
  for (std::size_t i = 0; i < out.size(); ++i) {
    const auto digit = [](char c) -> int {
      if (c >= '0' && c <= '9') return c - '0';
      if (c >= 'a' && c <= 'f') return c - 'a' + 10;
      if (c >= 'A' && c <= 'F') return c - 'A' + 10;
      return -1;
    };
    const char hi_c = text[i * 2];
    const char lo_c = text[i * 2 + 1];
    const int hi = digit(hi_c);
    const int lo = digit(lo_c);
    // 只认 ASCII 十六进制（Character.digit 也认全角数字等，这里不收）
    if (hi < 0 || lo < 0 || static_cast<unsigned char>(hi_c) > 0x7F ||
        static_cast<unsigned char>(lo_c) > 0x7F) {
      return std::nullopt;
    }
    out[i] = static_cast<std::uint8_t>((hi << 4) | lo);
  }
  return out;
}

std::optional<Bytes> hex_value(const JsonValue& object, const std::string& name, std::size_t max_bytes) {
  const std::optional<std::string> text = string_value(object, name);
  if (!text) return std::nullopt;
  return decode_hex(*text, max_bytes);
}

int json_object_end(const std::string& text, int start) {
  if (start < 0 || static_cast<std::size_t>(start) >= text.size() || text[static_cast<std::size_t>(start)] != '{') {
    return -1;
  }
  int depth = 0;
  bool in_string = false;
  bool escaped = false;
  for (int i = start; i < static_cast<int>(text.size()); ++i) {
    const char c = text[static_cast<std::size_t>(i)];
    if (in_string) {
      if (escaped) {
        escaped = false;
      } else if (c == '\\') {
        escaped = true;
      } else if (c == '"') {
        in_string = false;
      }
      continue;
    }
    switch (c) {
      case '"':
        in_string = true;
        break;
      case '{':
      case '[':
        ++depth;
        break;
      case '}':
      case ']':
        --depth;
        if (depth == 0) return i + 1;
        break;
      default:
        break;
    }
  }
  return -1;
}

std::string CompactJson::write(const JsonValue& element) {
  std::string out;
  write_into(out, element);
  return out;
}

std::string CompactJson::write_string_map(const std::vector<std::pair<std::string, std::string>>& map) {
  std::string out = "{";
  bool first = true;
  for (const auto& kv : map) {
    if (!first) out.push_back(',');
    first = false;
    quote_into(out, kv.first);
    out.push_back(':');
    quote_into(out, kv.second);
  }
  out.push_back('}');
  return out;
}

std::string CompactJson::quote(const std::string& value) {
  std::string out;
  quote_into(out, value);
  return out;
}

} // namespace hicar7::auth::hichain
