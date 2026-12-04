// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/dmsdp/DmsdpMessage.kt。
//
// 控制连接上的一条文本消息（RTSP 风格）：首行、按原顺序的头部、正文。
//   请求首行形如 `SET_PARAMETER * DMSDP/1.0`；响应首行形如 `DMSDP/1.0 200 OK`。
//   行尾 CRLF；头部之后一个空行，再接正文。正文长度以控制帧长度为准；`Content-Length`
//   原样留在头部里，由具体消息的处理方校验。
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "common/bytes.h"

namespace hicar7::dmsdp {

class DmsdpMessage {
public:
  using Header = std::pair<std::string, std::string>;

  static constexpr const char* VERSION = "DMSDP/1.0";

  DmsdpMessage(std::string start_line, std::vector<Header> headers, common::Bytes body)
      : start_line_(std::move(start_line)), headers_(std::move(headers)), body_(std::move(body)) {}

  const std::string& start_line() const { return start_line_; }
  // 头部保持收到的顺序；名称保留原大小写，名称和值都已去掉首尾空白；可能有重名。
  const std::vector<Header>& headers() const { return headers_; }
  const common::Bytes& body() const { return body_; }
  std::size_t body_size() const { return body_.size(); }

  // 首行第一个词是 `DMSDP/1.0` 即为响应。
  bool is_response() const { return first_token() == VERSION; }
  // 请求的方法名；响应为空。
  std::optional<std::string> method() const {
    if (is_response()) return std::nullopt;
    return first_token();
  }
  // 响应的状态码；请求或状态码不是 3 位数字时为空。
  std::optional<int> status_code() const;

  // 按名称取第一个头部的值，名称不区分大小写。
  std::optional<std::string> header(const std::string& name) const;

  // 名称不区分大小写时是否有重名头部。
  bool has_duplicate_headers() const;
  // Content-Length（缺省按 0）与实际正文长度一致。
  bool content_length_matches() const;

  std::string describe() const;

  // 拆一条文本消息：头部区必须是 ASCII，每个头部行都要有冒号。头部结束认第一个 CRLFCRLF；
  // 没有时依次认 LFLF（含 CRLF 之后直接 LF）、整条以换行结尾（只有头部）、整条没有换行（只有首行）。
  // 头部行之间 CRLF、LF 混用都行。格式不对抛 MalformedMessage。
  static DmsdpMessage parse(const common::Bytes& payload);

  // 看起来是文字消息：首行全是可打印 ASCII，是「方法名 目标 DMSDP/版本」（方法名只有大写字母和
  // 下划线）或以 `DMSDP/1.0 ` 开头。控制连接上的二进制块也可能碰巧以大写字母开头、中间含空行，
  // 只看首字节会被当成文字。不要求有头部结束的空行。
  static bool looks_like_text(const common::Bytes& payload);

  // 编码一条消息：首行、头部各占一行（CRLF），再一个空行，再正文。
  static common::Bytes encode(const std::string& start_line, const std::vector<Header>& headers,
                              const common::Bytes& body = common::Bytes());

private:
  std::string first_token() const;

  std::string start_line_;
  std::vector<Header> headers_;
  common::Bytes body_;
};

} // namespace hicar7::dmsdp
