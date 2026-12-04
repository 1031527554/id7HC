// SPDX-License-Identifier: GPL-3.0-only
#include "hisight/hisight_receiver.h"

#include <algorithm>
#include <set>

#include "common/error.h"

namespace hicar7::hisight {
namespace {

constexpr const char* kAes128Ctr = "aes128ctr";
// 能力选择原文的说明最多这么多字符（手机的选择一般几百字节）。
constexpr std::size_t kSelectionNoteMaxChars = 1200;

std::string to_lower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return text;
}

std::string unquote(const std::string& value) {
  if (value.size() >= 2 && (value[0] == '"' || value[0] == '\'') && value.back() == value[0]) {
    return value.substr(1, value.size() - 2);
  }
  return value;
}

int count_crlf(const std::string& text) {
  int count = 0;
  std::size_t at = text.find("\r\n");
  while (at != std::string::npos) {
    ++count;
    at = text.find("\r\n", at + 2);
  }
  return count;
}

std::vector<std::string> split_text(const std::string& text, char separator) {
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

// Kotlin 的 split(',', ' ')：按任一分隔符切，空片段保留（调用方再 trim）。
std::vector<std::string> split_commas_and_spaces(const std::string& text) {
  std::vector<std::string> parts;
  std::string current;
  for (char c : text) {
    if (c == ',' || c == ' ') {
      parts.push_back(current);
      current.clear();
    } else {
      current.push_back(c);
    }
  }
  parts.push_back(current);
  return parts;
}

std::string join_semicolon(const std::vector<std::string>& items) {
  std::string out;
  for (std::size_t i = 0; i < items.size(); ++i) {
    if (i > 0) out += "；";
    out += items[i];
  }
  return out;
}

bool contains(const std::vector<std::string>& list, const std::string& value) {
  return std::find(list.begin(), list.end(), value) != list.end();
}

} // namespace

const char* HiSightReceiver::reason_text(int reason) {
  switch (reason) {
    case 0:
      return "本机结束";
    case 1:
      return "手机要求结束";
    case 2:
      return "手机关闭了投屏控制连接";
    case 3:
      return "视频连接结束";
    case 4:
      return "回控连接被关闭";
    default:
      return "投屏连接结束";
  }
}

HiSightReceiver::HiSightReceiver(common::Bytes session_key, const HiSightConfig& config,
                                 common::RandomSource& random, session::VideoSink& video_sink,
                                 int utc_offset_minutes)
    : key_(std::move(session_key)),
      config_(&config),
      random_(&random),
      video_sink_(&video_sink),
      utc_offset_minutes_(utc_offset_minutes),
      control_cipher_(key_),
      capabilities_(config),
      video_(key_, [this](const AccessUnit& unit) { on_access_unit(unit); }) {
  if (key_.size() != common::AesCtr::KEY_BYTES) {
    throw common::RangeError("sessionKey 必须是 16 字节");
  }
}

session::HiSightOutputs HiSightReceiver::start() {
  std::lock_guard<std::mutex> guard(control_mutex_);
  if (started_) throw common::StateError("start() 只能调用一次");
  started_ = true;
  if (ended_) return {};
  last_cseq_ = 1;
  pending_[1] = Pending::kAnnounce;
  session::HiSightOutputs out;
  out.push_back(send_control(RtspTemplates::announce()));
  return out;
}

session::HiSightOutputs HiSightReceiver::feed_control(const std::uint8_t* data, std::size_t offset,
                                                      std::size_t length,
                                                      std::int64_t wall_clock_millis) {
  if (data == nullptr && length > 0) throw common::RangeError("范围非法");
  std::lock_guard<std::mutex> guard(control_mutex_);
  if (!started_) throw common::StateError("先调用 start()");
  if (ended_ || failed_) return {};
  session::HiSightOutputs out;
  try {
    decoder_.append(data, offset + length, offset, length);
    while (!ended_) {
      const std::optional<common::Bytes> payload = decoder_.next();
      if (!payload.has_value()) break;
      const common::Bytes plain = crypto_ready_ ? control_cipher_.open(*payload) : *payload;
      handle(RtspParser::parse(plain), &out, wall_clock_millis);
    }
  } catch (...) {
    failed_ = true;
    for (auto& item : out) carry_over_.push_back(std::move(item));
    throw;
  }
  return out;
}

session::HiSightOutputs HiSightReceiver::on_control_closed() {
  std::lock_guard<std::mutex> guard(control_mutex_);
  if (ended_) return {};
  if (decoder_.has_partial() && !failed_) {
    failed_ = true;
    throw common::MalformedMessage("控制连接关闭时仍有未收完的帧");
  }
  control_eof_ = true;
  session::HiSightOutputs out = take_carry_over();
  terminate(2, &out, false, true);
  return out;
}

session::HiSightOutputs HiSightReceiver::on_video_connected() {
  std::lock_guard<std::mutex> guard(control_mutex_);
  if (ended_ || failed_) return {};
  if (!setup_.has_value()) throw common::StateError("还没有收到 SETUP 应答");
  if (video_connected_) throw common::StateError("重复通知视频已连接");
  video_connected_ = true;
  return maybe_play();
}

session::HiSightOutputs HiSightReceiver::on_remote_control_connected() {
  std::lock_guard<std::mutex> guard(control_mutex_);
  if (ended_ || failed_) return {};
  if (!setup_.has_value()) throw common::StateError("还没有收到 SETUP 应答");
  if (setup_->remote_control_port == NO_PORT) throw common::StateError("手机没有给回控端口");
  if (remote_connected_) throw common::StateError("重复通知回控已连接");
  remote_connected_ = true;
  {
    std::lock_guard<std::mutex> input_guard(input_mutex_);
    remote_open_ = true;
  }
  return maybe_play();
}

void HiSightReceiver::feed_video(const std::uint8_t* data, std::size_t offset, std::size_t length) {
  if (data == nullptr && length > 0) throw common::RangeError("范围非法");
  if (ended_) return;
  std::lock_guard<std::mutex> guard(video_mutex_);
  video_.feed(data, offset + length, offset, length);
}

session::HiSightOutputs HiSightReceiver::on_video_closed() {
  if (ended_) return {};
  {
    std::lock_guard<std::mutex> guard(video_mutex_);
    video_.finish();
  }
  std::lock_guard<std::mutex> guard(control_mutex_);
  if (ended_) return {};
  session::HiSightOutputs out = take_carry_over();
  terminate(3, &out, true, true);
  return out;
}

void HiSightReceiver::feed_remote_control(const std::uint8_t* data, std::size_t /*offset*/,
                                          std::size_t length) {
  if (data == nullptr && length > 0) throw common::RangeError("范围非法");
  if (length == 0 || ended_) return;
  throw common::MalformedMessage("回控连接收到未定义的入站数据（" + std::to_string(length) + " 字节）");
}

session::HiSightOutputs HiSightReceiver::on_remote_control_closed() {
  std::lock_guard<std::mutex> guard(control_mutex_);
  if (ended_) return {};
  {
    std::lock_guard<std::mutex> input_guard(input_mutex_);
    if (encoder_.has_value()) encoder_->clear();
    remote_open_ = false;
  }
  session::HiSightOutputs out = take_carry_over();
  terminate(4, &out, true, false);
  return out;
}

session::HiSightOutputs HiSightReceiver::send_input(const Input& input) {
  if (!(config_->touch_input() || config_->key_input() || config_->media_key_input() ||
        config_->text_input())) {
    throw common::StateError("配置没有启用任何输入");
  }
  std::lock_guard<std::mutex> guard(input_mutex_);
  if (!encoder_.has_value() || !remote_open_ || ended_) return {};
  session::HiSightOutputs out;
  out.push_back(session::HiSightSend{session::HiSightChannel::REMOTE_CONTROL, encoder_->encode(input)});
  return out;
}

session::HiSightOutputs HiSightReceiver::release_inputs() {
  std::lock_guard<std::mutex> guard(input_mutex_);
  if (!encoder_.has_value() || !remote_open_ || ended_) return {};
  session::HiSightOutputs out;
  for (common::Bytes& packet : encoder_->release()) {
    out.push_back(session::HiSightSend{session::HiSightChannel::REMOTE_CONTROL, std::move(packet)});
  }
  return out;
}

session::HiSightOutputs HiSightReceiver::shutdown() {
  std::lock_guard<std::mutex> guard(control_mutex_);
  session::HiSightOutputs out = take_carry_over();
  terminate(0, &out, true, true);
  return out;
}

void HiSightReceiver::handle(const RtspMessage& message, session::HiSightOutputs* out,
                             std::int64_t wall_clock_millis) {
  if (message.is_response()) {
    handle_response(message, out);
    return;
  }
  const std::string method = RtspParser::request_method(message.first_line());
  if (method == "ANNOUNCE") {
    handle_announce(message, out, wall_clock_millis);
  } else if (method == "OPTIONS") {
    handle_options(message, out, wall_clock_millis);
  } else if (method == "GET_PARAMETER") {
    handle_get_parameter(message, out);
  } else if (method == "SET_PARAMETER") {
    handle_set_parameter(message, out, wall_clock_millis);
  } else {
    // PAUSE、手机直接发的 TEARDOWN 等请求不在已知的交互里，不猜应答。
    throw common::MalformedMessage("收到未实现的控制请求");
  }
}

void HiSightReceiver::handle_response(const RtspMessage& message, session::HiSightOutputs* out) {
  if (message.first_line() != "RTSP/1.0 200 OK" || !message.body().empty()) {
    throw common::MalformedMessage("手机应答不是空正文的 200");
  }
  const auto it = pending_.find(message.cseq());
  if (it == pending_.end()) {
    throw common::MalformedMessage("手机应答的 CSeq 对不上待应答的请求");
  }
  const Pending kind = it->second;
  pending_.erase(it);
  if (kind == Pending::kSetup) {
    handle_setup_response(message, out);
  } else if (kind == Pending::kPlay) {
    out->push_back(session::HiSightPlayAccepted{});
  }
}

void HiSightReceiver::handle_announce(const RtspMessage& message, session::HiSightOutputs* out,
                                      std::int64_t wall_clock_millis) {
  if (crypto_ready_) throw common::MalformedMessage("ANNOUNCE 重复");
  for (std::uint8_t byte : message.body()) {
    if (byte >= 0x80) {
      throw common::MalformedMessage("加密选择正文含非 ASCII 字节（" + std::to_string(message.body().size()) +
                                     " 字节）");
    }
  }
  const std::string text(message.body().begin(), message.body().end());
  std::vector<std::string> lines;
  for (const std::string& raw : split_text(text, '\n')) {
    std::string line = raw;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    line = ParameterText::trim_space_tab(line);
    if (!line.empty()) lines.push_back(line);
  }
  // 加密选择一般是正文里 `encrypt_description: …` 这一行；没有这一行时退到头部同名字段，再退到整段正文。
  std::string chosen;
  bool found_line = false;
  for (const std::string& line : lines) {
    const std::size_t colon = line.find(':');
    const std::string name = to_lower(ParameterText::trim_space_tab(colon == std::string::npos
                                                                       ? std::string()
                                                                       : line.substr(0, colon)));
    if (name == "encrypt_description") {
      chosen = colon == std::string::npos ? std::string() : line.substr(colon + 1);
      found_line = true;
      break;
    }
  }
  if (!found_line) {
    const std::string* header = message.header("encrypt_description");
    if (header != nullptr) {
      chosen = *header;
    } else {
      for (std::size_t i = 0; i < lines.size(); ++i) {
        if (i > 0) chosen += ";";
        chosen += lines[i];
      }
    }
  }
  OrderedFields fields;
  for (const std::string& item : split_text(chosen, ';')) {
    const std::size_t eq = item.find('=');
    if (eq == std::string::npos) continue;
    const std::string name = to_lower(ParameterText::trim_space_tab(item.substr(0, eq)));
    if (!fields.contains(name)) {
      fields.put(name, unquote(ParameterText::trim_space_tab(item.substr(eq + 1))));
    }
  }
  std::vector<std::string> ciphers;
  {
    const std::string* list = fields.find("encrypt_list");
    for (const std::string& item : split_commas_and_spaces(list == nullptr ? std::string() : *list)) {
      ciphers.push_back(to_lower(ParameterText::trim_space_tab(item)));
    }
  }
  if (!contains(ciphers, kAes128Ctr)) {
    throw common::MalformedMessage("加密选择里没有 aes128ctr：" +
                                   RtspTemplates::visible(text));
  }
  const std::string* version = fields.find("version");
  if (version != nullptr && *version != "1" && *version != "1.0") {
    throw common::MalformedMessage("只支持 version 1 的加密选择：" + RtspTemplates::visible(text));
  }
  const std::vector<std::string> names = fields.names();
  const bool standard = lines.size() == 1 && text.size() >= 2 &&
                        text.compare(text.size() - 2, 2, "\r\n") == 0 && count_crlf(text) == 1 &&
                        message.is_text_parameters() && names.size() == 2 &&
                        contains(names, "encrypt_list") && contains(names, "version") &&
                        ciphers.size() == 1 && ciphers[0] == kAes128Ctr && version != nullptr &&
                        *version == "1";
  if (!standard) {
    out->push_back(session::HiSightNote{
        "手机的加密选择不是标准的一行格式，已按宽松规则接受：" + RtspTemplates::visible(text)});
  }
  out->push_back(send_control(RtspTemplates::ok(message.cseq(), date(wall_clock_millis))));
  crypto_ready_ = true;
}

void HiSightReceiver::handle_options(const RtspMessage& message, session::HiSightOutputs* out,
                                     std::int64_t wall_clock_millis) {
  const std::string now = date(wall_clock_millis);
  if (!crypto_ready_ || !message.body().empty() || options_received_) {
    // 早于加密、带正文或重复的 OPTIONS 也照常回 200；本端的 OPTIONS 只发一次。
    out->push_back(session::HiSightNote{"手机的 OPTIONS 早于加密协商、带正文或重复，照常回 200"});
    out->push_back(send_control(RtspTemplates::ok(message.cseq(), now, true)));
    if (options_received_ || !crypto_ready_) return;
  } else {
    out->push_back(send_control(RtspTemplates::ok(message.cseq(), now, true)));
  }
  const int cseq = next_cseq();
  out->push_back(send_control(RtspTemplates::options(cseq, now)));
  pending_[cseq] = Pending::kOptions;
  options_received_ = true;
}

void HiSightReceiver::handle_get_parameter(const RtspMessage& message, session::HiSightOutputs* out) {
  require_negotiation_ready(message, out);
  const std::string body = capabilities_.response_body(message.body());
  out->push_back(send_control(RtspTemplates::get_parameter_ok(message.cseq(), body)));
}

void HiSightReceiver::handle_set_parameter(const RtspMessage& message, session::HiSightOutputs* out,
                                           std::int64_t wall_clock_millis) {
  std::vector<std::string> unknown;
  const OrderedFields fields = ParameterText::parameters(message.body(), &unknown);
  if (!unknown.empty()) {
    out->push_back(session::HiSightNote{"手机的设置消息里有不认识的参数，跳过：" +
                                        RtspTemplates::visible(join_semicolon(unknown))});
  }
  const std::string* trigger = fields.find(ParameterText::trigger());
  if (trigger != nullptr && *trigger == "TEARDOWN") {
    if (!crypto_ready_) throw common::MalformedMessage("结束触发早于加密协商");
    if (!message.is_text_parameters() || fields.size() != 1) {
      out->push_back(session::HiSightNote{"手机的结束触发不是单独的 text/parameters 正文，照常结束"});
    }
    out->push_back(send_control(RtspTemplates::ok(message.cseq(), date(wall_clock_millis))));
    terminate(1, out, true, true);
    return;
  }
  require_negotiation_ready(message, out);
  if (trigger == nullptr) {
    const bool setup_pending =
        setup_.has_value() ||
        std::any_of(pending_.begin(), pending_.end(),
                    [](const std::pair<const int, Pending>& item) { return item.second == Pending::kSetup; });
    const std::string body_text(message.body().begin(), message.body().end());
    if (setup_pending) {
      out->push_back(session::HiSightNote{
          "投屏开始后手机又发来能力选择，不重新协商、照常回 200：" +
          RtspTemplates::visible(body_text, kSelectionNoteMaxChars)});
      out->push_back(send_control(RtspTemplates::ok(message.cseq(), date(wall_clock_millis))));
      return;
    }
    if (fields.empty()) {
      out->push_back(session::HiSightNote{"手机的设置消息里没有认得出的能力参数，照常回 200"});
      out->push_back(send_control(RtspTemplates::ok(message.cseq(), date(wall_clock_millis))));
      return;
    }
    // 能力选择的原文写进诊断日志：各家手机选法不一样，出错时要靠它对症。
    out->push_back(session::HiSightNote{"手机的能力选择：" +
                                        RtspTemplates::visible(body_text, kSelectionNoteMaxChars)});
    for (const std::string& note : capabilities_.select(fields)) {
      out->push_back(session::HiSightNote{note});
    }
    out->push_back(send_control(RtspTemplates::ok(message.cseq(), date(wall_clock_millis))));
    return;
  }
  if (*trigger != "SETUP") {
    const std::string detail =
        unknown.empty() ? std::string() : "（" + RtspTemplates::visible(join_semicolon(unknown)) + "）";
    out->push_back(session::HiSightNote{"手机发来触发命令 " + RtspTemplates::visible(*trigger) + detail +
                                        "，照常回 200，车机这边不处理"});
    out->push_back(send_control(RtspTemplates::ok(message.cseq(), date(wall_clock_millis))));
    return;
  }
  const bool setup_pending =
      setup_.has_value() ||
      std::any_of(pending_.begin(), pending_.end(),
                  [](const std::pair<const int, Pending>& item) { return item.second == Pending::kSetup; });
  if (setup_pending) throw common::MalformedMessage("重复的 SETUP 触发");
  if (!capabilities_.selection().has_value()) {
    out->push_back(session::HiSightNote{capabilities_.select_declared()});
  }
  out->push_back(send_control(RtspTemplates::ok(message.cseq(), date(wall_clock_millis))));
  const int cseq = next_cseq();
  out->push_back(send_control(RtspTemplates::setup(cseq)));
  pending_[cseq] = Pending::kSetup;
}

void HiSightReceiver::handle_setup_response(const RtspMessage& message, session::HiSightOutputs* out) {
  const std::string* transport = message.header("transport");
  const TransportPorts ports = parse_transport(transport == nullptr ? std::string() : *transport);
  std::vector<std::string> setup_notes;
  const MediaSetup media =
      capabilities_.media_setup(ports.server_port, ports.remote_control_port, &setup_notes);
  for (const std::string& note : setup_notes) out->push_back(session::HiSightNote{note});
  setup_ = media;
  if (!media.input_events.empty() || !media.input_vendors.empty()) {
    std::lock_guard<std::mutex> input_guard(input_mutex_);
    std::set<std::string> events(media.input_events.begin(), media.input_events.end());
    std::set<std::string> vendors(media.input_vendors.begin(), media.input_vendors.end());
    // UibcEncoder 只借用指针：源设备类型必须存在接收器里，不能指向局部变量。
    source_device_type_storage_ = media.source_device_type;
    encoder_.emplace(key_, *random_, std::move(events), std::move(vendors),
                     source_device_type_storage_.has_value() ? &*source_device_type_storage_ : nullptr);
  }
  session::HiSightStreamNegotiated negotiated;
  negotiated.width = media.selection.width;
  negotiated.height = media.selection.height;
  negotiated.fps = media.selection.fps;
  negotiated.touch_input = contains(media.input_events, Capabilities::touch_events()[0]) &&
                           contains(media.input_events, Capabilities::touch_events()[1]) &&
                           contains(media.input_events, Capabilities::touch_events()[2]);
  negotiated.key_input = contains(media.input_events, Capabilities::key_events()[0]) &&
                         contains(media.input_events, Capabilities::key_events()[1]);
  negotiated.text_input = contains(media.input_vendors, Capabilities::text_vendor());
  out->push_back(negotiated);
  session::HiSightConnect video_connect;
  video_connect.channel = session::HiSightChannel::VIDEO;
  video_connect.port = media.video_port;
  out->push_back(video_connect);
  if (media.remote_control_port != NO_PORT) {
    session::HiSightConnect remote_connect;
    remote_connect.channel = session::HiSightChannel::REMOTE_CONTROL;
    remote_connect.port = media.remote_control_port;
    out->push_back(remote_connect);
  }
}

session::HiSightOutputs HiSightReceiver::maybe_play() {
  if (!setup_.has_value()) return {};
  const bool remote_ready = setup_->remote_control_port == NO_PORT || remote_connected_;
  if (!video_connected_ || !remote_ready || play_requested_ || control_eof_) return {};
  play_requested_ = true;
  const int cseq = next_cseq();
  pending_[cseq] = Pending::kPlay;
  session::HiSightOutputs out;
  out.push_back(send_control(RtspTemplates::play(cseq)));
  return out;
}

void HiSightReceiver::terminate(int reason, session::HiSightOutputs* out, bool send_teardown,
                                bool release_inputs) {
  if (ended_) return;
  ended_ = true;
  {
    std::lock_guard<std::mutex> input_guard(input_mutex_);
    if (encoder_.has_value()) {
      if (release_inputs && remote_open_) {
        for (common::Bytes& packet : encoder_->release()) {
          out->push_back(session::HiSightSend{session::HiSightChannel::REMOTE_CONTROL, std::move(packet)});
        }
      }
      encoder_->clear();
    }
    remote_open_ = false;
  }
  if (send_teardown && crypto_ready_ && !control_eof_) {
    out->push_back(send_control(RtspTemplates::teardown(next_cseq())));
  }
  out->push_back(session::HiSightCloseAll{});
  session::HiSightEnded ended;
  ended.reason = reason_text(reason);
  out->push_back(ended);
}

void HiSightReceiver::require_negotiation_ready(const RtspMessage& message, session::HiSightOutputs* out) {
  if (!crypto_ready_) throw common::MalformedMessage("能力请求早于加密协商");
  if (!options_received_ && !options_skip_noted_) {
    options_skip_noted_ = true;
    out->push_back(session::HiSightNote{"手机没发 OPTIONS，加密选择之后直接发了 " +
                                        RtspParser::request_method(message.first_line()) + "，照常应答"});
  }
  if (!message.body().empty() && !message.is_text_parameters() && !content_type_noted_) {
    content_type_noted_ = true;
    out->push_back(session::HiSightNote{"手机的能力消息正文类型不是 text/parameters，照常按参数读"});
  }
}

session::HiSightOutput HiSightReceiver::send_control(const std::string& text) {
  const common::Bytes plain(text.begin(), text.end());
  const common::Bytes payload = crypto_ready_ ? control_cipher_.seal(*random_, plain) : plain;
  session::HiSightSend send;
  send.channel = session::HiSightChannel::CONTROL;
  send.bytes = ControlFraming::encode(payload);
  return send;
}

std::string HiSightReceiver::date(std::int64_t wall_clock_millis) const {
  return RtspTemplates::date(wall_clock_millis, utc_offset_minutes_);
}

session::HiSightOutputs HiSightReceiver::take_carry_over() {
  session::HiSightOutputs out;
  out.swap(carry_over_);
  return out;
}

void HiSightReceiver::on_access_unit(const AccessUnit& unit) {
  // 交出去的视图只在回调期间有效（与上游一致）：这里不拷贝，让上屏侧自己决定要不要留。
  session::AccessUnit view;
  view.data = unit.data + unit.offset;
  view.size = unit.length;
  const std::vector<int> nal = unit.nal_types();
  view.keyframe = std::find(nal.begin(), nal.end(), 5) != nal.end();
  if (unit.gap_before) view.gap_before = unit.gap_before->to_string();
  video_sink_->on_access_unit(view);
}

session::HiSightOutputs HiSightReceiver::send_input(const session::HiSightInput& input) {
  // 还没到能回控的阶段：静默丢掉（界面可能比协商快一步）
  if (!setup_.has_value() || !remote_connected_ || ended_ || failed_) return {};
  const int width = setup_->selection.width;
  const int height = setup_->selection.height;
  if (width <= 0 || height <= 0) return {};

  if (input.kind == session::HiSightInput::Kind::KEY) {
    Key key;
    key.action = input.phase == session::HiSightInput::Phase::UP ? Key::Action::UP : Key::Action::DOWN;
    key.key_code = input.key_code;
    return send_input(Input{key});
  }

  const auto scale = [](double value, int size) {
    if (value < 0.0) value = 0.0;
    if (value > 1.0) value = 1.0;
    int pixel = static_cast<int>(value * static_cast<double>(size));
    if (pixel >= size) pixel = size - 1;
    return pixel;
  };

  Touch touch;
  // CANCEL 正常在服务侧就被丢掉；真到了这里按"抬起"处理（手指没了 = 松开），比当成按下安全
  if (input.phase == session::HiSightInput::Phase::UP || input.phase == session::HiSightInput::Phase::CANCEL) {
    touch.action = Touch::Action::UP;
  } else if (input.phase == session::HiSightInput::Phase::MOVE) {
    touch.action = Touch::Action::MOVE;
  } else {
    touch.action = Touch::Action::DOWN;
  }
  Point point;
  point.id = input.id;
  point.x = scale(input.x, width);
  point.y = scale(input.y, height);
  touch.points.push_back(point);
  touch.width = width;
  touch.height = height;
  return send_input(Input{touch});
}

} // namespace hicar7::hisight
