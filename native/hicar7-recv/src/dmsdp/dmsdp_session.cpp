// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/dmsdp/DmsdpSession.kt（最小可测切片，范围见 dmsdp_session.h）。
#include "dmsdp/dmsdp_session.h"

#include <cstdlib>
#include <string>

#include "common/error.h"

namespace hicar7::dmsdp {
namespace {

// DmsdpSession.kt:647-671 的常量
constexpr const char* kCryptoVersion = "1";
constexpr const char* kCryptoAbility = "222";
constexpr const char* kCryptoAlg = "aes128-ctr";
constexpr const char* kStatusOk = "DMSDP/1.0 200 OK";
constexpr const char* kCSeq = "CSeq";
constexpr const char* kOptions = "OPTIONS";
constexpr const char* kSetParameter = "SET_PARAMETER";
constexpr const char* kGetParameter = "GET_PARAMETER";
constexpr const char* kTimeServerPort = "TimeServerPort";
constexpr const char* kTimeUsHigh = "TimeUsHigh";
constexpr const char* kTimeUsLow = "TimeUsLow";

// 1～5 位 ASCII 数字、值在 1～65535 之间的端口（DmsdpSession.kt:667-671）。
bool parse_port(const std::optional<std::string>& text, int& out) {
  if (!text.has_value()) return false;
  const std::string& value = *text;
  if (value.empty() || value.size() > 5) return false;
  if (!is_ascii_decimal(value)) return false;
  const long parsed = std::strtol(value.c_str(), nullptr, 10);
  if (parsed < 1 || parsed > 0xFFFF) return false;
  out = static_cast<int>(parsed);
  return true;
}

bool is_positive_decimal(const std::string& text) {
  if (!is_ascii_decimal(text)) return false;
  for (char c : text) {
    if (c != '0') return true; // 至少有一个非 0 数字（对应上游 cseq.any { it != '0' }）
  }
  return false;
}

} // namespace

namespace {
/** 音频数据会话的配置：服务号固定，编码跟配置里的扬声器声明（默认 AAC）。 */
audio::AudioSessionConfig make_audio_config(const DmsdpConfig& config) {
  audio::AudioSessionConfig audio;
  audio.service_id = SPEAKER_SERVICE_ID;
  if (config.speaker().has_value()) {
    audio.codec = config.speaker()->codec() == AudioCodec::AAC ? audio::AudioCodec::AAC
                                                               : audio::AudioCodec::PCM;
  }
  return audio;
}
} // namespace

DmsdpSession::DmsdpSession(DmsdpConfig config, common::Bytes session_key,
                           common::RandomSource& random)
    : config_(std::move(config)), devices_(config_), cipher_(session_key), random_(random),
      audio_(make_audio_config(config_)),
      /* 麦克风声明用 16k 单声道（手机按"率×声道×位深 ≤ 520000"会落到 PCM ✓）；时间戳尽量对齐手机时钟 ✓ */
      mic_(audio::MicProfile::pcm_16k_mono(), cipher_, random_,
           [this] { return next_cseq_++; },
           [this](long now) -> std::optional<long long> {
             if (!phone_time_us_.has_value()) return std::nullopt;
             return *phone_time_us_ + (static_cast<long long>(now) - phone_time_at_millis_) * 1000;
           }) {}

void DmsdpSession::check_range(std::size_t size, std::size_t offset, std::size_t length) const {
  if (offset > size || length > size - offset) {
    throw common::RangeError("范围非法: offset=" + std::to_string(offset) +
                             " length=" + std::to_string(length) +
                             " size=" + std::to_string(size));
  }
}

void DmsdpSession::check_usable() const {
  if (failed_) throw common::StateError("会话已因协议错误作废");
  if (closed_) throw common::StateError("会话已关闭");
}

void DmsdpSession::mark_failed() {
  failed_ = true;
  tcp_keep_alive_.reset();
  udp_keep_alive_.reset();
}

// ─────────────────────────────── 对外入口

DmsdpOutputs DmsdpSession::feed(DmsdpChannel channel, const std::uint8_t* data, std::size_t size,
                               std::size_t offset, std::size_t length, std::int64_t now_millis) {
  check_range(size, offset, length);
  check_usable();
  last_now_millis_ = now_millis;
  DmsdpOutputs out;
  switch (channel) {
    case DmsdpChannel::SESSION:
      try {
        feed_session(data, size, offset, length, out);
      } catch (...) {
        mark_failed();
        throw;
      }
      break;
    case DmsdpChannel::CONTROL:
      if (control_state_ != ControlState::PLAINTEXT && control_state_ != ControlState::ENCRYPTED) {
        throw common::StateError("控制连接不在可收数据的状态");
      }
      try {
        feed_control(data, size, offset, length, now_millis, out);
      } catch (...) {
        mark_failed();
        throw;
      }
      break;
    default:
      throw common::StateError(std::string("本切片尚未实现该通道：") + channel_label(channel));
  }
  return out;
}

DmsdpOutputs DmsdpSession::control_listener_ready(int port) {
  if (port < 1 || port > 0xFFFF) {
    throw common::RangeError("端口超出范围: " + std::to_string(port));
  }
  check_usable();
  if (control_port_ != 0 && control_port_ != port) {
    throw common::StateError("控制监听端口不能更换");
  }
  control_port_ = port;
  DmsdpOutputs out;
  for (int i = 0; i < pending_negotiations_; ++i) {
    out.push_back(SendAction{DmsdpChannel::SESSION, SessionFrames::negotiation_reply(port)});
  }
  pending_negotiations_ = 0;
  return out;
}

DmsdpOutputs DmsdpSession::on_connected(DmsdpChannel channel, std::int64_t now_millis) {
  check_usable();
  last_now_millis_ = now_millis;
  DmsdpOutputs out;
  switch (channel) {
    case DmsdpChannel::SESSION:
      break;
    case DmsdpChannel::CONTROL:
      if (control_state_ != ControlState::NOT_CONNECTED) {
        throw common::StateError("控制连接只能建立一次");
      }
      control_state_ = ControlState::PLAINTEXT;
      send_request(kOptions, options_headers(), out);
      break;
    default:
      throw common::StateError(std::string("本切片尚未实现该通道：") + channel_label(channel));
  }
  return out;
}

DmsdpOutputs DmsdpSession::on_closed(DmsdpChannel channel, std::int64_t now_millis) {
  if (failed_ || closed_) return {};
  last_now_millis_ = now_millis;
  DmsdpOutputs out;
  switch (channel) {
    case DmsdpChannel::SESSION:
      if (session_decoder_.has_partial()) {
        mark_failed();
        throw common::MalformedMessage("业务 20 连接关闭时留下不完整的帧");
      }
      break;
    case DmsdpChannel::CONTROL: {
      const bool partial = control_decoder_.has_partial();
      control_state_ = ControlState::CLOSED;
      tcp_keep_alive_.reset();
      udp_keep_alive_.reset();
      if (partial) {
        mark_failed();
        throw common::MalformedMessage("控制连接关闭时留下不完整的帧");
      }
      break;
    }
    default:
      break; // 未实现的通道没有需要收尾的状态
  }
  return out;
}

DmsdpOutputs DmsdpSession::on_datagram(const std::uint8_t* data, std::size_t size,
                                       std::size_t offset, std::size_t length,
                                       std::int64_t now_millis) {
  check_range(size, offset, length);
  check_usable();
  last_now_millis_ = now_millis;
  if (!udp_keep_alive_.has_value()) return {};
  const common::Bytes plain = UdpKeepAlive::open(cipher_, data, size, offset, length);
  DmsdpOutputs out;
  if (udp_keep_alive_->on_peer_keep_alive(plain)) {
    out.push_back(KeepAlivePeriodChangedEvent{udp_keep_alive_->extended()});
  }
  return out;
}

DmsdpOutputs DmsdpSession::on_tick(std::int64_t now_millis) {
  if (failed_ || closed_) return {};
  last_now_millis_ = now_millis;
  DmsdpOutputs out;
  if (control_state_ != ControlState::ENCRYPTED) return out;

  if (tcp_keep_alive_.has_value()) {
    switch (tcp_keep_alive_->tick(now_millis)) {
      case KeepAliveTick::SEND:
        send_request(kGetParameter, {}, out);
        break;
      case KeepAliveTick::TIMEOUT:
        out.push_back(KeepAliveTimeoutEvent{KeepAliveMode::TCP});
        break;
      case KeepAliveTick::NONE:
        break;
    }
  }
  if (udp_keep_alive_.has_value()) {
    switch (udp_keep_alive_->tick(now_millis)) {
      case KeepAliveTick::SEND:
        for (int i = 0; i < 2; ++i) {
          out.push_back(SendDatagramAction{
              UdpKeepAlive::seal(cipher_, random_, udp_keep_alive_->payload())});
        }
        break;
      case KeepAliveTick::TIMEOUT:
        out.push_back(KeepAliveTimeoutEvent{KeepAliveMode::UDP});
        break;
      case KeepAliveTick::NONE:
        break;
    }
  }
  /* 音频数据会话的定时判据（"应答了却不连"→ 改用 UDP） */
  for (const audio::AudioSessionAction& action : audio_.tick(now_millis)) {
    out.push_back(AudioActionOutput{action});
  }
  return out;
}

DmsdpOutputs DmsdpSession::send_device_data(std::uint32_t module, std::int32_t type,
                                            const common::Bytes& data) {
  check_usable();
  if (control_state_ != ControlState::ENCRYPTED) {
    throw common::StateError("控制连接还没有加密，不能发设备消息");
  }
  DmsdpOutputs out;
  send_record(module, type, data, out);
  return out;
}

DmsdpOutputs DmsdpSession::audio_listener_ready(int port, std::int64_t now_millis) {
  check_usable();
  last_now_millis_ = now_millis;
  DmsdpOutputs out;
  for (const audio::AudioSessionAction& action : audio_.on_listener_ready(port, now_millis)) {
    out.push_back(AudioActionOutput{action});
  }
  return out;
}

DmsdpOutputs DmsdpSession::audio_listener_failed(const std::string& reason) {
  check_usable();
  DmsdpOutputs out;
  for (const audio::AudioSessionAction& action : audio_.on_listener_failed(reason)) {
    out.push_back(AudioActionOutput{action});
  }
  return out;
}

DmsdpOutputs DmsdpSession::audio_connected(std::int64_t now_millis) {
  check_usable();
  last_now_millis_ = now_millis;
  DmsdpOutputs out;
  for (const audio::AudioSessionAction& action : audio_.on_connected(now_millis)) {
    out.push_back(AudioActionOutput{action});
  }
  return out;
}

DmsdpOutputs DmsdpSession::audio_closed(std::int64_t now_millis) {
  if (failed_ || closed_) return {};
  last_now_millis_ = now_millis;
  DmsdpOutputs out;
  for (const audio::AudioSessionAction& action : audio_.on_closed(now_millis)) {
    out.push_back(AudioActionOutput{action});
  }
  return out;
}

void DmsdpSession::audio_feed(const std::uint8_t* data, std::size_t size, std::size_t offset,
                              std::size_t length) {
  audio_.feed(data, size, offset, length);
}

DmsdpOutputs DmsdpSession::close() {
  if (closed_) return {};
  closed_ = true;
  tcp_keep_alive_.reset();
  udp_keep_alive_.reset();
  DmsdpOutputs out;
  for (const audio::AudioSessionAction& action : audio_.finish(last_now_millis_)) {
    out.push_back(AudioActionOutput{action});
  }
  return out;
}

std::optional<std::int64_t> DmsdpSession::next_tick_at_millis() const {
  if (failed_ || closed_) return std::nullopt;
  if (control_state_ != ControlState::ENCRYPTED) return std::nullopt;
  if (tcp_keep_alive_.has_value()) return tcp_keep_alive_->next_at_millis();
  if (udp_keep_alive_.has_value()) return udp_keep_alive_->next_at_millis();
  return std::nullopt;
}

// ─────────────────────────────── 业务 20

void DmsdpSession::feed_session(const std::uint8_t* data, std::size_t size, std::size_t offset,
                                std::size_t length, DmsdpOutputs& out) {
  session_decoder_.append(data, size, offset, length);
  while (true) {
    std::optional<SessionFrame> frame = session_decoder_.next();
    if (!frame.has_value()) return;
    const Bytes& payload = frame->payload;
    if (frame->module != SessionFrames::MODULE_SESSION ||
        payload.size() != static_cast<std::size_t>(SessionFrames::NEGOTIATION_BYTES) ||
        payload[0] != 0) {
      throw common::MalformedMessage("业务 20 首轮协商与已知格式不符（module=" +
                                     std::to_string(frame->module) + "，" +
                                     std::to_string(payload.size()) + " 字节）");
    }
    if (control_port_ != 0) {
      out.push_back(
          SendAction{DmsdpChannel::SESSION, SessionFrames::negotiation_reply(control_port_)});
    } else {
      pending_negotiations_ += 1;
      if (!listener_requested_) {
        listener_requested_ = true;
        out.push_back(OpenControlListenerAction{});
      }
    }
  }
}

// ─────────────────────────────── 控制连接

void DmsdpSession::feed_control(const std::uint8_t* data, std::size_t size, std::size_t offset,
                                std::size_t length, std::int64_t now_millis, DmsdpOutputs& out) {
  control_decoder_.append(data, size, offset, length);
  while (true) {
    std::optional<ControlFrame> frame = control_decoder_.next();
    if (!frame.has_value()) return;
    // 加密状态可能在同一批数据的两帧之间切换，所以逐帧判断。
    if (control_state_ == ControlState::ENCRYPTED) {
      if (!frame->encrypted) throw common::MalformedMessage("加密之后又收到明文控制帧");
      on_encrypted_payload(cipher_.open(frame->payload), now_millis, out);
    } else {
      if (frame->encrypted) throw common::MalformedMessage("加密协商完成前收到密文控制帧");
      on_plain_payload(frame->payload, now_millis, out);
    }
  }
}

void DmsdpSession::on_plain_payload(const Bytes& payload, std::int64_t now_millis,
                                    DmsdpOutputs& out) {
  if (DeviceRecords::is_record(payload)) {
    throw common::MalformedMessage("加密协商完成前收到设备消息");
  }
  const DmsdpMessage message = DmsdpMessage::parse(payload);
  if (message.is_response()) {
    // 手机对 OPTIONS 的应答不代表已选择加密，继续等它的选择请求。
    out.push_back(UnhandledControlMessageEvent{message});
    return;
  }
  if (message.method().has_value() && *message.method() == kSetParameter) {
    on_crypto_selection(message, now_millis, out);
    return;
  }
  throw common::MalformedMessage("加密协商完成前收到不支持的明文请求");
}

void DmsdpSession::on_crypto_selection(const DmsdpMessage& message, std::int64_t now_millis,
                                       DmsdpOutputs& out) {
  if (message.has_duplicate_headers()) {
    throw common::MalformedMessage("加密选择请求有重名头部");
  }
  if (!message.content_length_matches()) {
    throw common::MalformedMessage("加密选择请求的 Content-Length 与正文不符");
  }
  if (message.header("CryptoVer") != std::optional<std::string>(kCryptoVersion) ||
      message.header("CryptoSwitch") != std::optional<std::string>(kCryptoAbility) ||
      message.header("CryptoAlg") != std::optional<std::string>(kCryptoAlg)) {
    throw common::MalformedMessage("手机选择了不支持的加密方式");
  }
  const std::optional<std::string> cseq = message.header(kCSeq);
  if (!cseq.has_value() || !is_ascii_decimal(*cseq)) {
    throw common::MalformedMessage("加密选择请求缺少有效 CSeq");
  }
  const std::optional<std::string> udp_ka = message.header("UdpKA");
  KeepAliveMode mode = KeepAliveMode::TCP;
  if (udp_ka.has_value()) {
    if (*udp_ka == "0") {
      mode = KeepAliveMode::TCP;
    } else if (*udp_ka == "1") {
      mode = KeepAliveMode::UDP;
    } else {
      throw common::MalformedMessage("手机选择了不支持的保活方式");
    }
  }
  int udp_port = 0;
  if (mode == KeepAliveMode::UDP) {
    if (!parse_port(message.header("UdpKAport"), udp_port)) {
      throw common::MalformedMessage("手机选择 UDP 保活但没给有效端口");
    }
  }

  const Bytes response = DmsdpMessage::encode(
      kStatusOk, {{kCSeq, *cseq},
                  {"CryptoVer", kCryptoVersion},
                  {"CryptoSwitch", kCryptoAbility},
                  {"CryptoAlg", kCryptoAlg},
                  {"Platform", std::to_string(config_.platform())}});
  out.push_back(SendAction{DmsdpChannel::CONTROL,
                           ControlFrames::encode(ControlFrames::FLAG_PLAIN, response)});
  control_state_ = ControlState::ENCRYPTED;
  if (mode == KeepAliveMode::UDP) {
    udp_keep_alive_.emplace(now_millis, config_.keep_alive_retry());
    out.push_back(OpenKeepAliveSocketAction{udp_port});
  } else {
    tcp_keep_alive_.emplace(now_millis);
  }
  out.push_back(EncryptionEnabledEvent{mode});
}

void DmsdpSession::on_encrypted_payload(const Bytes& payload, std::int64_t now_millis,
                                        DmsdpOutputs& out) {
  if (DeviceRecords::is_record(payload)) {
    for (const DeviceRecord& record : DeviceRecords::parse_all(payload)) {
      on_device_record(record, out);
    }
    return;
  }
  if (!DmsdpMessage::looks_like_text(payload)) {
    report_unrecognized(payload, out);
    return;
  }
  std::optional<DmsdpMessage> parsed;
  try {
    parsed = DmsdpMessage::parse(payload);
  } catch (const common::MalformedMessage&) {
    // 看着像文字、却拆不开（头部行缺冒号、含非 ASCII 等）：跳过并记下开头，不断开连接。
    report_unrecognized(payload, out);
    return;
  }
  const DmsdpMessage& message = *parsed;
  if (is_keep_alive_request(message)) {
    if (tcp_keep_alive_.has_value()) tcp_keep_alive_->on_peer_request();
    return;
  }
  if (is_time_sync_request(message)) {
    remember_phone_time(message, now_millis);
    send_text(DmsdpMessage::encode(kStatusOk, {{kCSeq, *message.header(kCSeq)}}), out);
    out.push_back(TimeSyncRequestedEvent{*message.header(kTimeServerPort),
                                         *message.header(kTimeUsHigh),
                                         *message.header(kTimeUsLow)});
    return;
  }
  /* 音频数据会话（M6b）：归 AudioSession 的消息交给它，动作原样带出由调用方做 I/O */
  if (audio_.accepts(message)) {
    for (const audio::AudioSessionAction& action : audio_.on_message(message, now_millis)) {
      out.push_back(AudioActionOutput{action});
    }
    return;
  }
  /* 麦克风数据会话：`ServiceID=mic1` 的请求、以及"本机发出的 OPTIONS 的响应"（靠 CSeq 认领 ✓）
     都归它，动作原样透传给调用方（文本/开监听/关连接/帧 ✓）。
     只在**加密**载荷里路由 ✓ —— 麦克风流程必须在加密控制连接上（明文里来的按未处理 ✓）。 */
  if (mic_.accepts(message)) {
    audio::MicActions actions;
    mic_.on_message(message, now_millis, &actions);
    if (!actions.empty()) out.push_back(MicActionOutput{actions});
    return;
  }
  out.push_back(UnhandledControlMessageEvent{message});
}

void DmsdpSession::on_device_record(const DeviceRecord& record, DmsdpOutputs& out) {
  const bool device_data = record.type == DeviceMessageHandler::TYPE_DEVICE_DATA;
  if (device_data && record.module == DeviceMessageHandler::MODULE_DEVICE) {
    // 设备/服务命令（101/102/103/104/105）：应答经 send_record 按同一通道发出。
    devices_.handle(
        record.data,
        [this, &out](const Bytes& reply) {
          send_record(DeviceMessageHandler::MODULE_DEVICE, DeviceMessageHandler::TYPE_DEVICE_DATA,
                      reply, out);
        },
        out);
    return;
  }
  if (device_data && record.module == DeviceMessageHandler::MODULE_DISPLAY) {
    const std::optional<int> port = DeviceMessageHandler::parse_display_port(record.data);
    if (port.has_value()) {
      out.push_back(DisplayPortAnnouncedEvent{*port});
      return;
    }
    // 命令不是 101：原样按未支持交出（body 从命令号之后开始）。
    const DeviceMessageHandler::Decoded command = DeviceMessageHandler::decode_complete(
        record.data.data(), record.data.size(), 0, "显示命令");
    out.push_back(UnsupportedDeviceCommandEvent{
        record.module, command.value,
        Bytes(record.data.begin() + static_cast<std::ptrdiff_t>(command.next), record.data.end())});
    return;
  }
  /* 音频焦点消息（设备消息 module 4，见 PhoneAudioFocus）：交给音频会话解析并带出为
     一个 Focus 动作，由平台落到播放实现（增益/静音）。格式不对只记诊断，不中断会话。 */
  if (record.module == audio::PhoneAudioFocus::MODULE_AUDIO) {
    for (const audio::AudioSessionAction& action : audio_.on_focus_message(record.type, record.data)) {
      out.push_back(AudioActionOutput{action});
    }
    return;
  }
  out.push_back(UnhandledDeviceDataEvent{record.module, record.type, record.data});
}

void DmsdpSession::report_unrecognized(const Bytes& payload, DmsdpOutputs& out) {
  unrecognized_payloads_ += 1;
  if (unrecognized_payloads_ <= UNRECOGNIZED_REPORTED ||
      unrecognized_payloads_ % UNRECOGNIZED_REPORT_EVERY == 0) {
    const std::size_t head_size =
        payload.size() < UnrecognizedControlPayloadEvent::HEAD_BYTES
            ? payload.size()
            : UnrecognizedControlPayloadEvent::HEAD_BYTES;
    out.push_back(UnrecognizedControlPayloadEvent{
        unrecognized_payloads_, payload.size(),
        Bytes(payload.begin(), payload.begin() + static_cast<std::ptrdiff_t>(head_size))});
  }
}

// ─────────────────────────────── 发送与判定

void DmsdpSession::send_request(const std::string& method,
                                const std::vector<DmsdpMessage::Header>& headers,
                                DmsdpOutputs& out) {
  std::vector<DmsdpMessage::Header> all = headers;
  all.emplace_back(kCSeq, std::to_string(next_cseq_));
  const Bytes text =
      DmsdpMessage::encode(method + " * " + std::string(DmsdpMessage::VERSION), all);
  send_text(text, out);
  next_cseq_ += 1;
}

void DmsdpSession::send_text(const Bytes& text, DmsdpOutputs& out) {
  const Bytes frame = control_state_ == ControlState::ENCRYPTED
                          ? ControlFrames::encode(ControlFrames::FLAG_ENCRYPTED,
                                                  cipher_.seal(random_, text))
                          : ControlFrames::encode(ControlFrames::FLAG_PLAIN, text);
  out.push_back(SendAction{DmsdpChannel::CONTROL, frame});
}

void DmsdpSession::send_record(std::uint32_t module, std::int32_t type, const Bytes& data,
                               DmsdpOutputs& out) {
  const Bytes record = DeviceRecords::encode(module, type, data);
  out.push_back(SendAction{DmsdpChannel::CONTROL,
                           ControlFrames::encode(ControlFrames::FLAG_ENCRYPTED,
                                                 cipher_.seal(random_, record))});
}

std::vector<DmsdpMessage::Header> DmsdpSession::options_headers() const {
  return {{"CryptoVer", kCryptoVersion},
          {"CryptoAbility", kCryptoAbility},
          {"CryptoAlg", kCryptoAlg},
          {"UdpKA", config_.advertise_udp_keep_alive() ? "1" : "0"},
          {"KaRetry", std::to_string(config_.keep_alive_retry())},
          {"LowDelay", "1"}};
}

bool DmsdpSession::is_keep_alive_request(const DmsdpMessage& message) const {
  if (message.start_line() != std::string(kGetParameter) + " * " + DmsdpMessage::VERSION) {
    return false;
  }
  const std::optional<std::string> cseq = message.header(kCSeq);
  if (!cseq.has_value()) return false;
  return is_positive_decimal(*cseq) && message.body_size() == 0 &&
         message.content_length_matches() && !message.has_duplicate_headers();
}

bool DmsdpSession::is_time_sync_request(const DmsdpMessage& message) const {
  if (!message.method().has_value() || *message.method() != kSetParameter) return false;
  if (!message.header(kTimeServerPort).has_value() || !message.header(kTimeUsHigh).has_value() ||
      !message.header(kTimeUsLow).has_value()) {
    return false;
  }
  const std::optional<std::string> cseq = message.header(kCSeq);
  if (!cseq.has_value()) return false;
  return is_ascii_decimal(*cseq) && message.content_length_matches() &&
         !message.has_duplicate_headers();
}

void DmsdpSession::remember_phone_time(const DmsdpMessage& message, std::int64_t now_millis) {
  const std::optional<std::string> high = message.header(kTimeUsHigh);
  const std::optional<std::string> low = message.header(kTimeUsLow);
  if (!high.has_value() || !low.has_value()) return;
  char* end = nullptr;
  const long long high_value = std::strtoll(high->c_str(), &end, 10);
  if (end == high->c_str()) return;
  const long long low_value = std::strtoll(low->c_str(), &end, 10);
  if (end == low->c_str()) return;
  if (high_value < 0 || high_value > 0x7FFFFFFFLL) return;
  if (low_value < -2147483648LL || low_value > 0xFFFFFFFFLL) return;
  phone_time_us_ = (high_value << 32) | (low_value & 0xFFFFFFFFLL);
  phone_time_at_millis_ = now_millis;
}

// ── 麦克风数据会话的入口：与音频那套同构（会话自己不做 I/O ✓，动作透传给调用方 ✓）。
// 生产路径：OpenMicListener → 平台开监听 → mic_listener_ready(port)；手机连入 → mic_connected；
// 连接上收到字节 → mic_feed（麦克风连接上不该有数据，状态机会记一笔并忽略 ✓）。
DmsdpOutputs DmsdpSession::mic_listener_ready(int port, std::int64_t now_millis) {
  (void)now_millis;
  DmsdpOutputs out;
  audio::MicActions actions;
  mic_.listener_ready(port, &actions);
  mic_emit(actions, out);
  return out;
}

DmsdpOutputs DmsdpSession::mic_listener_failed(const std::string& reason) {
  DmsdpOutputs out;
  audio::MicActions actions;
  mic_.listener_failed(reason, &actions);
  mic_emit(actions, out);
  return out;
}

DmsdpOutputs DmsdpSession::mic_connected(std::int64_t now_millis) {
  DmsdpOutputs out;
  audio::MicActions actions;
  mic_.on_connected(static_cast<long>(now_millis), &actions);
  mic_emit(actions, out);
  return out;
}

DmsdpOutputs DmsdpSession::mic_closed(std::int64_t now_millis) {
  (void)now_millis;   // 麦克风的结束不需要时间参数（状态机 on_closed 不取时间 ✓）
  DmsdpOutputs out;
  audio::MicActions actions;
  mic_.on_closed(&actions);
  mic_emit(actions, out);
  return out;
}

void DmsdpSession::mic_feed(const std::uint8_t* data, std::size_t size, std::size_t offset,
                            std::size_t length) {
  (void)data;
  (void)size;     // 只上报长度（诊断一行足够 ✓）
  (void)offset;
  audio::MicActions actions;
  mic_.feed(length, &actions);
  // 麦克风连接上收到手机数据只有诊断价值，没有要做的 I/O ✓
}

DmsdpOutputs DmsdpSession::mic_close() {
  DmsdpOutputs out;
  audio::MicActions actions;
  mic_.close(&actions);
  mic_emit(actions, out);
  return out;
}

void DmsdpSession::mic_emit(const audio::MicActions& actions, DmsdpOutputs& out) {
  if (!actions.empty()) out.push_back(MicActionOutput{actions});
}

DmsdpOutputs DmsdpSession::mic_send_audio(std::int64_t now_millis, const std::uint8_t* data,
                                         std::size_t size, std::size_t offset, std::size_t length) {
  (void)now_millis;
  DmsdpOutputs out;
  audio::MicActions actions;
  mic_.send_audio(data, size, offset, length, &actions);
  mic_emit(actions, out);
  return out;                            // 帧必须**带出去**（否则采集到的声音会被丢掉 ✗）
}

} // namespace hicar7::dmsdp
