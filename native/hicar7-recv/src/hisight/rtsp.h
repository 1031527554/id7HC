// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/hisight/control/{RtspParser,RtspTemplates}.kt。
//
// 控制消息解析与车机侧发出的固定模板。上游刻意兼容手机几种不标准的写法（见 RtspParser 注释），
// 这里逐条照做；头名统一小写，重复头一律拒绝。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "common/bytes.h"

namespace hicar7::hisight {

// 一条已解析的控制消息。头名统一小写；body 只含 Content-Length 声明的正文。
class RtspMessage {
public:
  static constexpr const char* TEXT_PARAMETERS = "text/parameters";

  RtspMessage() = default;
  RtspMessage(std::string first_line, std::vector<std::pair<std::string, std::string>> headers,
              common::Bytes body, int cseq)
      : first_line_(std::move(first_line)), headers_(std::move(headers)), body_(std::move(body)),
        cseq_(cseq) {}

  const std::string& first_line() const { return first_line_; }
  bool is_response() const { return first_line_.rfind("RTSP/1.0 ", 0) == 0; }
  const std::string* header(const std::string& name) const {
    for (const auto& item : headers_) {
      if (item.first == name) return &item.second;
    }
    return nullptr;
  }
  std::string header_or_empty(const std::string& name) const {
    const std::string* value = header(name);
    return value == nullptr ? std::string() : *value;
  }
  bool is_text_parameters() const;
  const common::Bytes& body() const { return body_; }
  int cseq() const { return cseq_; }
  const std::vector<std::pair<std::string, std::string>>& headers() const { return headers_; }
  std::size_t header_count() const { return headers_.size(); }

private:
  std::string first_line_;
  std::vector<std::pair<std::string, std::string>> headers_;
  common::Bytes body_;
  int cseq_ = 0;
};

class RtspParser {
public:
  // 拆不开时先试"少了头部结束空行的请求"，再按原错报出（与上游一致）。
  static RtspMessage parse(const common::Bytes& payload);

  // 校验请求首行并返回方法名，格式不对抛 MalformedMessage。
  static std::string request_method(const std::string& first_line);

  // 1..max_digits 位 ASCII 十进制数的值；格式不对返回 -1。
  static long long decimal(const std::string& text, int max_digits);
};

class RtspTemplates {
public:
  // ANNOUNCE 的正文：只提供一种加密选择（55 字节）。
  static const std::string& announce_body();
  // 车机连上控制端口后首发的明文 ANNOUNCE，CSeq 固定为 1（138 字节）。
  static const std::string& announce();
  static const char* public_methods();

  static std::string ok(int cseq, const std::string& date, bool with_public = false);
  static std::string get_parameter_ok(int cseq, const std::string& body);
  static std::string options(int cseq, const std::string& date);
  // 非 VTP 传输：client_port 固定 0 / -1，不能换成本机端口；PLAY 不带 Session 头。
  static std::string setup(int cseq);
  static std::string play(int cseq);
  // TEARDOWN 的目标为空，所以方法后是两个空格。
  static std::string teardown(int cseq);

  // Date 头：本地时间 `yyyy-MM-dd HH:mm:ss`，后接 ` AM `/` PM `（以 12 点为界）与英文星期缩写，
  // 例如 `2026-01-02 13:04:05 PM Fri`。不是 RFC 日期格式。
  // utc_offset_minutes：相对 UTC 的分钟偏移（上游取 java.util.TimeZone）。
  static std::string date(std::int64_t wall_clock_millis, int utc_offset_minutes);

  // 进日志与报错说明的可读形式：CR/LF 转义、20 个以上连续字母数字的长串只写长度、超长截断。
  static std::string visible(const std::string& text, std::size_t max_chars = 200);
};

// 解析报错里附带的消息开头（最多 160 字节；不可打印字节换成点，长串隐去）。
std::string shown_payload(const common::Bytes& payload);

} // namespace hicar7::hisight
