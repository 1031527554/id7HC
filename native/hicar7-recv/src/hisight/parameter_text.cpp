// SPDX-License-Identifier: GPL-3.0-only
#include "hisight/parameter_text.h"

#include <algorithm>

#include "common/error.h"
#include "hisight/rtsp.h"

namespace hicar7::hisight {
namespace {

const std::vector<std::string>& capability_field_list() {
  static const std::vector<std::string> fields = {
      "his_version",     "his_video_formats", "his_audio_codecs", "his_uibc_capability",
      "his_vtp",         "his_feature",       "his_device_type",  "his_media_capability",
  };
  return fields;
}

const std::vector<std::string>& metadata_field_list() {
  static const std::vector<std::string> fields = {
      "his_audio_formats",        "his_support_uwb",          "his_support_temp_notify",
      "his_presentation_url",     "his_extended_field",       "his_player_controller_capability",
  };
  return fields;
}

bool in_list(const std::vector<std::string>& list, const std::string& name) {
  return std::find(list.begin(), list.end(), name) != list.end();
}

// 名字里最多留这么多字符。
constexpr std::size_t kUnknownValueShown = 80;

} // namespace

const std::vector<std::string>& ParameterText::capability_fields() { return capability_field_list(); }
const std::vector<std::string>& ParameterText::metadata_fields() { return metadata_field_list(); }

std::string ParameterText::trim_space_tab(const std::string& text) {
  std::size_t from = 0;
  std::size_t to = text.size();
  while (from < to && (text[from] == ' ' || text[from] == '\t')) ++from;
  while (to > from && (text[to - 1] == ' ' || text[to - 1] == '\t')) --to;
  return text.substr(from, to - from);
}

std::vector<std::string> ParameterText::lines(const common::Bytes& body) {
  if (body.empty()) return {};
  for (std::uint8_t raw : body) {
    const int value = raw;
    if (value >= 0x80) throw common::MalformedMessage("参数正文含非 ASCII 字节");
    if ((value < 0x20 && value != 0x09 && value != 0x0D && value != 0x0A) || value == 0x7F) {
      throw common::MalformedMessage("参数正文含控制字符");
    }
  }
  const std::string text(body.begin(), body.end());
  if (text.size() < 2 || text.compare(text.size() - 2, 2, "\r\n") != 0) {
    throw common::MalformedMessage("参数行必须以 CRLF 结束");
  }
  std::string head = text.substr(0, text.size() - 2);
  std::vector<std::string> parts;
  std::size_t at = 0;
  for (;;) {
    const std::size_t next = head.find("\r\n", at);
    if (next == std::string::npos) {
      parts.push_back(head.substr(at));
      break;
    }
    parts.push_back(head.substr(at, next - at));
    at = next + 2;
  }
  while (!parts.empty() && parts.back().empty()) parts.pop_back();
  for (const std::string& part : parts) {
    if (part.empty() || part.find('\r') != std::string::npos || part.find('\n') != std::string::npos) {
      throw common::MalformedMessage("参数正文含空的中间行或单独的 CR/LF");
    }
  }
  return parts;
}

std::vector<std::string> ParameterText::query_names(const common::Bytes& body) {
  std::vector<std::string> names;
  for (const std::string& line : lines(body)) {
    const std::string name = (!line.empty() && line.back() == ':') ? line.substr(0, line.size() - 1) : line;
    bool valid = !name.empty() && name[0] >= 'a' && name[0] <= 'z';
    if (valid) {
      for (char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok) {
          valid = false;
          break;
        }
      }
    }
    if (!valid || std::find(names.begin(), names.end(), name) != names.end()) {
      throw common::MalformedMessage("能力查询名格式错误或重复");
    }
    names.push_back(name);
  }
  return names;
}

OrderedFields ParameterText::parameters(const common::Bytes& body, std::vector<std::string>* unknown) {
  OrderedFields result;
  for (const std::string& line : lines(body)) {
    const std::size_t colon = line.find(':');
    std::string name = colon != std::string::npos ? line.substr(0, colon) : line;
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const bool known = in_list(capability_field_list(), name) || in_list(metadata_field_list(), name) ||
                       name == trigger();
    if (colon != std::string::npos && !known && unknown != nullptr && !result.contains(name)) {
      std::string value = trim_space_tab(line.substr(colon + 1));
      std::string shown;
      for (char c : value) {
        if (c >= ' ' && c <= '~') shown.push_back(c);
        if (shown.size() >= kUnknownValueShown) break;
      }
      unknown->push_back(name + ": " + shown);
      continue;
    }
    if (colon == std::string::npos || !known || result.contains(name)) {
      throw common::MalformedMessage("能力参数缺少冒号、名字未知或重复");
    }
    result.put(name, trim_space_tab(line.substr(colon + 1)));
  }
  return result;
}

OrderedIntFields ParameterText::integer_fields(const std::string& value, const std::vector<std::string>& known,
                                               const std::vector<std::string>& lenient) {
  std::vector<std::string> parts;
  std::size_t at = 0;
  for (;;) {
    const std::size_t next = value.find(';', at);
    if (next == std::string::npos) {
      parts.push_back(value.substr(at));
      break;
    }
    parts.push_back(value.substr(at, next - at));
    at = next + 1;
  }
  if (!parts.empty() && parts.back().empty()) parts.pop_back();

  OrderedIntFields result;
  for (const std::string& part : parts) {
    const std::string trimmed = trim_space_tab(part);
    std::vector<std::string> tokens;
    std::string current;
    for (char c : trimmed) {
      if (c == ' ' || c == '\t') {
        if (!current.empty()) {
          tokens.push_back(current);
          current.clear();
        }
      } else {
        current.push_back(c);
      }
    }
    if (!current.empty()) tokens.push_back(current);

    const std::string name = tokens.empty() ? std::string() : tokens[0];
    if (!tokens.empty() && in_list(lenient, name)) {
      const long long number = tokens.size() == 2 ? RtspParser::decimal(tokens[1], 10) : -1;
      if (number >= 0 && number <= 2147483647LL && !result.contains(name)) {
        result.put(name, static_cast<int>(number));
      }
      continue;
    }
    if (tokens.size() != 2 || !in_list(known, name) || result.contains(name)) {
      throw common::MalformedMessage("参数子字段未知、重复或格式错误");
    }
    const long long number = RtspParser::decimal(tokens[1], 10);
    if (number < 0 || number > 2147483647LL) {
      throw common::MalformedMessage("参数子字段不是有效的非负整数");
    }
    result.put(name, static_cast<int>(number));
  }
  return result;
}

} // namespace hicar7::hisight
