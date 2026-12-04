// SPDX-License-Identifier: GPL-3.0-only
// hisight 控制面的差分回放：直接读上游生成的 hisight-vectors.json（合成数据：密钥 00..0f、
// 确定的 IV 序列、构造的 H.264、保留域名），逐条比对
//   · 控制模板的 Date 头与请求首行
//   · 控制消息解析器（190 条语料 + 逐字节截断 + 头部区域单字节替换，约 9000 条）
//   · 能力协商（7 种配置 × 能力查询/能力选择）与 SETUP 应答 Transport
//   · 21 个控制会话的**逐步回放**：每一步期望的控制帧逐字节比对，并核对 IV 用量
// 容差与上游 RtspParserTest/CapabilitiesTest 一致（它们各有一处有意差异，见下面注释）。
#include "hisight/capabilities.h"
#include "hisight/control_framing.h"
#include "hisight/hisight_config.h"
#include "hisight/hisight_receiver.h"
#include "hisight/parameter_text.h"
#include "hisight/rtsp.h"

#include "check.h"
#include "common/aes_ctr.h"
#include "common/bytes.h"
#include "common/error.h"
#include "common/json.h"
#include "common/sha256.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

using hicar7::common::Bytes;
using hicar7::common::JsonCodec;
using hicar7::common::JsonValue;
using hicar7::common::MalformedMessage;
using hicar7::common::RangeError;
using hicar7::common::to_hex;
using hicar7::hisight::Capabilities;
using hicar7::hisight::ControlFraming;
using hicar7::hisight::HiSightConfig;
using hicar7::hisight::HiSightReceiver;
using hicar7::hisight::OrderedFields;
using hicar7::hisight::ParameterText;
using hicar7::hisight::RtspMessage;
using hicar7::hisight::RtspParser;
using hicar7::hisight::RtspTemplates;
using hicar7::hisight::parse_transport;

namespace {

void expect(bool condition, const std::string& what) {
  if (!condition) std::fprintf(stderr, "FAIL %s\n", what.c_str());
  CHECK_TRUE(condition);
}

// 上游向量文件里有**不成对**的代理项转义（remote 段的边界样例 `"\ud800"`）：本端 JSON 解码器按严格
// 规则拒绝它（孤立代理项不是合法 UTF-8）。这里只把**不成对的代理项**改写成 WTF-8 的三个字节，
// 其余转义（含 `\u0000`）原样保留——既不改向量文件，也不放松解码器。
std::string decode_unicode_escapes(const std::string& text) {
  const auto hex4 = [&](std::size_t at) -> int {
    int value = 0;
    for (std::size_t i = 0; i < 4; ++i) {
      const char c = text[at + i];
      value <<= 4;
      if (c >= '0' && c <= '9') {
        value |= c - '0';
      } else if (c >= 'a' && c <= 'f') {
        value |= c - 'a' + 10;
      } else if (c >= 'A' && c <= 'F') {
        value |= c - 'A' + 10;
      } else {
        return -1;
      }
    }
    return value;
  };
  std::string out;
  out.reserve(text.size());
  for (std::size_t i = 0; i < text.size();) {
    // 转义的反斜杠：`\\u0041` 是"字面反斜杠 + u0041"，不能当转义看。
    if (text[i] == '\\' && i + 1 < text.size() && text[i + 1] == '\\') {
      out += "\\\\";
      i += 2;
      continue;
    }
    if (text[i] != '\\' || i + 5 >= text.size() || text[i + 1] != 'u') {
      out.push_back(text[i]);
      ++i;
      continue;
    }
    const int cp = hex4(i + 2);
    if (cp < 0) {
      out.push_back(text[i]);
      ++i;
      continue;
    }
    const bool high = cp >= 0xD800 && cp <= 0xDBFF;
    const bool low = cp >= 0xDC00 && cp <= 0xDFFF;
    if (high && i + 11 < text.size() && text[i + 6] == '\\' && text[i + 7] == 'u') {
      const int pair_low = hex4(i + 8);
      if (pair_low >= 0xDC00 && pair_low <= 0xDFFF) {
        out.append(text, i, 12); // 合法代理对：原样保留
        i += 12;
        continue;
      }
    }
    if (high || low) {
      // 不成对：按 WTF-8 写成三个字节（解码器只拒绝 < 0x20 的原始字节，会原样收下）。
      const std::uint32_t value = static_cast<std::uint32_t>(cp);
      out.push_back(static_cast<char>(0xE0 | (value >> 12)));
      out.push_back(static_cast<char>(0x80 | ((value >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (value & 0x3F)));
      i += 6;
      continue;
    }
    out.append(text, i, 6); // 普通转义：原样保留
    i += 6;
  }
  return out;
}

// 按顺序交出给定 IV 的随机源（对应上游 FixedRandom）。
class FixedRandom : public hicar7::common::RandomSource {
public:
  explicit FixedRandom(std::vector<Bytes> ivs) : ivs_(std::move(ivs)) {}
  void next_bytes(std::uint8_t* out, std::size_t count) override {
    if (index_ >= ivs_.size()) throw hicar7::common::StateError("IV 用完了");
    const Bytes& iv = ivs_[index_++];
    if (iv.size() != count) throw hicar7::common::StateError("IV 长度不对");
    std::copy(iv.begin(), iv.end(), out);
  }
  std::size_t used() const { return index_; }

private:
  std::vector<Bytes> ivs_;
  std::size_t index_ = 0;
};

// 记录解出的访问单元（拷贝内容，避免留引用）。
struct RecordingSink : public hicar7::session::VideoSink {
  std::vector<std::size_t> sizes;
  std::vector<bool> keyframes;
  std::vector<std::string> hex;
  void on_access_unit(const hicar7::session::AccessUnit& unit) override {
    sizes.push_back(unit.size);
    keyframes.push_back(unit.keyframe);
    hex.push_back(to_hex(unit.data, unit.size));
  }
};

const JsonValue& need(const JsonValue& parent, const char* key) {
  const JsonValue* value = parent.find(key);
  if (value == nullptr) throw std::runtime_error(std::string("vectors 缺少字段 ") + key);
  return *value;
}

std::string str_of(const JsonValue& parent, const char* key) { return need(parent, key).text(); }

bool bool_of(const JsonValue& parent, const char* key) { return need(parent, key).as_bool(); }

int int_of(const JsonValue& parent, const char* key) {
  const std::string text = need(parent, key).text();
  return std::atoi(text.c_str());
}

std::string read_vectors_text() {
  // 先用 __FILE__ 定位：构建脚本把源码的绝对路径交给编译器，所以这与工作目录无关
  //（repeat-tests.sh 就不在仓库目录里跑二进制）。取不到再用几个常见工作目录兜底。
  const std::string source = __FILE__;
  const std::size_t slash = source.find_last_of('/');
  const std::string from_source =
      slash == std::string::npos ? std::string() : source.substr(0, slash + 1) + "vectors/hisight-vectors.json";
  const char* candidates[] = {"tests/vectors/hisight-vectors.json",
                              "../tests/vectors/hisight-vectors.json",
                              "native/hicar7-recv/tests/vectors/hisight-vectors.json",
                              "hicar-id7/native/hicar7-recv/tests/vectors/hisight-vectors.json",
                              "../hicar-id7/native/hicar7-recv/tests/vectors/hisight-vectors.json"};
  std::string tried;
  const auto try_open = [&](const std::string& path) -> std::optional<std::string> {
    if (path.empty()) return std::nullopt;
    std::ifstream file(path, std::ios::binary);
    if (!file) {
      tried += std::string(tried.empty() ? "" : "、") + path;
      return std::nullopt;
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return decode_unicode_escapes(buffer.str());
  };
  if (const auto text = try_open(from_source)) return *text;
  for (const char* path : candidates) {
    if (const auto text = try_open(path)) return *text;
  }
  throw std::runtime_error("找不到 hisight-vectors.json（试过：" + tried + "）");
}

const JsonValue& vectors_root() {
  static const JsonValue root = JsonCodec::parse(read_vectors_text(), "hisight 向量");
  return root;
}

std::string digest_message(const RtspMessage& message) {
  std::ostringstream text;
  text << message.first_line().size() << ':' << message.first_line() << '|';
  std::vector<std::string> names;
  for (const auto& item : message.headers()) names.push_back(item.first);
  std::sort(names.begin(), names.end());
  for (const std::string& name : names) {
    const std::string value = message.header_or_empty(name);
    text << name.size() << ':' << name << '=' << value.size() << ':' << value << '|';
  }
  text << to_hex(message.body()) << '|' << message.cseq();
  const std::string normalized = text.str();
  return to_hex(hicar7::common::Sha256::hash(normalized)).substr(0, 12);
}

// 上游生成脚本的摘要：截断长度不足时同样算摘要（内容一样）。
std::string digest_or_empty(const RtspMessage& message) { return digest_message(message); }

// 参考实现拒绝、本实现接受时，只允许下面两处有意的"更宽"（与上游 RtspParserTest 一致）。
bool has_blank_line(const Bytes& payload) {
  for (std::size_t i = 0; i + 3 < payload.size(); ++i) {
    if (payload[i] == 0x0D && payload[i + 1] == 0x0A && payload[i + 2] == 0x0D && payload[i + 3] == 0x0A) {
      return true;
    }
  }
  return false;
}

bool is_dated_keep_alive(const Bytes& payload, const RtspMessage& message) {
  return message.first_line().rfind("GET_PARAMETER ", 0) == 0 && message.header_count() == 2 &&
         message.header("date") != nullptr && !message.header_or_empty("date").empty() &&
         message.body().empty() && !has_blank_line(payload);
}

bool is_request_without_blank_line(const Bytes& payload, const RtspMessage& message) {
  if (has_blank_line(payload) || message.first_line().rfind("RTSP/", 0) == 0) return false;
  const std::string* length = message.header("content-length");
  if (length == nullptr || message.body().empty()) return false;
  return std::atoi(length->c_str()) == static_cast<int>(message.body().size());
}

HiSightConfig config_from(const JsonValue& obj) {
  const JsonValue* gop = obj.find("gop");
  const JsonValue* bitrate = obj.find("bitrate");
  return HiSightConfig(int_of(obj, "screenWidth"), int_of(obj, "screenHeight"),
                       int_of(obj, "videoWidth"), int_of(obj, "videoHeight"), int_of(obj, "fps"),
                       int_of(obj, "dpi"),
                       (gop != nullptr && !gop->is_null()) ? std::optional<int>(std::atoi(gop->text().c_str()))
                                                           : std::nullopt,
                       (bitrate != nullptr && !bitrate->is_null())
                           ? std::optional<int>(std::atoi(bitrate->text().c_str()))
                           : std::nullopt,
                       bool_of(obj, "touchInput"), bool_of(obj, "keyInput"), false,
                       bool_of(obj, "textInput"), int_of(obj, "deviceType"));
}

Bytes hex_bytes(const std::string& hex) { return hicar7::common::from_hex(hex); }

// 只收集控制连接上的发送字节（与向量的 out 一一对应）。
std::vector<Bytes> control_sends(const hicar7::session::HiSightOutputs& outputs) {
  std::vector<Bytes> out;
  for (const hicar7::session::HiSightOutput& output : outputs) {
    if (const auto* send = std::get_if<hicar7::session::HiSightSend>(&output)) {
      if (send->channel == hicar7::session::HiSightChannel::CONTROL) out.push_back(send->bytes);
    }
  }
  return out;
}

} // namespace

HICAR7_TEST(hisight_dates_match_vectors) {
  const JsonValue& dates = need(vectors_root(), "dates");
  int checked = 0;
  for (const JsonValue& item : dates.items()) {
    const std::int64_t millis = std::atoll(str_of(item, "utcMillis").c_str());
    const std::string want = str_of(item, "text");
    const std::string got = RtspTemplates::date(millis, 0);
    expect(got == want, "date(" + std::to_string(millis) + ") got " + got + " want " + want);
    ++checked;
  }
  expect(checked == 7, "日期样例条数 " + std::to_string(checked));
  // 本地时区：同一时刻在东八区是另一天的 08 点（上游测试同款）。
  expect(RtspTemplates::date(1767312000000LL, 8 * 60) == "2026-01-02 08:00:00 AM Fri",
         "GMT+08 的 Date 头");
  // 模板长度（上游 ControlBasicsTest 写死的两个值）。
  expect(RtspTemplates::announce_body().size() == 55, "ANNOUNCE 正文 55 字节");
  expect(RtspTemplates::announce().size() == 138, "ANNOUNCE 138 字节");
  expect(to_hex(ControlFraming::encode(Bytes(RtspTemplates::announce().begin(),
                                             RtspTemplates::announce().end())))
                 .substr(0, 8) == "0000008a",
         "ANNOUNCE 的控制帧长度前缀 0x8a");
  expect(RtspTemplates::teardown(5) == "TEARDOWN  RTSP/1.0\r\nCSeq: 5\r\n\r\n", "TEARDOWN 模板");
}

HICAR7_TEST(hisight_request_lines_match_vectors) {
  const JsonValue& lines = need(vectors_root(), "requestLines");
  int checked = 0;
  for (const JsonValue& item : lines.items()) {
    const std::string line = str_of(item, "line");
    const JsonValue* method = item.find("method");
    const bool expect_ok = method != nullptr && !method->is_null();
    std::string got;
    bool ok = true;
    try {
      got = RtspParser::request_method(line);
    } catch (const MalformedMessage&) {
      ok = false;
    }
    expect(ok == expect_ok, "request_method(" + line + ")");
    if (ok && expect_ok) expect(got == method->text(), "request_method(" + line + ") 方法名");
    ++checked;
  }
  expect(checked == 18, "请求首行样例条数 " + std::to_string(checked));
  // 方括号主机直接拒绝（与上游一致）。
  bool rejected = false;
  try {
    (void)RtspParser::request_method("GET_PARAMETER rtsp://[::1]/x RTSP/1.0");
  } catch (const MalformedMessage&) {
    rejected = true;
  }
  expect(rejected, "方括号主机（IPv6 字面量）应被拒绝");
}

HICAR7_TEST(hisight_parser_entries_match_vectors) {
  const JsonValue& parser = need(vectors_root(), "parser");
  const JsonValue& entries = need(parser, "entries");
  int strict_count = 0;
  int checked = 0;
  for (std::size_t index = 0; index < entries.items().size(); ++index) {
    const JsonValue& entry = entries.items()[index];
    const Bytes payload = hex_bytes(str_of(entry, "hex"));
    const bool want_ok = bool_of(entry, "ok");
    const std::string label = "语料 " + std::to_string(index);
    std::optional<RtspMessage> message;
    std::string error;
    try {
      message = RtspParser::parse(payload);
    } catch (const MalformedMessage& e) {
      error = e.what();
    }
    if (!message.has_value()) {
      // 参考实现接受、本实现拒绝：只允许"头部区域含控制字符"这一种（与上游一致）。
      if (want_ok) {
        expect(error == "控制消息头含控制字符", label + "：拒绝原因 " + error);
        const int body_start = int_of(entry, "bodyStart");
        bool has_control = false;
        for (int i = 0; i < body_start && i < static_cast<int>(payload.size()); ++i) {
          const int b = payload[static_cast<std::size_t>(i)];
          if (b == 0x0D && i + 1 < static_cast<int>(payload.size()) &&
              payload[static_cast<std::size_t>(i + 1)] == 0x0A) {
            ++i;
            continue;
          }
          if ((b < 0x20 && b != 0x09) || b == 0x7F) has_control = true;
        }
        expect(has_control, label + "：头部区域没有控制字符却被拒绝");
        ++strict_count;
      }
      ++checked;
      continue;
    }
    if (!want_ok) {
      // 有意的两处更宽：带时间的空 GET_PARAMETER 保活、少了头部结束空行的请求。
      expect(is_dated_keep_alive(payload, *message) || is_request_without_blank_line(payload, *message),
             label + "：参考实现拒绝的报文被接受了（非两处有意的更宽）");
      ++checked;
      continue;
    }
    expect(message->first_line() == str_of(entry, "first"), label + "：首行");
    expect(std::to_string(message->cseq()) == std::to_string(int_of(entry, "cseq")), label + "：CSeq");
    expect(to_hex(message->body()) == str_of(entry, "body"), label + "：正文");
    const JsonValue& headers = need(entry, "headers");
    expect(headers.members().size() == message->header_count(),
           label + "：头的数量 " + std::to_string(headers.members().size()) + " vs " +
               std::to_string(message->header_count()));
    for (const auto& header : headers.members()) {
      expect(message->header_or_empty(header.first) == header.second.text(),
             label + "：头 " + header.first);
    }
    ++checked;
  }
  expect(checked == 190, "语料条数 " + std::to_string(checked));
  expect(strict_count == 4, "更严格（头含控制字符）的条数 " + std::to_string(strict_count));
}

HICAR7_TEST(hisight_parser_truncations_and_mutations_match_vectors) {
  const JsonValue& parser = need(vectors_root(), "parser");
  const JsonValue& entries = need(parser, "entries");
  const JsonValue& derived = need(parser, "derived");
  std::vector<int> replacements;
  for (const JsonValue& item : need(parser, "replacements").items()) {
    replacements.push_back(std::atoi(item.text().c_str()));
  }
  int checked = 0;
  int accepted = 0;
  int rejected = 0;
  int stricter = 0;
  for (const JsonValue& item : derived.items()) {
    const std::size_t base_index = static_cast<std::size_t>(int_of(item, "base"));
    const Bytes base = hex_bytes(str_of(entries.items()[base_index], "hex"));
    const int mutation_end = int_of(item, "mutationEnd");
    const auto compare = [&](const Bytes& payload, const std::string& want, const std::string& label) {
      ++checked;
      std::optional<RtspMessage> message;
      std::string error;
      try {
        message = RtspParser::parse(payload);
      } catch (const MalformedMessage& e) {
        error = e.what();
      }
      if (!message.has_value()) {
        if (!want.empty()) {
          // 参考实现接受、本实现拒绝：只允许头部含控制字符。
          ++stricter;
          expect(error == "控制消息头含控制字符", label + "：拒绝原因 " + error);
        } else {
          ++rejected;
        }
        return;
      }
      if (want.empty()) {
        if (is_dated_keep_alive(payload, *message) || is_request_without_blank_line(payload, *message)) {
          return; // 两处有意的更宽
        }
        expect(false, label + "：参考实现拒绝的报文被接受了");
        return;
      }
      ++accepted;
      const std::string want_digest = want.substr(0, want.find('/'));
      expect(digest_or_empty(*message) == want_digest,
             label + "：摘要 " + digest_or_empty(*message) + " vs " + want_digest);
    };
    // 逐字节截断
    const JsonValue* prefixes = item.find("prefixes");
    for (std::size_t k = 0; k < base.size(); ++k) {
      std::string want;
      if (prefixes != nullptr) {
        const JsonValue* value = prefixes->find(std::to_string(k));
        if (value != nullptr && !value->is_null()) want = value->text();
      }
      compare(Bytes(base.begin(), base.begin() + static_cast<std::ptrdiff_t>(k)),
              want, "截断 " + std::to_string(base_index) + "/" + std::to_string(k));
    }
    // 头部区域的单字节替换
    const JsonValue* mutations = item.find("mutations");
    for (int pos = 0; pos < mutation_end; ++pos) {
      for (int rep : replacements) {
        if (base[static_cast<std::size_t>(pos)] == static_cast<std::uint8_t>(rep)) continue;
        Bytes mutated = base;
        mutated[static_cast<std::size_t>(pos)] = static_cast<std::uint8_t>(rep);
        std::string want;
        if (mutations != nullptr) {
          const JsonValue* value =
              mutations->find(std::to_string(pos) + ":" + std::to_string(rep));
          if (value != nullptr && !value->is_null()) want = value->text();
        }
        compare(mutated, want, "替换 " + std::to_string(base_index) + "/" + std::to_string(pos) +
                                  "/" + std::to_string(rep));
      }
    }
  }
  expect(checked > 3000, "差分语料条数 " + std::to_string(checked));
  std::fprintf(stderr, "parser differential: %d cases (%d accepted, %d rejected, %d stricter)\n",
               checked, accepted, rejected, stricter);
}

HICAR7_TEST(hisight_capabilities_get_match_vectors) {
  const JsonValue& section = need(vectors_root(), "capabilities");
  const JsonValue& configs = need(section, "configs");
  int checked = 0;
  for (const JsonValue& item : need(section, "get").items()) {
    const Bytes query = hex_bytes(str_of(item, "query"));
    const JsonValue& results = need(item, "results");
    for (const auto& result : results.members()) {
      const JsonValue* config = configs.find(result.first);
      if (config == nullptr) continue;
      // 具名保存：Capabilities 只借用指针，指向临时对象会悬垂（实测就是这么坑到自己的）。
      const HiSightConfig config_value = config_from(*config);
      const Capabilities capabilities(config_value);
      std::string got;
      bool threw = false;
      try {
        got = capabilities.response_body(query);
      } catch (const MalformedMessage&) {
        threw = true;
      }
      const bool want_null = result.second.is_null();
      if (want_null) {
        expect(threw, "能力查询应答应当拒绝（配置 " + result.first + "）");
      } else {
        expect(!threw && got == result.second.text(),
               "能力查询应答（配置 " + result.first + "）：got " + got.substr(0, 80) + " want " +
                   result.second.text().substr(0, 80));
      }
      ++checked;
    }
  }
  expect(checked >= 100, "能力查询样例 " + std::to_string(checked));
}

HICAR7_TEST(hisight_capabilities_set_match_vectors) {
  const JsonValue& section = need(vectors_root(), "capabilities");
  const JsonValue& configs = need(section, "configs");
  int checked = 0;
  for (const JsonValue& item : need(section, "set").items()) {
    const Bytes body = hex_bytes(str_of(item, "body"));
    const JsonValue& results = need(item, "results");
    for (const auto& result : results.members()) {
      const JsonValue* config = configs.find(result.first);
      if (config == nullptr) continue;
      const std::string label = "配置 " + result.first;
      const HiSightConfig config_value = config_from(*config); // 具名：Capabilities 只借用指针
      Capabilities capabilities(config_value);
      OrderedFields fields;
      bool parse_error = false;
      try {
        fields = ParameterText::parameters(body, nullptr);
      } catch (const MalformedMessage&) {
        parse_error = true;
      }
      if (parse_error) {
        expect(result.second.is_string() && result.second.text() == "parse-error",
               label + "：正文解析应当报错");
        ++checked;
        continue;
      }
      if (fields.contains(ParameterText::trigger())) {
        expect(result.second.is_string() && result.second.text() == "trigger", label + "：触发命令");
        ++checked;
        continue;
      }
      std::vector<std::string> notes;
      bool rejected = false;
      try {
        notes = capabilities.select(fields);
      } catch (const MalformedMessage&) {
        rejected = true;
      }
      if (result.second.is_string()) {
        const std::string want = result.second.text();
        if (want == "rejected") {
          // 有意差异：参考实现拒绝的选择，本实现若放行必须留下说明。
          if (rejected) {
            // 一致
          } else {
            expect(!notes.empty(), label + "：放行了参考实现拒绝的选择却没写说明");
          }
        } else {
          expect(false, label + "：未预期的结果 " + want);
        }
        ++checked;
        continue;
      }
      expect(!rejected, label + "：参考实现接受，本实现却拒绝");
      if (rejected) {
        ++checked;
        continue;
      }
      const JsonValue* selected = result.second.find("selected");
      if (selected != nullptr && selected->is_object()) {
        expect(capabilities.selection().has_value(), label + "：应当有视频选择");
        if (capabilities.selection().has_value()) {
          const auto& selection = *capabilities.selection();
          expect(selection.width == int_of(*selected, "width") &&
                     selection.height == int_of(*selected, "height") &&
                     selection.fps == int_of(*selected, "fps"),
                 label + "：视频选择");
        }
      } else {
        expect(!capabilities.selection().has_value(), label + "：不该有视频选择");
      }
      std::vector<std::string> setup_notes;
      std::optional<hicar7::hisight::MediaSetup> setup;
      try {
        setup = capabilities.media_setup(12345, 12346, &setup_notes);
      } catch (const MalformedMessage&) {
      }
      const JsonValue* expected_setup = result.second.find("setup");
      if (expected_setup != nullptr && expected_setup->is_object()) {
        expect(setup.has_value(), label + "：参考实现能完成 SETUP，本实现不能");
        if (setup.has_value()) {
          expect(setup_notes.empty(), label + "：参考实现照常完成，本实现不该降级");
          const JsonValue& events = need(*expected_setup, "events");
          std::vector<std::string> want_events;
          for (const JsonValue& e : events.items()) want_events.push_back(e.text());
          expect(setup->input_events == want_events, label + "：SETUP 输入事件");
          const JsonValue& vendors = need(*expected_setup, "vendors");
          std::vector<std::string> want_vendors;
          for (const JsonValue& v : vendors.items()) want_vendors.push_back(v.text());
          expect(setup->input_vendors == want_vendors, label + "：SETUP vendor");
          const JsonValue* source = expected_setup->find("source");
          if (source != nullptr && !source->is_null()) {
            expect(setup->source_device_type.has_value() &&
                       *setup->source_device_type == std::atoi(source->text().c_str()),
                   label + "：源设备类型");
          } else {
            expect(!setup->source_device_type.has_value(), label + "：不该有源设备类型");
          }
        }
      }
      std::vector<std::string> remote_notes;
      std::optional<hicar7::hisight::MediaSetup> no_remote;
      try {
        no_remote = capabilities.media_setup(12345, -1, &remote_notes);
      } catch (const MalformedMessage&) {
      }
      if (bool_of(result.second, "setupNoRemote")) {
        expect(no_remote.has_value(), label + "：不给回控端口也应当能 SETUP");
        if (no_remote.has_value()) expect(remote_notes.empty(), label + "：不给回控端口时不该有说明");
      }
      ++checked;
    }
  }
  expect(checked >= 700, "能力选择样例 " + std::to_string(checked));
}

HICAR7_TEST(hisight_transport_matches_vectors) {
  const JsonValue& section = need(vectors_root(), "capabilities");
  int checked = 0;
  for (const JsonValue& item : need(section, "transport").items()) {
    const std::string value = str_of(item, "value");
    std::optional<hicar7::hisight::TransportPorts> ports;
    try {
      ports = parse_transport(value);
    } catch (const MalformedMessage&) {
    }
    if (bool_of(item, "ok")) {
      expect(ports.has_value(), "Transport 应当接受：" + value);
      if (ports.has_value()) {
        expect(ports->server_port == int_of(item, "server"), "Transport server_port：" + value);
        expect(ports->remote_control_port == int_of(item, "remote"), "Transport remote：" + value);
      }
    } else {
      expect(!ports.has_value(), "Transport 应当拒绝：" + value);
    }
    ++checked;
  }
  expect(checked == 22, "Transport 样例 " + std::to_string(checked));
}

HICAR7_TEST(hisight_video_reaches_the_sink_through_the_receiver) {
  // 视频通路接线：feed_video → 拆包 → VideoSink（端口类型）。上游向量对同一个流用**多种切分**
  // （splits）各跑一遍并要求结果一致，所以这里也验证"整段一次喂"与"逐字节喂"的结果相同，
  // 再与向量里的 frames 比对（内容、长度、关键帧标记）。
  const Bytes key = hex_bytes(str_of(vectors_root(), "key"));
  const HiSightConfig config(640, 480, 640, 480, 30, 160);
  int cases_checked = 0;
  int frames_checked = 0;
  int feed_errors = 0;
  int chunk_mismatches = 0;
  int skipped_for_reference_errors = 0;
  for (const JsonValue& item : need(vectors_root(), "video").items()) {
    const std::string name = str_of(item, "name");
    const Bytes stream = hex_bytes(str_of(item, "stream"));

    struct Result {
      bool threw = false;
      std::vector<std::string> hex;
      std::vector<std::size_t> sizes;
      std::vector<bool> keyframes;
    };
    const auto run = [&](bool byte_by_byte) -> Result {
      FixedRandom random({});
      RecordingSink sink;
      HiSightReceiver receiver(key, config, random, sink, 0);
      Result out;
      try {
        if (byte_by_byte) {
          for (std::size_t i = 0; i < stream.size(); ++i) {
            receiver.feed_video(stream.data() + i, 0, 1);
          }
        } else {
          receiver.feed_video(stream.data(), 0, stream.size());
        }
      } catch (const MalformedMessage&) {
        out.threw = true;
      }
      out.hex = std::move(sink.hex);
      out.sizes = std::move(sink.sizes);
      out.keyframes = std::move(sink.keyframes);
      return out;
    };
    const Result whole = run(false);
    const Result incremental = run(true);

    if (whole.threw) ++feed_errors;
    // 切分不该影响结果（流式解析器的基本性质）
    if (whole.threw != incremental.threw || whole.hex != incremental.hex) {
      ++chunk_mismatches;
      expect(false, name + "：整段喂与逐字节喂的结果不同（整段 " + std::to_string(whole.hex.size()) +
                        " 帧，逐字节 " + std::to_string(incremental.hex.size()) + " 帧）");
    }
    if (!whole.threw) {
      // 只有"参考实现整段都没报错"的样例才适合整段喂后比对帧列表：带 errorAt 的样例里，
      // 参考实现提前停下，它的 frames 只覆盖报错之前；那种切分回放由 test_hisight.cpp 覆盖。
      bool reference_errors = false;
      for (const JsonValue& split : need(item, "splits").items()) {
        if (int_of(split, "errorAt") >= 0) reference_errors = true;
      }
      if (reference_errors) {
        ++skipped_for_reference_errors;
        ++cases_checked;
        continue;
      }
      const JsonValue& frames = need(item, "frames");
      expect(whole.sizes.size() == frames.items().size(),
             name + "：解出帧数 " + std::to_string(whole.sizes.size()) + " vs " +
                 std::to_string(frames.items().size()) + "（本机帧长 " +
                 [&] {
                   std::string sizes;
                   for (std::size_t s : whole.sizes) sizes += std::to_string(s) + " ";
                   return sizes;
                 }() +
                 "；向量 " +
                 [&] {
                   std::string sizes;
                   for (const JsonValue& f : frames.items()) {
                     sizes += std::to_string(int_of(f, "esLength")) + " ";
                   }
                   return sizes;
                 }() +
                 "）");
      const std::size_t limit = std::min(whole.sizes.size(), frames.items().size());
      for (std::size_t i = 0; i < limit; ++i) {
        const JsonValue& frame = frames.items()[i];
        // 大帧在向量里只留 digest 与长度（es 为 null），逐字节比对退化成摘要比对。
        const JsonValue* es = frame.find("es");
        const std::string want_hex = (es != nullptr && es->is_string()) ? es->text() : std::string();
        const std::string want_sha = str_of(frame, "esSha256");
        expect(whole.sizes[i] == static_cast<std::size_t>(int_of(frame, "esLength")),
               name + "：第 " + std::to_string(i) + " 帧长度 " + std::to_string(whole.sizes[i]) +
                   " vs " + std::to_string(int_of(frame, "esLength")));
        if (!want_hex.empty()) {
          expect(whole.hex[i] == want_hex, name + "：第 " + std::to_string(i) + " 帧内容");
        }
        expect(to_hex(hicar7::common::Sha256::hash(hex_bytes(whole.hex[i]))) == want_sha,
               name + "：第 " + std::to_string(i) + " 帧摘要（got " +
                   to_hex(hicar7::common::Sha256::hash(hex_bytes(whole.hex[i]))).substr(0, 16) + " want " +
                   want_sha.substr(0, 16) + "）");
        bool want_keyframe = false;
        for (const JsonValue& nal : need(frame, "nal").items()) {
          if (std::atoi(nal.text().c_str()) == 5) want_keyframe = true;
        }
        expect(whole.keyframes[i] == want_keyframe,
               name + "：第 " + std::to_string(i) + " 帧关键帧标记");
        ++frames_checked;
      }
    }
    ++cases_checked;
  }
  expect(cases_checked == 33, "视频样例条数 " + std::to_string(cases_checked));
  // 33 个样例里多数是"非法流"（喂进去就该报错），只有少数能走到比对帧内容这一步。
  expect(frames_checked >= 5, "核对过的访问单元数 " + std::to_string(frames_checked));
  expect(chunk_mismatches == 0, "切分不该影响解出的帧");
  std::fprintf(stderr,
               "video wiring: %d cases, %d frames through the sink, %d feed errors, "
               "%d cases skipped (reference errors mid-stream)\n",
               cases_checked, frames_checked, feed_errors, skipped_for_reference_errors);
}

HICAR7_TEST(hisight_control_sessions_match_vectors) {
  const Bytes key = hex_bytes(str_of(vectors_root(), "key"));
  const JsonValue& sessions = need(vectors_root(), "control");
  int sessions_checked = 0;
  int steps_checked = 0;
  int error_steps = 0;
  int reference_error_tolerated = 0;
  int thrown_steps = 0;
  for (const JsonValue& session : sessions.items()) {
    const std::string name = str_of(session, "name");
    const JsonValue& expected_setups = need(session, "setup");
    std::vector<Bytes> ivs;
    for (const JsonValue& iv : need(session, "ivs").items()) ivs.push_back(hex_bytes(iv.text()));
    const int ivs_used = int_of(session, "ivsUsed");
    const std::int64_t wall = std::atoll(str_of(session, "wallMillis").c_str());

    FixedRandom random(ivs);
    RecordingSink sink;
    const HiSightConfig config_value = config_from(need(session, "config"));
    HiSightReceiver receiver(key, config_value, random, sink, 0);

    // 与上游 ReceiverVectorTest 相同的口径：整段线上字节按顺序累积比对；
    // 出错那一步的帧会由 shutdown() 补发，因此位置仍然对齐。
    std::vector<std::string> expected_wire;
    std::vector<std::string> actual_wire;
    std::vector<hicar7::session::HiSightOutput> events;
    int remote_port = -1;
    bool failed_before = false;
    bool stop_replay = false;

    for (const JsonValue& step : need(session, "steps").items()) {
      const std::string op = str_of(step, "op");
      const JsonValue& expected_out = need(step, "out");
      for (const JsonValue& item : expected_out.items()) expected_wire.push_back(item.text());
      const std::string label = name + " 第 " + std::to_string(steps_checked) + " 步 " + op;

      hicar7::session::HiSightOutputs outputs;
      if (op == "start") {
        outputs = receiver.start();
      } else if (op == "feed") {
        const Bytes input = hex_bytes(str_of(step, "in"));
        const bool reference_error = bool_of(step, "error");
        if (reference_error) ++error_steps;
        try {
          outputs = receiver.feed_control(input.data(), 0, input.size(), wall);
          if (reference_error) {
            // 有意的差异：参考实现在这一步报错结束，本实现回应答、写说明、继续（手机各版本写法不同）。
            // 必须留下说明；这段对话只核对到这一步之前（与上游一致）。
            bool has_note = false;
            for (const hicar7::session::HiSightOutput& item : outputs) {
              if (std::holds_alternative<hicar7::session::HiSightNote>(item)) has_note = true;
            }
            expect(has_note, label + "：参考实现报错，本实现放行却没写说明");
            ++reference_error_tolerated;
            stop_replay = true;
          }
        } catch (const MalformedMessage&) {
          expect(reference_error, label + "：本实现报错，参考实现没有");
          failed_before = true;
          ++thrown_steps;
          outputs.clear();
        }
      } else if (op == "media_connected") {
        outputs = receiver.on_video_connected();
        if (remote_port != -1) {
          expect(outputs.empty(), label + "：回控未就绪时不应发 PLAY");
          for (hicar7::session::HiSightOutput& item : receiver.on_remote_control_connected()) {
            outputs.push_back(std::move(item));
          }
        }
      } else if (op == "shutdown") {
        outputs = receiver.shutdown();
      } else {
        expect(false, name + "：未知的步骤 " + op);
        continue;
      }

      if (stop_replay) break; // 与上游一致：参考实现报错而本实现放行时，只核对到这一步之前

      const std::vector<Bytes> sent = control_sends(outputs);
      for (const Bytes& bytes : sent) actual_wire.push_back(to_hex(bytes));
      if (!failed_before && op != "shutdown") {
        expect(sent.size() == expected_out.items().size(),
               label + "：控制帧条数 " + std::to_string(sent.size()) + " vs " +
                   std::to_string(expected_out.items().size()));
        const std::size_t limit = std::min(sent.size(), expected_out.items().size());
        for (std::size_t i = 0; i < limit; ++i) {
          expect(to_hex(sent[i]) == expected_out.items()[i].text(),
                 label + "：第 " + std::to_string(i) + " 条控制帧\n  got  " + to_hex(sent[i]) +
                     "\n  want " + expected_out.items()[i].text());
        }
      }
      for (const hicar7::session::HiSightOutput& output : outputs) {
        if (const auto* connect = std::get_if<hicar7::session::HiSightConnect>(&output)) {
          if (connect->channel == hicar7::session::HiSightChannel::REMOTE_CONTROL) {
            remote_port = connect->port;
          }
        }
        if (!std::holds_alternative<hicar7::session::HiSightSend>(output)) events.push_back(output);
      }
      ++steps_checked;
    }

    if (!stop_replay) {
      expect(expected_wire.size() == actual_wire.size(),
             name + "：整段线上字节条数 " + std::to_string(actual_wire.size()) + " vs " +
                 std::to_string(expected_wire.size()));
      const std::size_t limit = std::min(expected_wire.size(), actual_wire.size());
      for (std::size_t i = 0; i < limit; ++i) {
        expect(expected_wire[i] == actual_wire[i], name + "：整段线上第 " + std::to_string(i) + " 条");
      }
      expect(random.used() == static_cast<std::size_t>(ivs_used),
             name + "：IV 用量 " + std::to_string(random.used()) + " vs " + std::to_string(ivs_used));

      // 协商结果与连接端口
      std::vector<hicar7::session::HiSightStreamNegotiated> negotiated;
      std::vector<int> video_ports;
      std::vector<int> remote_ports;
      for (const hicar7::session::HiSightOutput& output : events) {
        if (const auto* item = std::get_if<hicar7::session::HiSightStreamNegotiated>(&output)) {
          negotiated.push_back(*item);
        } else if (const auto* connect = std::get_if<hicar7::session::HiSightConnect>(&output)) {
          if (connect->channel == hicar7::session::HiSightChannel::VIDEO) {
            video_ports.push_back(connect->port);
          } else if (connect->channel == hicar7::session::HiSightChannel::REMOTE_CONTROL) {
            remote_ports.push_back(connect->port);
          }
        }
      }
      expect(negotiated.size() == expected_setups.items().size(),
             name + "：SETUP 次数 " + std::to_string(negotiated.size()) + " vs " +
                 std::to_string(expected_setups.items().size()));
      const std::size_t setup_limit = std::min(negotiated.size(), expected_setups.items().size());
      for (std::size_t i = 0; i < setup_limit; ++i) {
        const JsonValue& want = expected_setups.items()[i];
        expect(negotiated[i].width == int_of(want, "width") &&
                   negotiated[i].height == int_of(want, "height") &&
                   negotiated[i].fps == int_of(want, "fps"),
               name + "：协商尺寸/帧率");
        if (video_ports.size() == 1) {
          expect(video_ports[0] == int_of(want, "serverPort"), name + "：视频端口");
        }
        const int want_remote = int_of(want, "remotePort");
        const int got_remote = remote_ports.empty() ? -1 : remote_ports[0];
        expect(got_remote == want_remote, name + "：回控端口 " + std::to_string(got_remote) + " vs " +
                                              std::to_string(want_remote));
      }
      // 会话结束时的最后两项一定是 CloseAll、Ended
      int ended_count = 0;
      for (const hicar7::session::HiSightOutput& output : events) {
        if (std::holds_alternative<hicar7::session::HiSightEnded>(output)) ++ended_count;
      }
      expect(ended_count <= 1, name + "：Ended 最多一次");
      if (ended_count == 1) {
        expect(events.size() >= 2 &&
                   std::holds_alternative<hicar7::session::HiSightCloseAll>(events[events.size() - 2]) &&
                   std::holds_alternative<hicar7::session::HiSightEnded>(events.back()),
               name + "：最后两项必须是 CloseAll、Ended");
      }
    }
    ++sessions_checked;
  }
  expect(sessions_checked == 21, "控制会话条数 " + std::to_string(sessions_checked));
  expect(error_steps > 0, "应当有参考实现报错的步骤");
  std::fprintf(stderr,
               "control sessions: %d sessions, %d steps, %d reference-error steps "
               "(%d tolerated as intentional, %d also thrown)\n",
               sessions_checked, steps_checked, error_steps, reference_error_tolerated, thrown_steps);
}
