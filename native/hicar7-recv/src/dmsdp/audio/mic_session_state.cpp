// SPDX-License-Identifier: GPL-3.0-only
#include "dmsdp/audio/mic_session_state.h"

#include <algorithm>

#include "dmsdp/audio/mic_session.h"
#include "dmsdp/dmsdp_config.h"

namespace hicar7::dmsdp::audio {
namespace {

constexpr const char* kSetParameter = "SET_PARAMETER";
constexpr const char* kSetup = "SETUP";
constexpr const char* kTeardown = "TEARDOWN";
constexpr const char* kTriggerOptions = "OPTIONS";
constexpr const char* kTriggerTeardown = "TEARDOWN";
constexpr const char* kTriggerClose = "CLOSE";
constexpr long long kRtpClock = 90000;      // RTP 时间戳的时钟（Hz）✓
constexpr long kAacFrameSamples = 1024;     // 一个 AAC-LC 帧的采样数 ✓
constexpr std::size_t kMaxCseqDigits = 9;
constexpr std::size_t kMaxSessionIdDigits = 19;

bool equals_ignore_case(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) !=
        std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

bool is_ascii_decimal(const std::string& text) {
  if (text.empty()) return false;
  for (char c : text) {
    if (c < '0' || c > '9') return false;
  }
  return true;
}

/** DataSessionID 的形状：`-?[0-9]{1,19}` ✓ */
bool looks_like_session_id(const std::string& text) {
  std::string digits = text;
  if (!digits.empty() && digits.front() == '-') digits = digits.substr(1);
  return !digits.empty() && digits.size() <= kMaxSessionIdDigits && is_ascii_decimal(digits);
}

} // namespace

MicSessionState::MicSessionState(const MicProfile& profile, const common::AesCtr& cipher,
                                 common::RandomSource& random, std::function<int()> next_cseq,
                                 std::function<std::optional<long long>(long)> phone_clock_us)
    : profile_(profile),
      next_cseq_(std::move(next_cseq)),
      phone_clock_us_(std::move(phone_clock_us)),
      packetizer_(cipher, random) {}

bool MicSessionState::accepts(const DmsdpMessage& message) const {
  if (message.is_response()) {
    const std::optional<std::string> cseq = message.header("CSeq");
    if (!cseq.has_value()) return false;
    return std::find(pending_options_.begin(), pending_options_.end(), *cseq) != pending_options_.end();
  }
  const std::optional<std::string> service = message.header("ServiceID");
  return service.has_value() && *service == MIC_SERVICE_ID;
}

void MicSessionState::note(const std::string& message) {
  MicEvent event;
  event.kind = MicEvent::Kind::kNote;
  event.message = message;
  if (parameters_.has_value()) {
    event.parameters = *parameters_;
    event.has_parameters = true;
  }
  emit(std::move(event));
}

void MicSessionState::emit(MicEvent event) {
  events_.push_back(event);
  if (listener_ != nullptr) listener_->on_mic_event(event);   // 回调抛异常不该影响会话 ✓（调用方自担）
}

void MicSessionState::on_message(const DmsdpMessage& message, long now_millis, MicActions* actions) {
  (void)now_millis;
  if (message.is_response()) {
    on_response(message);
  } else {
    on_request(message, actions);
  }
}

void MicSessionState::on_request(const DmsdpMessage& message, MicActions* actions) {
  const std::optional<std::string> method = message.method();
  const std::string name = method.value_or("");
  if (name == kSetParameter) {
    const std::optional<std::string> trigger = mic_trigger_method(message);
    if (trigger.has_value() && equals_ignore_case(*trigger, kTriggerOptions)) {
      on_trigger_options(message, actions);
    } else if (trigger.has_value() &&
               (equals_ignore_case(*trigger, kTriggerTeardown) ||
                equals_ignore_case(*trigger, kTriggerClose))) {
      on_teardown(message, actions);   // CLOSE 与 TEARDOWN 一样处理 ✓
    } else if (trigger.has_value()) {
      unhandled(message, "手机触发了没实现的麦克风操作，没有应答");
    } else if (message.header("AudioParameter").has_value()) {
      on_audio_parameter(message, actions);
    } else {
      unhandled(message, "麦克风服务的 SET_PARAMETER 没有触发字段，没有应答");
    }
    return;
  }
  if (name == kSetup) {
    on_setup(message, actions);
    return;
  }
  if (name == kTeardown) {
    on_teardown(message, actions);
    return;
  }
  unhandled(message, "麦克风服务的 " + name + " 请求没有实现，没有应答");
}

std::optional<std::string> MicSessionState::valid_cseq(const DmsdpMessage& message) {
  const std::optional<std::string> cseq = message.header("CSeq");
  if (!cseq.has_value() || cseq->empty() || cseq->size() > kMaxCseqDigits ||
      !is_ascii_decimal(*cseq)) {
    note("麦克风会话消息缺少有效的 CSeq，没有应答");
    return std::nullopt;
  }
  return cseq;
}

std::optional<std::string> MicSessionState::valid_session_id(const DmsdpMessage& message) {
  const std::optional<std::string> id = message.header("DataSessionID");
  if (!id.has_value() || !looks_like_session_id(*id)) {
    note("麦克风会话消息缺少有效的 DataSessionID，没有应答");
    return std::nullopt;
  }
  return id;
}

void MicSessionState::on_trigger_options(const DmsdpMessage& message, MicActions* actions) {
  const std::optional<std::string> cseq = valid_cseq(message);
  if (!cseq.has_value()) return;
  const std::optional<std::string> session_id = valid_session_id(message);
  if (!session_id.has_value()) return;
  const std::optional<std::string> simple = message.header("Simple");
  if (!simple.has_value() || *simple != "1") {
    note("手机要求非 simple 的麦克风流程，没有实现，没有应答");   // 不回应 ✓
    return;
  }
  reply(*session_id, *cseq, actions);
  if (parameters_.has_value() && parameters_->data_session_id == *session_id) {
    if (state_ == State::kNegotiating) {
      note("手机重复触发同一个麦克风会话，已回 200，重发能力协商");
      send_options(actions);
    } else {
      note("手机重复触发同一个麦克风会话，已回 200");
    }
    return;
  }
  if (parameters_.has_value()) end(MicEndReason::kReplaced, actions);   // 新的会话替换旧的 ✓
  const std::optional<std::string> para = message.header("ParaAudio");
  const std::optional<MicParameters> parsed =
      mic_parse_parameters(*session_id, para.value_or(""));
  if (!parsed.has_value()) {
    note("手机要的麦克风参数不支持，只支持 16 位单/双声道");
    return;
  }
  parameters_ = *parsed;
  state_ = State::kNegotiating;
  connected_ = false;
  server_port_ = 0;
  client_rtp_port_ = 0;
  client_rtcp_port_ = -1;
  dropped_ = 0;
  samples_ = 0;
  total_millis_ = 0;
  MicEvent requested;
  requested.kind = MicEvent::Kind::kRequested;
  requested.parameters = *parameters_;
  requested.has_parameters = true;
  emit(std::move(requested));
  send_options(actions);
}

void MicSessionState::on_setup(const DmsdpMessage& message, MicActions* actions) {
  const std::optional<std::string> cseq = valid_cseq(message);
  if (!cseq.has_value()) return;
  const std::optional<std::string> session_id = valid_session_id(message);
  if (!session_id.has_value()) return;
  if (!parameters_.has_value() || parameters_->data_session_id != *session_id) {
    note("手机 SETUP 的数据会话不是当前的麦克风会话，没有应答");
    return;
  }
  const std::optional<std::pair<int, int>> ports = mic_client_ports(message.header("Transport"));
  if (!ports.has_value()) {
    note("手机的麦克风 SETUP 没有可用的 client_port，没有应答");
    return;
  }
  setup_cseq_ = *cseq;
  client_rtp_port_ = ports->first;
  client_rtcp_port_ = ports->second;
  pending_options_.clear();
  if (state_ == State::kNegotiating) {
    state_ = State::kSettingUp;
    MicEvent received;
    received.kind = MicEvent::Kind::kSetupReceived;
    received.parameters = *parameters_;
    received.has_parameters = true;
    received.client_port = ports->first;
    received.headers = message.headers();
    emit(std::move(received));
    actions->open_listener = true;           // 要求外部开监听 ✓
    return;
  }
  if (state_ == State::kSettingUp) {
    note("手机重复发麦克风 SETUP，端口还在开");
    return;
  }
  note("手机重复发麦克风 SETUP，按已开的端口再回 200");
  actions->texts.push_back(mic_setup_reply_message(parameters_->data_session_id, setup_cseq_,
                                                   client_rtp_port_, client_rtcp_port_,
                                                   server_port_));
}

void MicSessionState::on_teardown(const DmsdpMessage& message, MicActions* actions) {
  const std::optional<std::string> cseq = valid_cseq(message);
  if (!cseq.has_value()) return;
  const std::optional<std::string> session_id = valid_session_id(message);
  if (!session_id.has_value()) return;
  reply(*session_id, *cseq, actions);
  if (parameters_.has_value() && parameters_->data_session_id == *session_id) {
    end(MicEndReason::kPeerTeardown, actions);
  } else {
    note("手机拆除的麦克风会话不是当前的，已回 200");
  }
}

void MicSessionState::on_audio_parameter(const DmsdpMessage& message, MicActions* actions) {
  const std::optional<std::string> cseq = valid_cseq(message);
  if (!cseq.has_value()) return;
  const std::optional<std::string> header_id = message.header("DataSessionID");
  std::string session_id = "0";
  if (header_id.has_value() && looks_like_session_id(*header_id)) {
    session_id = *header_id;
  } else if (parameters_.has_value()) {
    session_id = parameters_->data_session_id;
  }
  reply(session_id, *cseq, actions);
  if (!parameters_.has_value() || parameters_->data_session_id != session_id) {
    note("手机给不是当前的麦克风会话设参，已回 200");
    return;
  }
  const std::optional<MicParameters> updated =
      mic_parse_parameters(session_id, message.header("AudioParameter").value_or(""));
  if (!updated.has_value()) {
    note("手机改的麦克风参数不支持，已回 200");
    return;
  }
  if (updated->same_format(*parameters_)) {
    note("手机重发了相同的麦克风参数，已回 200");
    return;
  }
  timestamp_base_ = timestamp();   // 新参数从当前时间戳接着往下数 ✓
  samples_ = 0;
  parameters_ = *updated;
  MicEvent changed;
  changed.kind = MicEvent::Kind::kParametersChanged;
  changed.parameters = *parameters_;
  changed.has_parameters = true;
  emit(std::move(changed));
}

void MicSessionState::on_response(const DmsdpMessage& message) {
  const std::optional<std::string> cseq = message.header("CSeq");
  if (!cseq.has_value()) return;
  pending_options_.erase(
      std::remove(pending_options_.begin(), pending_options_.end(), *cseq), pending_options_.end());
  note("手机应答了麦克风能力协商：" + message.start_line());
}

void MicSessionState::listener_ready(int port, MicActions* actions) {
  if (!parameters_.has_value() || state_ != State::kSettingUp) {
    note("麦克风端口开好时已经没有等它的 SETUP，关掉");
    actions->close_transport = true;
    return;
  }
  server_port_ = port;
  state_ = State::kListening;
  actions->texts.push_back(mic_setup_reply_message(parameters_->data_session_id, setup_cseq_,
                                                   client_rtp_port_, client_rtcp_port_, port));
  MicEvent answered;
  answered.kind = MicEvent::Kind::kSetupAnswered;
  answered.parameters = *parameters_;
  answered.has_parameters = true;
  answered.server_port = port;
  emit(std::move(answered));
}

void MicSessionState::listener_failed(const std::string& reason, MicActions* actions) {
  if (!parameters_.has_value()) return;
  note("开不了麦克风数据端口，没回 SETUP：" + reason);
  listener_failed_note_ = true;
  end(MicEndReason::kListenFailed, actions);
}

void MicSessionState::on_connected(long now_millis, MicActions* actions) {
  (void)actions;
  if (!parameters_.has_value()) {
    note("没有麦克风会话时手机连上了麦克风数据端口，忽略");
    return;
  }
  if (state_ != State::kListening) note("手机在回 200 之前就连上了麦克风数据端口");
  state_ = State::kStreaming;
  connected_ = true;
  /* 时间戳尽量落在手机的时钟上（与发送方做法一致 ✓）；手机还没做时间同步时用本机时钟 ✓ */
  const std::optional<long long> phone_us = phone_clock_us_ ? phone_clock_us_(now_millis) : std::nullopt;
  const long long start_us = phone_us.value_or(static_cast<long long>(now_millis) * 1000);
  timestamp_base_ = start_us * 9 / 100;      // 微秒 ⇒ 90kHz ✓
  samples_ = 0;
  MicEvent started;
  started.kind = MicEvent::Kind::kStarted;
  started.parameters = *parameters_;
  started.has_parameters = true;
  emit(std::move(started));
}

void MicSessionState::feed(std::size_t length, MicActions* actions) {
  (void)actions;
  if (!parameters_.has_value()) return;
  if (!peer_bytes_noted_) {
    peer_bytes_noted_ = true;
    note("手机在麦克风连接上发来 " + std::to_string(length) + " 字节，忽略");
  }
}

void MicSessionState::on_closed(MicActions* actions) {
  if (!parameters_.has_value() || !connected_) return;
  end(MicEndReason::kPeerClosed, actions);
}

void MicSessionState::send_audio(const std::uint8_t* data, std::size_t size, std::size_t offset,
                                 std::size_t length, MicActions* actions) {
  if (!parameters_.has_value()) return;
  if (!connected_) {
    dropped_ += 1;      // 连接还没建立 ⇒ 丢掉并计数 ✓
    return;
  }
  if (parameters_->codec == MicCodec::PCM) {
    const std::size_t frame_bytes = static_cast<std::size_t>(parameters_->frame_bytes());
    if (frame_bytes == 0) return;
    const std::size_t usable = length - (length % frame_bytes);   // 按采样帧取整 ✓
    const std::size_t chunk =
        MicPacketizer::MAX_PCM_BUFFER - (MicPacketizer::MAX_PCM_BUFFER % frame_bytes);
    std::size_t at = 0;
    while (at < usable && chunk > 0) {
      const std::size_t n = std::min(chunk, usable - at);
      for (const common::Bytes& frame : packetizer_.pcm(data, size, offset + at, n,
                                                        static_cast<std::uint32_t>(timestamp()))) {
        actions->frames.push_back(frame);
      }
      advance(static_cast<long>(n / frame_bytes));
      at += n;
    }
    return;
  }
  if (length == 0 || length > MicPacketizer::MAX_AAC_FRAME) {
    dropped_ += 1;
    if (!oversize_noted_) {
      oversize_noted_ = true;
      note("AAC 帧 " + std::to_string(length) + " 字节放不进一个包，丢掉（之后同类不再记）");
    }
    return;
  }
  actions->frames.push_back(packetizer_.aac(data, size, offset, length,
                                            static_cast<std::uint32_t>(timestamp())));
  advance(kAacFrameSamples);
}

void MicSessionState::close(MicActions* actions) {
  if (parameters_.has_value()) end(MicEndReason::kSessionClosed, actions);
  pending_options_.clear();
}

void MicSessionState::send_options(MicActions* actions) {
  const int cseq = next_cseq_ ? next_cseq_() : 1;
  issued_cseq_ = cseq;
  pending_options_.push_back(std::to_string(cseq));
  actions->texts.push_back(mic_options_message(parameters_->data_session_id, cseq,
                                               parameters_->codec));
}

void MicSessionState::reply(const std::string& session_id, const std::string& cseq,
                            MicActions* actions) {
  actions->texts.push_back(mic_reply_message(session_id, cseq));
}

void MicSessionState::unhandled(const DmsdpMessage& message, const std::string& why) {
  note(why + "（" + message.start_line() + "）");
}

void MicSessionState::advance(long frames) {
  samples_ += frames;
  const int rate = parameters_.has_value() ? parameters_->sample_rate : 48000;
  if (rate > 0) total_millis_ += static_cast<long long>(frames) * 1000 / rate;
}

long MicSessionState::timestamp() const {
  const int rate = parameters_.has_value() ? parameters_->sample_rate : 48000;
  if (rate <= 0) return static_cast<long>(timestamp_base_);
  return static_cast<long>(timestamp_base_ + samples_ * kRtpClock / rate);
}

void MicSessionState::end(MicEndReason reason, MicActions* actions) {
  if (!parameters_.has_value()) return;
  MicSummary summary;
  summary.data_session_id = parameters_->data_session_id;
  summary.server_port = server_port_;
  summary.connected = connected_;
  summary.packets = packetizer_.packets();
  summary.bytes = packetizer_.bytes();
  summary.audio_millis = static_cast<std::uint64_t>(total_millis_);
  summary.dropped = static_cast<std::uint64_t>(dropped_);

  MicEvent stopped;
  stopped.kind = MicEvent::Kind::kStopped;
  stopped.parameters = *parameters_;
  stopped.has_parameters = true;
  stopped.reason = reason;
  stopped.summary = summary;

  if (reason != MicEndReason::kSessionClosed) actions->close_transport = true;   // 关掉这次的资源 ✓
  parameters_.reset();
  state_ = State::kIdle;
  connected_ = false;
  server_port_ = 0;
  client_rtp_port_ = 0;
  client_rtcp_port_ = -1;
  setup_cseq_.clear();
  pending_options_.clear();
  last_summary_ = summary;
  emit(std::move(stopped));
}

} // namespace hicar7::dmsdp::audio
