// SPDX-License-Identifier: GPL-3.0-only
#include "hisight/capabilities.h"

#include <algorithm>
#include <map>

#include "common/error.h"
#include "hisight/rtsp.h"

namespace hicar7::hisight {
namespace {

// 说明里最多列这么多个没声明的事件、每个最多这么多字符；音频值最多这么多字符。
constexpr int kExtraEventsShown = 8;
constexpr std::size_t kEventNameMax = 40;
constexpr std::size_t kAudioNoteMax = 120;

const std::vector<std::string>& video_fields() {
  static const std::vector<std::string> fields = {"codecs",   "fps",        "gop",       "bitrate",
                                                  "vbr-min",  "vbr-max",    "dpi",       "scr-w",
                                                  "scr-h",    "width",      "height",    "color-standard"};
  return fields;
}

// 手机回显、本端不用的视频字段（GOP、码率）：格式不合规只忽略，不让协商因此失败。
const std::vector<std::string>& echo_only_video_fields() {
  static const std::vector<std::string> fields = {"gop", "bitrate"};
  return fields;
}

const std::vector<std::string>& device_fields() {
  static const std::vector<std::string> fields = {"device_type", "subtype", "source_device_type",
                                                  "source_subtype"};
  return fields;
}

const std::vector<std::string>& input_selection_fields() {
  static const std::vector<std::string> fields = {"input_category_list", "generic_cap_list",
                                                  "vendor_cap_list"};
  return fields;
}

const std::vector<std::string>& transport_fields() {
  static const std::vector<std::string> fields = {"server_port", "remotectl_port", "rtcp_port",
                                                  "client_port"};
  return fields;
}

bool in_list(const std::vector<std::string>& list, const std::string& value) {
  return std::find(list.begin(), list.end(), value) != list.end();
}

std::vector<std::string> split(const std::string& text, char separator) {
  std::vector<std::string> parts;
  std::size_t at = 0;
  for (;;) {
    const std::size_t next = text.find(separator, at);
    if (next == std::string::npos) {
      parts.push_back(text.substr(at));
      return parts;
    }
    parts.push_back(text.substr(at, next - at));
    at = next + 1;
  }
}

// Kotlin 的 `split(", ")`：只在正好是逗号加空格处切。
std::vector<std::string> split_comma_space(const std::string& text) {
  std::vector<std::string> parts;
  std::size_t at = 0;
  for (;;) {
    const std::size_t next = text.find(", ", at);
    if (next == std::string::npos) {
      parts.push_back(text.substr(at));
      return parts;
    }
    parts.push_back(text.substr(at, next - at));
    at = next + 2;
  }
}

} // namespace

const std::vector<std::string>& Capabilities::touch_events() {
  static const std::vector<std::string> events = {"left_point_down", "left_point_up", "left_move"};
  return events;
}

const std::vector<std::string>& Capabilities::key_events() {
  static const std::vector<std::string> events = {"left_key_down", "left_key_up"};
  return events;
}

bool Capabilities::contains(const std::vector<std::string>& list, const std::string& value) {
  return std::find(list.begin(), list.end(), value) != list.end();
}

Capabilities::Capabilities(const HiSightConfig& config) : config_(&config) {
  if (config.touch_input()) {
    for (const std::string& e : touch_events()) advertised_events_.push_back(e);
  }
  if (config.key_input() || config.media_key_input()) {
    for (const std::string& e : key_events()) advertised_events_.push_back(e);
  }
  if (config.media_key_input() && !config.key_input()) optional_events_ = key_events();
  for (const std::string& e : advertised_events_) {
    if (!contains(optional_events_, e)) required_events_.push_back(e);
  }
  if (config.text_input()) advertised_vendors_.push_back(text_vendor());
}

std::string Capabilities::video_formats() const {
  std::vector<std::string> items;
  items.push_back("codecs 1");
  items.push_back("fps " + std::to_string(config_->fps()));
  if (config_->gop().has_value()) items.push_back("gop " + std::to_string(*config_->gop()));
  if (config_->bitrate().has_value()) items.push_back("bitrate " + std::to_string(*config_->bitrate()));
  items.push_back("dpi " + std::to_string(config_->dpi()));
  items.push_back("scr-w " + std::to_string(config_->screen_width()));
  items.push_back("scr-h " + std::to_string(config_->screen_height()));
  items.push_back("width " + std::to_string(config_->video_width()));
  items.push_back("height " + std::to_string(config_->video_height()));
  std::string out;
  for (std::size_t i = 0; i < items.size(); ++i) {
    if (i > 0) out += ";";
    out += items[i];
  }
  return out;
}

std::string Capabilities::response_body(const common::Bytes& query) const {
  std::map<std::string, std::string> supported;
  supported["his_version"] = "1.1";
  supported["his_video_formats"] = video_formats();
  supported["his_feature"] = "input_feature_set=;";
  supported["his_device_type"] = "device_type " + std::to_string(config_->device_type()) + ";subtype 0;";
  if (!advertised_events_.empty()) {
    std::string value = "input_category_list=GENERIC;generic_cap_list=";
    for (std::size_t i = 0; i < advertised_events_.size(); ++i) {
      if (i > 0) value += ", ";
      value += advertised_events_[i];
    }
    value += ";";
    if (!advertised_vendors_.empty()) {
      value += "vendor_cap_list=";
      for (std::size_t i = 0; i < advertised_vendors_.size(); ++i) {
        if (i > 0) value += ", ";
        value += advertised_vendors_[i];
      }
      value += ";";
    }
    supported["his_uibc_capability"] = value;
  }
  std::string out;
  for (const std::string& name : ParameterText::query_names(query)) {
    const auto found = supported.find(name);
    if (found == supported.end()) continue;
    out += name + ": " + found->second + "\r\n";
  }
  return out;
}

std::string Capabilities::shown(const std::string& text) {
  std::string out;
  for (char c : text) {
    if (c >= ' ' && c <= '~') out.push_back(c);
    if (out.size() >= kAudioNoteMax) break;
  }
  return out;
}

std::optional<int> Capabilities::decimal_or_null(const std::string& text) {
  if (text.empty() || text.size() > 10) return std::nullopt;
  long long value = 0;
  for (char c : text) {
    if (c < '0' || c > '9') return std::nullopt;
    value = value * 10 + (c - '0');
  }
  if (value > 2147483647LL) return std::nullopt;
  return static_cast<int>(value);
}

bool Capabilities::is_accepted_version(const std::string& text) {
  const std::size_t dot = text.find('.');
  const std::string int_part = dot == std::string::npos ? text : text.substr(0, dot);
  const bool has_fraction = dot != std::string::npos;
  const std::string fraction = has_fraction ? text.substr(dot + 1) : std::string();
  if (int_part.empty()) return false;
  for (char c : int_part) {
    if (c < '0' || c > '9') return false;
  }
  if (has_fraction) {
    if (fraction.empty()) return false;
    for (char c : fraction) {
      if (c < '0' || c > '9') return false;
    }
  }
  // 规范化后与 1.0 / 1.1 比较（等价于上游的 BigDecimal.compareTo）。
  std::string int_norm = int_part;
  std::size_t first_nonzero = int_norm.find_first_not_of('0');
  int_norm = first_nonzero == std::string::npos ? "" : int_norm.substr(first_nonzero);
  std::string frac_norm = fraction;
  const std::size_t last_nonzero = frac_norm.find_last_not_of('0');
  frac_norm = last_nonzero == std::string::npos ? "" : frac_norm.substr(0, last_nonzero + 1);
  return int_norm == "1" && (frac_norm.empty() || frac_norm == "1");
}

OrderedIntFields Capabilities::lenient_integers(const std::string& value,
                                                const std::vector<std::string>& known,
                                                std::vector<std::string>* notes,
                                                const std::string& what) const {
  OrderedIntFields result;
  std::vector<std::string> skipped;
  const std::vector<std::string> parts = split(value, ';');
  for (std::size_t i = 0; i < parts.size(); ++i) {
    const std::string& part = parts[i];
    const std::string trimmed = ParameterText::trim_space_tab(part);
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
    if (tokens.empty()) {
      if (i + 1 != parts.size()) skipped.push_back("（空项）");
      continue;
    }
    const std::optional<int> number = tokens.size() == 2 ? decimal_or_null(tokens[1]) : std::nullopt;
    if (!in_list(known, tokens[0]) || !number.has_value() || result.contains(tokens[0])) {
      if (!in_list(echo_only_video_fields(), tokens[0])) skipped.push_back(part);
      continue;
    }
    result.put(tokens[0], *number);
  }
  if (!skipped.empty()) {
    std::string joined;
    for (std::size_t i = 0; i < skipped.size(); ++i) {
      if (i > 0) joined += "；";
      joined += shown(skipped[i]);
    }
    notes->push_back("手机的" + what + "里有读不了或不用的项（" + joined + "），忽略");
  }
  return result;
}

// 解析手机的输入选择：没声明的项与重复项丢掉，必须的事件没选全就抛异常（由 select 改成"这次不能触控"）。
Capabilities::InputChoice Capabilities::input_selection(const std::string& value,
                                                        std::vector<std::string>* notes) const {
  std::vector<std::string> parts = split(value, ';');
  if (!parts.empty() && parts.back().empty()) parts.pop_back();
  OrderedFields fields;
  std::vector<std::string> ignored;
  for (const std::string& part : parts) {
    const std::size_t eq = part.find('=');
    const std::string name = ParameterText::trim_space_tab(eq != std::string::npos ? part.substr(0, eq) : part);
    if (eq == std::string::npos || !in_list(input_selection_fields(), name) || fields.contains(name)) {
      ignored.push_back(part);
      continue;
    }
    fields.put(name, part.substr(eq + 1));
  }
  if (!ignored.empty()) {
    std::string joined;
    for (std::size_t i = 0; i < ignored.size(); ++i) {
      if (i > 0) joined += "；";
      joined += shown(ignored[i]);
    }
    notes->push_back("手机的输入选择里有不认识或重复的项（" + joined + "），忽略");
  }
  const std::string* category = fields.find("input_category_list");
  const std::string* generic = fields.find("generic_cap_list");
  if (category == nullptr || ParameterText::trim_space_tab(*category) != "GENERIC" || generic == nullptr) {
    throw common::MalformedMessage("不是已声明的 GENERIC 类别");
  }
  const std::vector<std::string> listed = generic->empty() ? std::vector<std::string>{}
                                                           : split_comma_space(*generic);
  std::vector<std::string> declared;
  for (const std::string& item : listed) {
    if (contains(advertised_events_, item)) declared.push_back(item);
  }
  std::vector<std::string> events;
  for (const std::string& item : declared) {
    if (!contains(events, item)) events.push_back(item);
  }
  std::vector<std::string> extra;
  for (const std::string& item : listed) {
    if (!contains(advertised_events_, item) && !contains(extra, item)) extra.push_back(item);
  }
  if (!extra.empty() || events.size() != declared.size()) {
    std::string shown_extra;
    const std::size_t limit = std::min<std::size_t>(extra.size(), static_cast<std::size_t>(kExtraEventsShown));
    for (std::size_t i = 0; i < limit; ++i) {
      if (i > 0) shown_extra += "、";
      std::string name;
      for (char c : extra[i]) {
        if (c >= ' ' && c <= '~') name.push_back(c);
        if (name.size() >= kEventNameMax) break;
      }
      shown_extra += name;
    }
    std::string joined_events;
    for (std::size_t i = 0; i < events.size(); ++i) {
      if (i > 0) joined_events += "、";
      joined_events += events[i];
    }
    notes->push_back("手机的输入选择里有车机没声明的事件（" + (extra.empty() ? std::string("无") : shown_extra) +
                     "）或重复项，只用声明过的：" + joined_events);
  }
  for (const std::string& required : required_events_) {
    if (!contains(events, required)) throw common::MalformedMessage("缺少已声明的事件");
  }
  // 可选的按键事件只选了一半：当作没选，免得按下发得出去、抬起发不出去。
  for (const std::string& optional : optional_events_) {
    if (!contains(events, optional)) {
      std::vector<std::string> filtered;
      for (const std::string& item : events) {
        if (!contains(optional_events_, item)) filtered.push_back(item);
      }
      events = filtered;
      break;
    }
  }
  std::vector<std::string> vendors;
  const std::string* vendor_list = fields.find("vendor_cap_list");
  if (vendor_list != nullptr) {
    const std::vector<std::string> all = split_comma_space(*vendor_list);
    for (const std::string& item : all) {
      if (contains(advertised_vendors_, item) && !contains(vendors, item)) vendors.push_back(item);
    }
    if (vendors.size() != all.size()) {
      notes->push_back("手机的 vendor 输入选择有重复或没声明的项（" + shown(*vendor_list) + "），只用声明过的");
    }
  }
  std::vector<std::string> sorted_expected = advertised_vendors_;
  std::vector<std::string> sorted_chosen = vendors;
  std::sort(sorted_expected.begin(), sorted_expected.end());
  std::sort(sorted_chosen.begin(), sorted_chosen.end());
  if (sorted_chosen != sorted_expected) {
    notes->push_back("手机没有选回成文输入，这次不能直接发文字");
  }
  InputChoice choice;
  choice.events = events;
  choice.vendors = vendors;
  return choice;
}

std::vector<std::string> Capabilities::select(const OrderedFields& fields) {
  std::vector<std::string> notes;
  if (fields.empty()) throw common::MalformedMessage("能力选择为空");
  std::vector<std::string> unknown;
  for (const std::string& name : fields.names()) {
    if (!in_list(ParameterText::capability_fields(), name) && !in_list(ParameterText::metadata_fields(), name)) {
      unknown.push_back(name);
    }
  }
  if (!unknown.empty()) {
    std::string joined;
    for (std::size_t i = 0; i < unknown.size(); ++i) {
      if (i > 0) joined += "、";
      joined += shown(unknown[i]);
    }
    notes.push_back("能力选择里有不认识的字段（" + joined + "），不按它们处理");
  }
  if (const std::string* version = fields.find("his_version")) {
    if (!is_accepted_version(*version)) {
      notes.push_back("手机报的投屏版本是「" + shown(*version) + "」（车机声明 1.1），按 1.1 的流程继续");
    }
  }
  if (const std::string* audio = fields.find("his_audio_codecs")) {
    std::string lowered = *audio;
    std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lowered != "none") {
      notes.push_back("手机选了投屏通道上的音频「" + shown(*audio) + "」（车机没声明），照常继续；这条连接不从投屏通道收声音");
    }
  }

  std::vector<std::string> events = input_events_;
  std::vector<std::string> vendors = input_vendors_;
  bool off = input_off_;
  const std::string* uibc = fields.find("his_uibc_capability");
  if (!advertised_events_.empty()) {
    // 只声明了可选的按键事件时，手机不选（不给或给 none）只是这次没有媒体键。
    const bool optional_only = required_events_.empty() && advertised_vendors_.empty();
    std::string lowered = uibc == nullptr ? std::string() : *uibc;
    std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (uibc == nullptr || lowered == "none") {
      if (!optional_only) notes.push_back("手机没有选择输入能力，这次不能触控");
      events.clear();
      vendors.clear();
      off = !optional_only;
    } else {
      try {
        const InputChoice choice = input_selection(*uibc, &notes);
        events = choice.events;
        vendors = choice.vendors;
        off = false;
      } catch (const common::MalformedMessage& error) {
        notes.push_back("手机的输入选择用不了（" + std::string(error.what()) + "：" + shown(*uibc) +
                        "），这次不能触控");
        events.clear();
        vendors.clear();
        off = true;
      }
    }
  } else if (uibc != nullptr) {
    std::string lowered = *uibc;
    std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lowered != "none") {
      notes.push_back("手机选了输入能力「" + shown(*uibc) + "」（车机没声明），不按它处理");
    }
  }
  if (const std::string* media = fields.find("his_media_capability")) {
    std::string lowered = *media;
    std::transform(lowered.begin(), lowered.end(), lowered.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (!lowered.empty() && lowered != "none") {
      notes.push_back("手机选了扩展媒体能力「" + shown(*media) + "」（车机没声明），照常继续，不按它处理");
    }
  }
  if (const std::string* vtp = fields.find("his_vtp")) {
    notes.push_back("手机选了 VTP「" + shown(*vtp) + "」（车机没声明、也不支持），照常按 TCP 收视频");
  }
  if (const std::string* feature = fields.find("his_feature")) {
    if (*feature != "input_feature_set=;") {
      notes.push_back("手机选了输入功能「" + shown(*feature) + "」（车机没声明），照常继续，不按它处理");
    }
  }

  std::optional<int> source = source_device_type_;
  const std::string* device_value = fields.find("his_device_type");
  if (config_->device_type() == 5 && device_value == nullptr) {
    notes.push_back("手机没有选回接收端类型 5，照常继续");
  }
  if (device_value != nullptr) {
    const OrderedIntFields parsed = lenient_integers(*device_value, device_fields(), &notes, "接收端类型");
    if (parsed.get_or("device_type", config_->device_type()) != config_->device_type() ||
        parsed.get_or("subtype", 0) != 0) {
      notes.push_back("手机选的接收端类型「" + shown(*device_value) + "」与声明不符，照常继续");
    }
    if (const int* value = parsed.find("source_device_type")) source = *value;
  }
  if (config_->key_input() && source.value_or(0) != 7) {
    notes.push_back("手机没有选源设备类型 7，按键只发基础键");
  }

  const std::string* formats = fields.find("his_video_formats");
  if (formats == nullptr) {
    input_events_ = events;
    input_vendors_ = vendors;
    input_off_ = off;
    source_device_type_ = source;
    return notes;
  }
  const OrderedIntFields video = lenient_integers(*formats, video_fields(), &notes, "视频格式");
  const int* codecs = video.find("codecs");
  if (codecs == nullptr) notes.push_back("手机的视频格式没写编码，按 H.264 收");
  if (codecs != nullptr && *codecs != 1) {
    throw common::MalformedMessage("手机选了 H.264 以外的视频编码（codecs " + std::to_string(*codecs) +
                                   "），车机解不了");
  }
  const int* width_value = video.find("width");
  const int* height_value = video.find("height");
  std::optional<int> width = (width_value != nullptr && *width_value > 0) ? std::optional<int>(*width_value)
                                                                         : std::nullopt;
  std::optional<int> height = (height_value != nullptr && *height_value > 0) ? std::optional<int>(*height_value)
                                                                            : std::nullopt;
  if (!width.has_value() || !height.has_value()) {
    notes.push_back("手机的视频格式没写有效的尺寸，按声明的 " + std::to_string(config_->video_width()) + "x" +
                    std::to_string(config_->video_height()) + " 收");
    width = config_->video_width();
    height = config_->video_height();
  }
  const int* fps_value = video.find("fps");
  std::optional<int> fps = (fps_value != nullptr && *fps_value > 0) ? std::optional<int>(*fps_value)
                                                                   : std::nullopt;
  if (!fps.has_value()) {
    notes.push_back("手机的视频格式没写有效的帧率，按声明的 " + std::to_string(config_->fps()) + " 收");
    fps = config_->fps();
  }
  if (*width > config_->video_width() || *height > config_->video_height() || *fps > config_->fps()) {
    notes.push_back("手机选的 " + std::to_string(*width) + "x" + std::to_string(*height) + "@" +
                    std::to_string(*fps) + " 超出声明的 " + std::to_string(config_->video_width()) + "x" +
                    std::to_string(config_->video_height()) + "@" + std::to_string(config_->fps()) +
                    "，照手机选的收");
  }
  selection_ = VideoSelection{*width, *height, *fps};
  input_events_ = events;
  input_vendors_ = vendors;
  input_off_ = off;
  source_device_type_ = source;
  return notes;
}

std::string Capabilities::select_declared() {
  selection_ = VideoSelection{config_->video_width(), config_->video_height(), config_->fps()};
  return "SETUP 前手机没有选视频参数，按声明的 " + std::to_string(config_->video_width()) + "x" +
         std::to_string(config_->video_height()) + "@" + std::to_string(config_->fps()) + " 收";
}

MediaSetup Capabilities::media_setup(int video_port, int remote_control_port,
                                     std::vector<std::string>* notes) {
  if (!selection_.has_value()) throw common::MalformedMessage("SETUP 前缺少视频参数选择");
  MediaSetup setup;
  setup.selection = *selection_;
  setup.video_port = video_port;
  setup.remote_control_port = remote_control_port;
  setup.input_events = input_events_;
  setup.input_vendors = input_vendors_;
  setup.source_device_type = source_device_type_;
  if (!advertised_events_.empty() && !input_off_) {
    std::vector<std::string> picked = input_events_;
    const bool mandatory = !required_events_.empty() || !advertised_vendors_.empty();
    bool missing_required = false;
    for (const std::string& required : required_events_) {
      if (!contains(picked, required)) missing_required = true;
    }
    bool extra = false;
    for (const std::string& item : picked) {
      if (!contains(advertised_events_, item)) extra = true;
    }
    if (missing_required || extra) {
      notes->push_back("手机选的输入事件不完整，这次不能触控");
      setup.input_events.clear();
      setup.input_vendors.clear();
    } else if (remote_control_port < 1 || remote_control_port > 65535) {
      if (mandatory) notes->push_back("手机没有给回控端口，这次不能触控");
      setup.input_events.clear();
      setup.input_vendors.clear();
    }
  }
  if (input_off_) {
    setup.input_events.clear();
    setup.input_vendors.clear();
  }
  return setup;
}

TransportPorts parse_transport(const std::string& value) {
  const std::vector<std::string> parts = split(value, ';');
  if (parts.empty() || (parts[0] != "RTP/AVP/UDP" && parts[0] != "RTP/AVP/TCP")) {
    throw common::MalformedMessage("SETUP 应答的 Transport 前缀不符");
  }
  std::map<std::string, int> values;
  for (std::size_t i = 1; i < parts.size(); ++i) {
    const std::string& part = parts[i];
    if (part == "unicast") continue;
    const std::size_t eq = part.find('=');
    const std::string name = eq != std::string::npos ? part.substr(0, eq) : part;
    if (eq == std::string::npos || !in_list(transport_fields(), name) || values.count(name) != 0) {
      throw common::MalformedMessage("SETUP 应答的 Transport 含未知或重复字段");
    }
    const std::string text = part.substr(eq + 1);
    if (text == "-1" && (name == "rtcp_port" || name == "remotectl_port")) {
      values[name] = -1;
      continue;
    }
    const long long number = RtspParser::decimal(text, 5);
    if (number < 0 || number > 65535) {
      throw common::MalformedMessage("SETUP 应答的 Transport 端口不是有效整数");
    }
    values[name] = static_cast<int>(number);
  }
  const int server = values.count("server_port") != 0 ? values["server_port"] : 0;
  if (server < 1 || server > 65535) throw common::MalformedMessage("SETUP 应答缺少有效的视频端口");
  const int remote = values.count("remotectl_port") != 0 ? values["remotectl_port"] : -1;
  if (remote != -1 && (remote < 1 || remote > 65535)) {
    throw common::MalformedMessage("SETUP 应答的回控端口必须是 -1 或有效端口");
  }
  return TransportPorts{server, remote};
}

} // namespace hicar7::hisight
