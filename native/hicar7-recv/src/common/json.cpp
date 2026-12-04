// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/codec/JsonCodec.kt。
#include "common/json.h"

#include "common/error.h"

#include <cstdint>
#include <string>

namespace hicar7::common {

// ---------------------------------------------------------------- JsonValue

JsonValue JsonValue::make_bool(bool v) {
  JsonValue out;
  out.kind_ = Kind::Bool;
  out.bool_ = v;
  return out;
}

JsonValue JsonValue::make_number(std::string literal) {
  JsonValue out;
  out.kind_ = Kind::Number;
  out.text_ = std::move(literal);
  return out;
}

JsonValue JsonValue::make_string(std::string utf8) {
  JsonValue out;
  out.kind_ = Kind::String;
  out.text_ = std::move(utf8);
  return out;
}

JsonValue JsonValue::make_array() {
  JsonValue out;
  out.kind_ = Kind::Array;
  return out;
}

JsonValue JsonValue::make_object() {
  JsonValue out;
  out.kind_ = Kind::Object;
  return out;
}

void JsonValue::put(const std::string& key, JsonValue value) {
  if (kind_ != Kind::Object) {
    throw RangeError("不是 JSON 对象，不能放成员: " + key);
  }
  members_.emplace_back(key, std::move(value));
}

const JsonValue* JsonValue::find(const std::string& key) const {
  if (kind_ != Kind::Object) return nullptr;
  for (const auto& kv : members_) {
    if (kv.first == key) return &kv.second;
  }
  return nullptr;
}

bool JsonValue::operator==(const JsonValue& other) const {
  if (kind_ != other.kind_) return false;
  switch (kind_) {
  case Kind::Null:
    return true;
  case Kind::Bool:
    return bool_ == other.bool_;
  case Kind::Number:
  case Kind::String:
    return text_ == other.text_;
  case Kind::Array:
    return items_ == other.items_;
  case Kind::Object:
    return members_ == other.members_;
  }
  return false;
}

namespace {

// ---------------------------------------------------------------- 解析器

class Parser {
public:
  Parser(const std::string& text, const std::string& what) : text_(text), what_(what) {}

  JsonValue parse_document() {
    skip_ws();
    JsonValue v = parse_value();
    skip_ws();
    if (pos_ != text_.size()) fail();
    return v;
  }

private:
  [[noreturn]] void fail() const { throw MalformedMessage(what_ + " 不是合法 JSON"); }

  void skip_ws() {
    while (pos_ < text_.size()) {
      const char c = text_[pos_];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
        ++pos_;
      } else {
        return;
      }
    }
  }

  JsonValue parse_value() {
    if (pos_ >= text_.size()) fail();
    switch (text_[pos_]) {
    case '{':
      return parse_object();
    case '[':
      return parse_array();
    case '"':
      return JsonValue::make_string(parse_string());
    case 't':
      expect_literal("true");
      return JsonValue::make_bool(true);
    case 'f':
      expect_literal("false");
      return JsonValue::make_bool(false);
    case 'n':
      expect_literal("null");
      return JsonValue::make_null();
    default:
      return JsonValue::make_number(parse_number());
    }
  }

  void expect_literal(const char* lit) {
    for (const char* p = lit; *p != '\0'; ++p) {
      if (pos_ >= text_.size() || text_[pos_] != *p) fail();
      ++pos_;
    }
  }

  JsonValue parse_object() {
    ++pos_; // '{'
    JsonValue out = JsonValue::make_object();
    skip_ws();
    if (pos_ < text_.size() && text_[pos_] == '}') {
      ++pos_;
      return out;
    }
    while (true) {
      skip_ws();
      if (pos_ >= text_.size() || text_[pos_] != '"') fail(); // 键必须是双引号字符串
      const std::string key = parse_string();
      skip_ws();
      if (pos_ >= text_.size() || text_[pos_] != ':') fail();
      ++pos_;
      skip_ws();
      out.put(key, parse_value());
      skip_ws();
      if (pos_ >= text_.size()) fail();
      if (text_[pos_] == ',') {
        ++pos_;
        continue;
      }
      if (text_[pos_] == '}') {
        ++pos_;
        return out;
      }
      fail();
    }
  }

  JsonValue parse_array() {
    ++pos_; // '['
    JsonValue out = JsonValue::make_array();
    skip_ws();
    if (pos_ < text_.size() && text_[pos_] == ']') {
      ++pos_;
      return out;
    }
    while (true) {
      skip_ws();
      out.items().push_back(parse_value());
      skip_ws();
      if (pos_ >= text_.size()) fail();
      if (text_[pos_] == ',') {
        ++pos_;
        continue;
      }
      if (text_[pos_] == ']') {
        ++pos_;
        return out;
      }
      fail();
    }
  }

  static void append_utf8(std::string& out, std::uint32_t cp) {
    if (cp <= 0x7F) {
      out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
      out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
      out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
  }

  std::uint32_t parse_hex4() {
    if (pos_ + 4 > text_.size()) fail();
    std::uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
      const char c = text_[pos_++];
      v <<= 4;
      if (c >= '0' && c <= '9') {
        v |= static_cast<std::uint32_t>(c - '0');
      } else if (c >= 'a' && c <= 'f') {
        v |= static_cast<std::uint32_t>(c - 'a' + 10);
      } else if (c >= 'A' && c <= 'F') {
        v |= static_cast<std::uint32_t>(c - 'A' + 10);
      } else {
        fail();
      }
    }
    return v;
  }

  std::string parse_string() {
    ++pos_; // '"'
    std::string out;
    while (true) {
      if (pos_ >= text_.size()) fail();
      const unsigned char c = static_cast<unsigned char>(text_[pos_]);
      if (c == '"') {
        ++pos_;
        return out;
      }
      if (c < 0x20) fail(); // 原始控制字符非法
      if (c != '\\') {
        out.push_back(static_cast<char>(c));
        ++pos_;
        continue;
      }
      ++pos_; // '\'
      if (pos_ >= text_.size()) fail();
      const char e = text_[pos_++];
      switch (e) {
      case '"':
        out.push_back('"');
        break;
      case '\\':
        out.push_back('\\');
        break;
      case '/':
        out.push_back('/');
        break;
      case 'b':
        out.push_back('\b');
        break;
      case 'f':
        out.push_back('\f');
        break;
      case 'n':
        out.push_back('\n');
        break;
      case 'r':
        out.push_back('\r');
        break;
      case 't':
        out.push_back('\t');
        break;
      case 'u': {
        std::uint32_t cp = parse_hex4();
        if (cp >= 0xD800 && cp <= 0xDBFF) {
          // 高代理项：必须跟一个低代理项
          if (pos_ + 1 >= text_.size() || text_[pos_] != '\\' || text_[pos_ + 1] != 'u') fail();
          pos_ += 2;
          const std::uint32_t lo = parse_hex4();
          if (lo < 0xDC00 || lo > 0xDFFF) fail();
          cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
          fail(); // 孤立的低代理项
        }
        append_utf8(out, cp);
        break;
      }
      default:
        fail();
      }
    }
  }

  std::string parse_number() {
    const std::size_t begin = pos_;
    if (pos_ < text_.size() && text_[pos_] == '-') ++pos_;
    if (pos_ >= text_.size()) fail();
    if (text_[pos_] == '0') {
      ++pos_;
    } else if (text_[pos_] >= '1' && text_[pos_] <= '9') {
      while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
    } else {
      fail();
    }
    if (pos_ < text_.size() && text_[pos_] == '.') {
      ++pos_;
      if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') fail();
      while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
    }
    if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
      ++pos_;
      if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) ++pos_;
      if (pos_ >= text_.size() || text_[pos_] < '0' || text_[pos_] > '9') fail();
      while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
    }
    return text_.substr(begin, pos_ - begin);
  }

  const std::string& text_;
  const std::string& what_;
  std::size_t pos_ = 0;
};

// ---------------------------------------------------------------- 序列化

void write_string(std::string& out, const std::string& s) {
  static const char* kHex = "0123456789abcdef";
  out.push_back('"');
  for (unsigned char c : s) {
    switch (c) {
    case '"':
      out += "\\\"";
      break;
    case '\\':
      out += "\\\\";
      break;
    case '\b':
      out += "\\b";
      break;
    case '\f':
      out += "\\f";
      break;
    case '\n':
      out += "\\n";
      break;
    case '\r':
      out += "\\r";
      break;
    case '\t':
      out += "\\t";
      break;
    default:
      if (c < 0x20) {
        out += "\\u00";
        out.push_back(kHex[(c >> 4) & 0x0F]);
        out.push_back(kHex[c & 0x0F]);
      } else {
        out.push_back(static_cast<char>(c)); // 非 ASCII 原样输出（与 kotlinx 默认一致）
      }
    }
  }
  out.push_back('"');
}

void write_value(std::string& out, const JsonValue& v) {
  switch (v.kind()) {
  case JsonValue::Kind::Null:
    out += "null";
    return;
  case JsonValue::Kind::Bool:
    out += v.as_bool() ? "true" : "false";
    return;
  case JsonValue::Kind::Number:
    out += v.text();
    return;
  case JsonValue::Kind::String:
    write_string(out, v.text());
    return;
  case JsonValue::Kind::Array: {
    out.push_back('[');
    bool first = true;
    for (const auto& item : v.items()) {
      if (!first) out.push_back(',');
      first = false;
      write_value(out, item);
    }
    out.push_back(']');
    return;
  }
  case JsonValue::Kind::Object: {
    out.push_back('{');
    bool first = true;
    for (const auto& kv : v.members()) {
      if (!first) out.push_back(',');
      first = false;
      write_string(out, kv.first);
      out.push_back(':');
      write_value(out, kv.second);
    }
    out.push_back('}');
    return;
  }
  }
}

} // namespace

// ---------------------------------------------------------------- JsonCodec

JsonValue JsonCodec::parse(const std::string& text, const std::string& what) {
  Parser parser(text, what);
  return parser.parse_document();
}

JsonValue JsonCodec::parse_object(const std::string& text, const std::string& what) {
  JsonValue value = parse(text, what); // 非法 JSON 时抛出 "…不是合法 JSON"
  if (!value.is_object()) {
    throw MalformedMessage(what + " 不是 JSON 对象");
  }
  return value;
}

std::string JsonCodec::encode_compact(const JsonValue& value) {
  std::string out;
  write_value(out, value);
  return out;
}

Bytes JsonCodec::encode_to_utf8(const JsonValue& value) {
  const std::string text = encode_compact(value);
  return Bytes(text.begin(), text.end());
}

} // namespace hicar7::common
