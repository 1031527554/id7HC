// SPDX-License-Identifier: GPL-3.0-only
#include "hisight/rtsp.h"

#include <algorithm>
#include <array>

#include "common/error.h"

namespace hicar7::hisight {
namespace {

constexpr std::uint8_t kCr = 0x0D;
constexpr std::uint8_t kLf = 0x0A;
constexpr std::size_t kShownBytes = 160;
const char* const kOkStatus = "RTSP/1.0 200 OK";
const char* const kNptNow = "npt=now-";

const std::vector<std::string>& continuation_headers() {
  static const std::vector<std::string> headers = {"date",       "server",     "cseq",      "require",
                                                   "public",     "content-type", "content-length",
                                                   "transport",  "session",    "authneg",   "trigger"};
  return headers;
}

bool in_list(const std::vector<std::string>& list, const std::string& name) {
  return std::find(list.begin(), list.end(), name) != list.end();
}

// 一个以 CRLF 结尾的行：内容是 [start, end)，CRLF 之后从 next 开始。
struct Line {
  std::size_t start = 0;
  std::size_t end = 0;
  bool is_blank() const { return start == end; }
  std::size_t next() const { return end + 2; }
};

struct Lines {
  std::vector<Line> items;
  std::size_t tail_start = 0;
};

Lines split_lines(const common::Bytes& p) {
  Lines out;
  std::size_t line_start = 0;
  std::size_t i = 0;
  while (i + 1 < p.size()) {
    if (p[i] == kCr && p[i + 1] == kLf) {
      out.items.push_back(Line{line_start, i});
      i += 2;
      line_start = i;
    } else {
      ++i;
    }
  }
  out.tail_start = line_start;
  return out;
}

bool is_crlf(const common::Bytes& p, std::size_t at) {
  return at + 1 < p.size() && p[at] == kCr && p[at + 1] == kLf;
}

bool is_ascii(const common::Bytes& p, std::size_t from, std::size_t to) {
  for (std::size_t i = from; i < to; ++i) {
    if (p[i] >= 0x80) return false;
  }
  return true;
}

std::string ascii(const common::Bytes& p, std::size_t from, std::size_t to) {
  return std::string(p.begin() + static_cast<std::ptrdiff_t>(from), p.begin() + static_cast<std::ptrdiff_t>(to));
}

bool has_control_character(const common::Bytes& p, std::size_t from, std::size_t to) {
  for (std::size_t i = from; i < to; ++i) {
    const int b = p[i];
    if ((b < 0x20 && b != 0x09) || b == 0x7F) return true;
  }
  return false;
}

bool is_header_name(const std::string& name) {
  if (name.empty()) return false;
  for (char c : name) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    if (!ok) return false;
  }
  return true;
}

std::string trim_space_tab(const std::string& text) {
  std::size_t from = 0;
  std::size_t to = text.size();
  while (from < to && (text[from] == ' ' || text[from] == '\t')) ++from;
  while (to > from && (text[to - 1] == ' ' || text[to - 1] == '\t')) --to;
  return text.substr(from, to - from);
}

bool match_exact(const common::Bytes& p, std::size_t at, const std::string& text) {
  if (at + text.size() > p.size()) return false;
  for (std::size_t k = 0; k < text.size(); ++k) {
    if (p[at + k] != static_cast<std::uint8_t>(text[k])) return false;
  }
  return true;
}

bool match_ignore_case(const common::Bytes& p, std::size_t at, const std::string& text) {
  if (at + text.size() > p.size()) return false;
  for (std::size_t k = 0; k < text.size(); ++k) {
    int b = p[at + k];
    if (b >= 'A' && b <= 'Z') b += 32;
    if (b != text[k]) return false;
  }
  return true;
}

common::MalformedMessage length_mismatch(std::size_t body_length) {
  return common::MalformedMessage("控制消息正文长度与 Content-Length 不一致（空行后剩余 " +
                                  std::to_string(body_length) + " 字节）");
}

common::MalformedMessage bad_request_line() {
  return common::MalformedMessage("控制请求首行的方法、目标或版本格式无效");
}

// 读到的头，同时记下每个头在第几行，用来判断行与行是否相邻。
struct HeaderTable {
  std::vector<std::pair<std::string, std::string>> values;
  std::vector<std::pair<std::string, std::size_t>> line_of;

  const std::string* find(const std::string& name) const {
    for (const auto& item : values) {
      if (item.first == name) return &item.second;
    }
    return nullptr;
  }
  bool contains(const std::string& name) const { return find(name) != nullptr; }
  void put(const std::string& name, std::string value, std::size_t line) {
    values.emplace_back(name, std::move(value));
    line_of.emplace_back(name, line);
  }
  std::size_t line_for(const std::string& name) const {
    for (const auto& item : line_of) {
      if (item.first == name) return item.second;
    }
    return 0;
  }
  std::size_t size() const { return values.size(); }
};

bool is_set_parameter_footer(const common::Bytes& p, const std::string& first, const HeaderTable& values,
                             std::size_t body_start, long long declared) {
  if (declared < 2) return false;
  if (p.size() - body_start != static_cast<std::size_t>(declared) + 2) return false;
  if (!is_crlf(p, body_start + static_cast<std::size_t>(declared) - 2)) return false;
  if (!is_crlf(p, body_start + static_cast<std::size_t>(declared))) return false;
  const std::string* content_type = values.find("content-type");
  std::string lowered = content_type == nullptr ? std::string() : *content_type;
  std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  if (lowered != RtspMessage::TEXT_PARAMETERS) return false;
  if (first.rfind("SET_PARAMETER ", 0) != 0) return false;
  try {
    return RtspParser::request_method(first) == "SET_PARAMETER";
  } catch (const common::MalformedMessage&) {
    return false;
  }
}

// `session: <可见ASCII> LF range: npt=now- LF`，两个名字大小写不敏感，必须正好到结尾。
bool session_range_tail(const common::Bytes& p, std::size_t start, std::string* session) {
  std::size_t i = start;
  if (!match_ignore_case(p, i, "session: ")) return false;
  i += 9;
  const std::size_t value_start = i;
  while (i < p.size() && p[i] >= 0x21 && p[i] <= 0x7E) ++i;
  if (i == value_start || i >= p.size() || p[i] != kLf) return false;
  *session = ascii(p, value_start, i);
  ++i;
  if (!match_ignore_case(p, i, "range")) return false;
  i += 5;
  const std::string rest = std::string(": ") + kNptNow + "\n";
  if (!match_exact(p, i, rest)) return false;
  return i + rest.size() == p.size();
}

bool printable_outside_crlf(const common::Bytes& p) {
  std::size_t i = 0;
  while (i < p.size()) {
    if (p[i] == kCr && i + 1 < p.size() && p[i + 1] == kLf) {
      i += 2;
      continue;
    }
    const int b = p[i];
    if (b != 0x09 && (b < 0x20 || b > 0x7E)) return false;
    ++i;
  }
  return true;
}

} // namespace

bool RtspMessage::is_text_parameters() const {
  const std::string* value = header("content-type");
  if (value == nullptr) return false;
  std::string lowered = *value;
  std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return lowered == TEXT_PARAMETERS;
}

long long RtspParser::decimal(const std::string& text, int max_digits) {
  if (text.empty() || static_cast<int>(text.size()) > max_digits) return -1;
  long long value = 0;
  for (char c : text) {
    if (c < '0' || c > '9') return -1;
    value = value * 10 + (c - '0');
  }
  return value;
}

std::string RtspParser::request_method(const std::string& first_line) {
  const std::size_t first_space = first_line.find(' ');
  const std::size_t last_space = first_line.rfind(' ');
  if (first_space == std::string::npos || first_space == 0 || last_space == std::string::npos ||
      last_space <= first_space) {
    throw bad_request_line();
  }
  const std::string method = first_line.substr(0, first_space);
  const std::string target = first_line.substr(first_space + 1, last_space - first_space - 1);
  if (first_line.substr(last_space + 1) != "RTSP/1.0") throw bad_request_line();
  for (char c : method) {
    if (!((c >= 'A' && c <= 'Z') || c == '_')) throw bad_request_line();
  }
  if (target != "*") {
    // 目标只能是 `*` 或带非空主机部分、全为可见 ASCII 的 rtsp:// URI；不接受方括号主机（IPv6 字面量）。
    if (target.rfind("rtsp://", 0) != 0 || target.size() == 7) throw bad_request_line();
    for (char c : target) {
      if (!(c >= '!' && c <= '~')) throw bad_request_line();
    }
    std::size_t authority_end = target.size();
    for (std::size_t i = 7; i < target.size(); ++i) {
      const char c = target[i];
      if (c == '/' || c == '?' || c == '#') {
        authority_end = i;
        break;
      }
    }
    const std::string authority = target.substr(7, authority_end - 7);
    if (authority.empty() || authority.find('[') != std::string::npos ||
        authority.find(']') != std::string::npos) {
      throw bad_request_line();
    }
  }
  return method;
}

namespace {

int cseq_of(const HeaderTable& headers) {
  const std::string* value = headers.find("cseq");
  const long long parsed = RtspParser::decimal(value == nullptr ? std::string() : *value, 10);
  if (parsed < 1 || parsed > 2147483647LL) throw common::MalformedMessage("控制消息缺少有效的 CSeq");
  return static_cast<int>(parsed);
}

void read_header(const common::Bytes& p, const Line& line, std::size_t index, HeaderTable& headers,
                 bool only_known_names) {
  if (!is_ascii(p, line.start, line.end)) throw common::MalformedMessage("控制消息头含非 ASCII 字节");
  if (has_control_character(p, line.start, line.end)) {
    throw common::MalformedMessage("控制消息头含控制字符");
  }
  const std::string text = ascii(p, line.start, line.end);
  const std::size_t colon = text.find(':');
  std::string name = colon != std::string::npos ? text.substr(0, colon) : text;
  std::transform(name.begin(), name.end(), name.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  if (colon == std::string::npos || !is_header_name(name)) {
    throw common::MalformedMessage("控制消息头格式错误");
  }
  if (headers.contains(name)) throw common::MalformedMessage("控制消息头重复");
  // 空行之后再出现的头只认固定几个，否则可能是被误当成头的正文。
  if (only_known_names && !in_list(continuation_headers(), name)) {
    throw common::MalformedMessage("空行后出现未知的头");
  }
  headers.put(name, trim_space_tab(text.substr(colon + 1)), index);
}

// 空 GET_PARAMETER 保活：只有 Date 和 CSeq，最后一行之后没有空行也没有多余字节。
bool keep_alive_without_blank_line(const common::Bytes& p, const Lines& lines, const std::string& first,
                                   HeaderTable& headers, RtspMessage* out) {
  const bool matches = lines.tail_start == p.size() && first.rfind("GET_PARAMETER rtsp://", 0) == 0 &&
                       headers.size() == 2 && headers.contains("date") && headers.contains("cseq") &&
                       printable_outside_crlf(p);
  if (!matches) return false;
  std::string method;
  try {
    method = RtspParser::request_method(first);
  } catch (const common::MalformedMessage&) {
    return false;
  }
  if (method != "GET_PARAMETER") return false;
  *out = RtspMessage(first, headers.values, common::Bytes{}, cseq_of(headers));
  return true;
}

// SETUP 的 200：Content-Length 恰好等于紧跟其后、也是最后一行的 Transport（含 CRLF）的长度。
bool setup_reply_without_blank_line(const common::Bytes& p, const Lines& lines, const std::string& first,
                                    const HeaderTable& headers, RtspMessage* out) {
  if (first != kOkStatus) return false;
  const std::string* content_type = headers.find("content-type");
  std::string lowered = content_type == nullptr ? std::string() : *content_type;
  std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  if (lowered != RtspMessage::TEXT_PARAMETERS) return false;
  const std::string* length_text = headers.find("content-length");
  const long long declared = RtspParser::decimal(length_text == nullptr ? std::string() : *length_text, 5);
  if (!headers.contains("content-length") || !headers.contains("transport")) return false;
  const std::size_t length_line = headers.line_for("content-length");
  const std::size_t transport_line = headers.line_for("transport");
  if (transport_line >= lines.items.size()) return false;
  const Line& transport = lines.items[transport_line];
  const bool matches = declared > 0 && transport_line == length_line + 1 &&
                       transport_line == lines.items.size() - 1 && lines.tail_start == p.size() &&
                       declared == static_cast<long long>(transport.next() - transport.start);
  if (!matches) return false;
  *out = RtspMessage(first, headers.values, common::Bytes{}, cseq_of(headers));
  return true;
}

bool same_content(const common::Bytes& p, const Line& a, const Line& b) {
  if (a.end - a.start != b.end - b.start) return false;
  for (std::size_t k = 0; k < a.end - a.start; ++k) {
    if (p[a.start + k] != p[b.start + k]) return false;
  }
  return true;
}

// 空行处的判断结果：消息到此为止（写入 out），或空行后面还是头。
enum class AtBlank { kComplete, kMoreHeaders };

AtBlank at_blank_line(const common::Bytes& p, const std::string& first, HeaderTable& headers,
                      std::size_t body_start, bool first_blank, RtspMessage* out) {
  const std::size_t body_length = p.size() - body_start;
  if (first_blank && first == kOkStatus && !headers.contains("content-length") &&
      !headers.contains("content-type") && !headers.contains("session") && !headers.contains("range")) {
    std::string session;
    if (session_range_tail(p, body_start, &session)) {
      headers.put("session", session, 0);
      headers.put("range", kNptNow, 0);
      *out = RtspMessage(first, headers.values, common::Bytes{}, cseq_of(headers));
      return AtBlank::kComplete;
    }
  }
  const std::string* length_text = headers.find("content-length");
  if (length_text == nullptr) {
    if (body_length == 0) {
      *out = RtspMessage(first, headers.values, common::Bytes{}, cseq_of(headers));
      return AtBlank::kComplete;
    }
    return AtBlank::kMoreHeaders;
  }
  const long long declared = RtspParser::decimal(*length_text, 5);
  if (declared >= 0 &&
      (static_cast<std::size_t>(declared) == body_length ||
       is_set_parameter_footer(p, first, headers, body_start, declared))) {
    common::Bytes body(p.begin() + static_cast<std::ptrdiff_t>(body_start),
                       p.begin() + static_cast<std::ptrdiff_t>(body_start + static_cast<std::size_t>(declared)));
    *out = RtspMessage(first, headers.values, std::move(body), cseq_of(headers));
    return AtBlank::kComplete;
  }
  throw length_mismatch(body_length);
}

RtspMessage parse_strict(const common::Bytes& payload) {
  const Lines lines = split_lines(payload);
  if (lines.items.empty()) throw common::MalformedMessage("控制消息缺少首行结束符");
  const Line& first_line = lines.items[0];
  if (!is_ascii(payload, first_line.start, first_line.end)) {
    throw common::MalformedMessage("控制消息首行含非 ASCII 字节");
  }
  const std::string first = ascii(payload, first_line.start, first_line.end);

  HeaderTable headers;
  std::size_t index = 1;
  // 应答首行可能紧接着重复一次完全相同的 `RTSP/1.0 200 OK`，只跳过这一次。
  if (first == kOkStatus && index < lines.items.size() && same_content(payload, lines.items[index], first_line)) {
    ++index;
  }
  int blank_lines = 0;
  while (index < lines.items.size()) {
    const Line& line = lines.items[index];
    if (line.is_blank()) {
      RtspMessage message;
      if (at_blank_line(payload, first, headers, line.next(), blank_lines == 0, &message) == AtBlank::kComplete) {
        return message;
      }
      ++blank_lines;
    } else {
      read_header(payload, line, index, headers, blank_lines > 0);
    }
    ++index;
  }
  if (blank_lines > 0) {
    std::size_t last_blank_end = 0;
    for (const Line& line : lines.items) {
      if (line.is_blank()) last_blank_end = line.next();
    }
    throw length_mismatch(payload.size() - last_blank_end);
  }
  RtspMessage message;
  if (keep_alive_without_blank_line(payload, lines, first, headers, &message)) return message;
  if (setup_reply_without_blank_line(payload, lines, first, headers, &message)) return message;
  throw common::MalformedMessage("控制消息缺少头部结束空行：" + shown_payload(payload));
}

// 请求少了头部结束的空行（手机切换应用时会发这种）：头部之后直接接正文。
bool request_without_blank_line(const common::Bytes& p, RtspMessage* out) {
  for (std::size_t i = 0; i + 3 < p.size(); ++i) {
    if (is_crlf(p, i) && is_crlf(p, i + 2)) return false;
  }
  const Lines lines = split_lines(p);
  if (lines.items.empty()) return false;
  const Line& first_line = lines.items[0];
  if (!is_ascii(p, first_line.start, first_line.end)) return false;
  const std::string first = ascii(p, first_line.start, first_line.end);
  try {
    (void)RtspParser::request_method(first);
  } catch (const common::MalformedMessage&) {
    return false;
  }
  HeaderTable values;
  for (std::size_t k = 1; k <= lines.items.size(); ++k) {
    const std::size_t body_start = k < lines.items.size() ? lines.items[k].start : lines.tail_start;
    long long declared = -1;
    bool has_declared = false;
    const std::string* length_text = values.find("content-length");
    if (length_text != nullptr) {
      declared = RtspParser::decimal(*length_text, 5);
      has_declared = true;
    }
    if (has_declared && declared > 0 && p.size() - body_start == static_cast<std::size_t>(declared) &&
        values.contains("cseq")) {
      common::Bytes body(p.begin() + static_cast<std::ptrdiff_t>(body_start), p.end());
      *out = RtspMessage(first, values.values, std::move(body), cseq_of(values));
      return true;
    }
    if (k == lines.items.size()) break;
    const Line& line = lines.items[k];
    if (!is_ascii(p, line.start, line.end) || has_control_character(p, line.start, line.end)) return false;
    const std::string text = ascii(p, line.start, line.end);
    const std::size_t colon = text.find(':');
    if (colon == 0 || colon == std::string::npos) return false;
    std::string name = text.substr(0, colon);
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (!is_header_name(name) || values.contains(name)) return false;
    values.put(name, trim_space_tab(text.substr(colon + 1)), k);
  }
  return false;
}

} // namespace

RtspMessage RtspParser::parse(const common::Bytes& payload) {
  try {
    return parse_strict(payload);
  } catch (const common::MalformedMessage& original) {
    RtspMessage fallback;
    if (request_without_blank_line(payload, &fallback)) return fallback;
    throw original;
  }
}

// ── 模板

const std::string& RtspTemplates::announce_body() {
  static const std::string body = "encrypt_description: encrypt_list=aes128ctr;version=1\r\n";
  return body;
}

const std::string& RtspTemplates::announce() {
  static const std::string text = [] {
    const std::string& body = announce_body();
    return "ANNOUNCE * RTSP/1.0\r\nCSeq: 1\r\nContent-Type: text/parameters\r\nContent-Length: " +
           std::to_string(body.size()) + "\r\n\r\n" + body;
  }();
  return text;
}

const char* RtspTemplates::public_methods() { return "hisight1.1, GET_PARAMETER, SET_PARAMETER"; }

std::string RtspTemplates::ok(int cseq, const std::string& date, bool with_public) {
  std::string text = "RTSP/1.0 200 OK\r\nDate: " + date + "\r\nCseq: " + std::to_string(cseq) + "\r\n";
  if (with_public) text += std::string("Public: ") + public_methods() + "\r\n";
  return text + "\r\n";
}

std::string RtspTemplates::get_parameter_ok(int cseq, const std::string& body) {
  std::string text = "RTSP/1.0 200 OK\r\nCseq: " + std::to_string(cseq) + "\r\n";
  if (!body.empty()) {
    text += "Content-Type: text/parameters\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
  }
  return text + "\r\n" + body;
}

std::string RtspTemplates::options(int cseq, const std::string& date) {
  return "OPTIONS * RTSP/1.0\r\nDate: " + date + "\r\nCseq: " + std::to_string(cseq) +
         "\r\nRequire: hisight1.1\r\n\r\n";
}

std::string RtspTemplates::setup(int cseq) {
  return "SETUP * RTSP/1.0\r\nCSeq: " + std::to_string(cseq) +
         "\r\nTransport: RTP/AVP/UDP;unicast;client_port=0\r\n\r\n";
}

std::string RtspTemplates::play(int cseq) {
  return "PLAY * RTSP/1.0\r\nCSeq: " + std::to_string(cseq) +
         "\r\nTransport: RTP/AVP/UDP;unicast;client_port=-1\r\n\r\n";
}

std::string RtspTemplates::teardown(int cseq) {
  return "TEARDOWN  RTSP/1.0\r\nCSeq: " + std::to_string(cseq) + "\r\n\r\n";
}

std::string RtspTemplates::date(std::int64_t wall_clock_millis, int utc_offset_minutes) {
  // 先按偏移换算成"本地墙上时间"，再拆成年月日时分秒与星期。
  const std::int64_t local_millis = wall_clock_millis + static_cast<std::int64_t>(utc_offset_minutes) * 60000LL;
  std::int64_t seconds = local_millis / 1000;
  if (local_millis < 0 && local_millis % 1000 != 0) --seconds; // 负时间的向下取整
  std::int64_t days = seconds / 86400;
  std::int64_t second_of_day = seconds % 86400;
  if (second_of_day < 0) {
    second_of_day += 86400;
    --days;
  }
  const int hour = static_cast<int>(second_of_day / 3600);
  const int minute = static_cast<int>((second_of_day % 3600) / 60);
  const int second = static_cast<int>(second_of_day % 60);

  // 民用历法（Howard Hinnant 的 days_from_civil 逆运算）。
  const std::int64_t z = days + 719468;
  const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const std::uint64_t doe = static_cast<std::uint64_t>(z - era * 146097);
  const std::uint64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  std::int64_t year = static_cast<std::int64_t>(yoe) + era * 400;
  const std::uint64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const std::uint64_t mp = (5 * doy + 2) / 153;
  const int day = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
  const int month = static_cast<int>(mp) + (mp < 10 ? 3 : -9);
  if (month <= 2) ++year;

  static const char* const weekdays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
  const std::int64_t weekday_index = ((days % 7) + 7 + 4) % 7; // 1970-01-01 是周四

  const auto pad = [](std::int64_t value, int width) {
    std::string text = std::to_string(value < 0 ? -value : value);
    std::string out;
    for (int i = static_cast<int>(text.size()); i < width; ++i) out.push_back('0');
    if (value < 0) out.push_back('-');
    return out + text;
  };
  std::string out = pad(year, 4) + "-" + pad(month, 2) + "-" + pad(day, 2) + " " + pad(hour, 2) + ":" +
                    pad(minute, 2) + ":" + pad(second, 2) + (hour < 12 ? " AM " : " PM ") +
                    weekdays[weekday_index];
  return out;
}

std::string RtspTemplates::visible(const std::string& text, std::size_t max_chars) {
  // 20 个以上连续字母数字（可能是密钥、随机数）只写长度。
  std::string out;
  std::size_t i = 0;
  while (i < text.size()) {
    const auto is_token = [](char c) {
      return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '+' || c == '/';
    };
    if (is_token(text[i])) {
      std::size_t j = i;
      while (j < text.size() && is_token(text[j])) ++j;
      if (j - i >= 20) {
        out += "<隐去 " + std::to_string(j - i) + " 字符>";
      } else {
        out += text.substr(i, j - i);
      }
      i = j;
      continue;
    }
    const char c = text[i];
    if (c == '\r') {
      out += "\\r";
    } else if (c == '\n') {
      out += "\\n";
    } else {
      out.push_back(c);
    }
    ++i;
  }
  if (out.size() <= max_chars) return out;
  return out.substr(0, max_chars) + "…（共 " + std::to_string(text.size()) + " 字符）";
}

std::string shown_payload(const common::Bytes& payload) {
  std::string text;
  const std::size_t limit = std::min<std::size_t>(payload.size(), kShownBytes);
  for (std::size_t i = 0; i < limit; ++i) {
    const int c = payload[i];
    if (c == 0x0D) {
      text += "\\r";
    } else if (c == 0x0A) {
      text += "\\n";
    } else if (c >= 0x20 && c <= 0x7E) {
      text.push_back(static_cast<char>(c));
    } else {
      text.push_back('.');
    }
  }
  // 长串隐去（与上游一致：只写长度）。
  std::string out;
  std::size_t i = 0;
  while (i < text.size()) {
    const char c = text[i];
    const bool token = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                       c == '+' || c == '/';
    if (!token) {
      out.push_back(c);
      ++i;
      continue;
    }
    std::size_t j = i;
    while (j < text.size()) {
      const char d = text[j];
      const bool t = (d >= '0' && d <= '9') || (d >= 'a' && d <= 'z') || (d >= 'A' && d <= 'Z') ||
                     d == '+' || d == '/';
      if (!t) break;
      ++j;
    }
    if (j - i >= 20) {
      out += "<隐去 " + std::to_string(j - i) + " 字符>";
    } else {
      out += text.substr(i, j - i);
    }
    i = j;
  }
  if (payload.size() > kShownBytes) out += "…（共 " + std::to_string(payload.size()) + " 字节）";
  return out;
}

} // namespace hicar7::hisight
