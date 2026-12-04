// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/dmsdp/DmsdpMessage.kt。
#include "dmsdp/dmsdp_message.h"

#include "common/error.h"
#include "dmsdp/framing.h"

#include <algorithm>
#include <cctype>
#include <set>
#include <string>

namespace hicar7::dmsdp {
namespace {

using common::MalformedMessage;
using common::Bytes;

constexpr char kCR = '\r';
constexpr char kLF = '\n';

// 与 Java String.trim 相同的范围：去掉首尾 <= ' ' 的字符。
std::string trim_control(const std::string& text) {
  std::size_t begin = 0;
  std::size_t end = text.size();
  while (begin < end && static_cast<unsigned char>(text[begin]) <= 0x20) ++begin;
  while (end > begin && static_cast<unsigned char>(text[end - 1]) <= 0x20) --end;
  return text.substr(begin, end - begin);
}

std::vector<std::string> split_keep_empty(const std::string& text, char sep) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : text) {
    if (c == sep) {
      out.push_back(cur);
      cur.clear();
    } else {
      cur.push_back(c);
    }
  }
  out.push_back(cur);
  return out;
}

std::string lower_ascii(std::string text) {
  for (char& c : text) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return text;
}

int index_of_blank_line(const Bytes& data) {
  if (data.size() < 4) return -1;
  for (std::size_t i = 0; i + 4 <= data.size(); ++i) {
    if (data[i] == kCR && data[i + 1] == kLF && data[i + 2] == kCR && data[i + 3] == kLF) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

// 头部区的结束位置与正文起点。
std::pair<std::size_t, std::size_t> header_end(const Bytes& payload) {
  const int blank = index_of_blank_line(payload);
  if (blank >= 0) return {static_cast<std::size_t>(blank), static_cast<std::size_t>(blank) + 4};
  for (std::size_t i = 0; i + 1 < payload.size(); ++i) {
    if (payload[i] == kLF && payload[i + 1] == kLF) return {i, i + 2};
  }
  const bool has_lf = std::find(payload.begin(), payload.end(), kLF) != payload.end();
  if (!has_lf) return {payload.size(), payload.size()};
  if (!payload.empty() && payload.back() == kLF) {
    const std::size_t end = (payload.size() >= 2 && payload[payload.size() - 2] == kCR)
                                ? payload.size() - 2
                                : payload.size() - 1;
    return {end, payload.size()};
  }
  throw MalformedMessage("控制消息缺少头部结束的空行");
}

} // namespace

std::string DmsdpMessage::first_token() const {
  const std::size_t space = start_line_.find(' ');
  return space == std::string::npos ? start_line_ : start_line_.substr(0, space);
}

std::optional<int> DmsdpMessage::status_code() const {
  if (!is_response()) return std::nullopt;
  const std::vector<std::string> parts = split_keep_empty(start_line_, ' ');
  if (parts.size() < 2) return std::nullopt;
  const std::string& code = parts[1];
  if (code.size() != 3 || !is_ascii_decimal(code)) return std::nullopt;
  return std::stoi(code);
}

std::optional<std::string> DmsdpMessage::header(const std::string& name) const {
  const std::string want = lower_ascii(name);
  for (const Header& kv : headers_) {
    if (lower_ascii(kv.first) == want) return kv.second;
  }
  return std::nullopt;
}

bool DmsdpMessage::has_duplicate_headers() const {
  std::set<std::string> seen;
  for (const Header& kv : headers_) {
    if (!seen.insert(lower_ascii(kv.first)).second) return true;
  }
  return false;
}

bool DmsdpMessage::content_length_matches() const {
  const std::optional<std::string> declared = header("Content-Length");
  if (!declared) return body_size() == 0;
  if (!is_ascii_decimal(*declared) || declared->size() > 9) return false;
  return static_cast<std::size_t>(std::stoul(*declared)) == body_size();
}

std::string DmsdpMessage::describe() const {
  return "DmsdpMessage(" + start_line_ + ", " + std::to_string(headers_.size()) +
         " 个头部, 正文 " + std::to_string(body_.size()) + " 字节)";
}

DmsdpMessage DmsdpMessage::parse(const Bytes& payload) {
  const std::pair<std::size_t, std::size_t> bounds = header_end(payload);
  const std::size_t header_end_pos = bounds.first;
  const std::size_t body_start = bounds.second;

  for (std::size_t i = 0; i < header_end_pos; ++i) {
    if (payload[i] > 0x7F) throw MalformedMessage("控制消息头部含非 ASCII 字节");
  }

  std::string head(reinterpret_cast<const char*>(payload.data()), header_end_pos);
  std::vector<std::string> lines = split_keep_empty(head, kLF);
  for (std::string& line : lines) {
    if (!line.empty() && line.back() == kCR) line.pop_back();
  }

  std::vector<Header> headers;
  for (std::size_t k = 1; k < lines.size(); ++k) {
    const std::string& line = lines[k];
    if (line.empty()) continue;
    const std::size_t colon = line.find(':');
    if (colon == std::string::npos) {
      throw MalformedMessage("控制消息头部第 " + std::to_string(k) + " 行缺少冒号");
    }
    headers.emplace_back(trim_control(line.substr(0, colon)), trim_control(line.substr(colon + 1)));
  }

  Bytes body(payload.begin() + static_cast<std::ptrdiff_t>(body_start), payload.end());
  const std::string start_line = lines.empty() ? std::string() : lines[0];
  return DmsdpMessage(start_line, std::move(headers), std::move(body));
}

bool DmsdpMessage::looks_like_text(const Bytes& payload) {
  std::size_t end = 0;
  while (end < payload.size() && payload[end] != static_cast<std::uint8_t>(kCR) &&
         payload[end] != static_cast<std::uint8_t>(kLF)) {
    if (payload[end] < 0x20 || payload[end] > 0x7E) return false;
    ++end;
  }
  if (end == 0) return false;
  const std::string first(reinterpret_cast<const char*>(payload.data()), end);
  if (first.rfind(std::string(VERSION) + " ", 0) == 0) return true;

  const std::vector<std::string> tokens = split_keep_empty(first, ' ');
  if (tokens.size() < 3 || tokens[0].empty()) return false;
  for (char c : tokens[0]) {
    if (!((c >= 'A' && c <= 'Z') || c == '_')) return false;
  }
  const std::string& last = tokens.back();
  return last.rfind("DMSDP/", 0) == 0;
}

Bytes DmsdpMessage::encode(const std::string& start_line, const std::vector<Header>& headers,
                           const Bytes& body) {
  std::string text = start_line + "\r\n";
  for (const Header& kv : headers) {
    text += kv.first;
    text += ": ";
    text += kv.second;
    text += "\r\n";
  }
  text += "\r\n";
  Bytes out(text.begin(), text.end());
  out.insert(out.end(), body.begin(), body.end());
  return out;
}

} // namespace hicar7::dmsdp
