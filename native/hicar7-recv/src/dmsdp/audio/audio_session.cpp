// SPDX-License-Identifier: GPL-3.0-only
#include "dmsdp/audio/audio_session.h"

#include <utility>

namespace hicar7::dmsdp::audio {
namespace {

/** 取一个"我们的"会话号：优先本条消息里的，其次当前流的，最后 "0"。 */
std::string session_for_reply(const DmsdpMessage& message, const std::optional<std::string>& current) {
  const std::optional<std::string> from_message = hicar7::dmsdp::audio::data_session_id(message);
  if (from_message.has_value()) return *from_message;
  if (current.has_value()) return *current;
  return "0";
}

int major_of(const std::string& version) {
  const std::size_t dot = version.find('.');
  const std::string head = dot == std::string::npos ? version : version.substr(0, dot);
  if (head.empty()) return -1;
  int value = 0;
  for (const char c : head) {
    if (c < '0' || c > '9') return -1;
    value = value * 10 + (c - '0');
    if (value > 1000) return -1;
  }
  return value;
}

} // namespace

/* ── AudioSessionAction ── */

AudioSessionAction AudioSessionAction::start_listener(int port, AudioTransport transport) {
  AudioSessionAction action;
  action.kind = Kind::StartListener;
  action.port = port;
  action.transport = transport;
  return action;
}

AudioSessionAction AudioSessionAction::stop_listener() {
  AudioSessionAction action;
  action.kind = Kind::StopListener;
  return action;
}

AudioSessionAction AudioSessionAction::send(common::Bytes text) {
  AudioSessionAction action;
  action.kind = Kind::SendText;
  action.text = std::move(text);
  return action;
}

AudioSessionAction AudioSessionAction::data_plane(AudioTransport transport) {
  AudioSessionAction action;
  action.kind = Kind::DataPlaneReady;
  action.transport = transport;
  return action;
}

AudioSessionAction AudioSessionAction::focus_action(PhoneAudioFocus focus) {
  AudioSessionAction action;
  action.kind = Kind::Focus;
  action.focus = std::move(focus);
  return action;
}

AudioSessionAction AudioSessionAction::note(std::string text) {
  AudioSessionAction action;
  action.kind = Kind::Note;
  action.message = std::move(text);
  return action;
}

/* ── AudioSessionSummary ── */

std::string AudioSessionSummary::to_string() const {
  std::string text = "音频数据会话 " + (data_session_id.empty() ? "(未开始)" : data_session_id);
  text += data_connected ? " 已连" : " 未连";
  text += "，收字节 " + std::to_string(data_bytes);
  text += "，SETUP " + std::to_string(setups_sent) + " 次（应答 " + std::to_string(setup_answers) +
          "，拒绝 " + std::to_string(setups_refused) + "）";
  if (accepted_no_connect > 0) text += "，应答了却不连 " + std::to_string(accepted_no_connect) + " 次";
  if (udp_fallback) text += "，已改用 UDP";
  if (focus_messages > 0) text += "，焦点消息 " + std::to_string(focus_messages) + " 条";
  return text;
}

std::vector<AudioSessionAction> AudioSession::on_focus_message(int type, const common::Bytes& data) {
  std::vector<AudioSessionAction> actions;
  PhoneAudioFocus focus = PhoneAudioFocus::parse(type, data);
  focus_messages_ += 1;
  summary_.focus_messages = focus_messages_;
  actions.push_back(AudioSessionAction::focus_action(std::move(focus)));
  const AudioSessionAction* last = &actions.back();
  if (last->focus.problem().has_value()) {
    actions.push_back(AudioSessionAction::note("手机音频焦点消息格式问题：" + *last->focus.problem()));
  }
  return actions;
}

/* ── AudioSession ── */

AudioSession::AudioSession(AudioSessionConfig config) : config_(std::move(config)) {
  transport_ = config_.preferred_transport == AudioTransport::TCP ? AudioTransport::TCP
                                                                 : config_.preferred_transport;
}

void AudioSession::set_data_plane(std::unique_ptr<AudioDataPlane> plane) {
  plane_ = std::move(plane);
}

void AudioSession::on_peer_version(const std::string& version) { peer_version_ = version; }

bool AudioSession::accepts(const DmsdpMessage& message) const {
  if (message.is_response()) {
    const std::optional<std::string> cseq = message.header(HEADER_CSEQ);
    return pending_cseq_.has_value() && cseq.has_value() && *cseq == *pending_cseq_;
  }
  return is_speaker_request(message, config_.service_id);
}

AudioTransport AudioSession::choose_transport() const {
  if (config_.preferred_transport != AudioTransport::TCP) return config_.preferred_transport;
  if (udp_fallback_) return AudioTransport::UDP;
  if (peer_version_.has_value()) {
    const int major = major_of(*peer_version_);
    if (major > 0 && major < config_.tcp_min_hicar_major) return AudioTransport::UDP;
  }
  return AudioTransport::TCP;
}

std::vector<AudioSessionAction> AudioSession::send_setup(std::int64_t /*now_millis*/) {
  std::vector<AudioSessionAction> actions;
  const int cseq = next_cseq_++;
  pending_cseq_ = std::to_string(cseq);
  summary_.setups_sent += 1;
  summary_.data_session_id = session_id_.value_or("");
  actions.push_back(AudioSessionAction::send(setup_message(config_.service_id, session_id_.value_or("0"),
                                                           cseq, listener_port_, transport_, config_.codec)));
  actions.push_back(AudioSessionAction::note("已发 SETUP（CSeq " + std::to_string(cseq) + "，" +
                                             std::to_string(listener_port_) + " 端口，" +
                                             (transport_ == AudioTransport::TCP ? "TCP" : "UDP") + "）"));
  state_ = State::SetupSent;
  return actions;
}

std::vector<AudioSessionAction> AudioSession::on_listener_ready(int port, std::int64_t now_millis) {
  if (state_ != State::WaitingListener) return {};
  listener_port_ = port;
  return send_setup(now_millis);
}

std::vector<AudioSessionAction> AudioSession::on_listener_failed(const std::string& reason) {
  std::vector<AudioSessionAction> actions;
  if (state_ == State::Idle || state_ == State::Ended) return actions;
  actions.push_back(AudioSessionAction::note("开音频数据端口失败：" + reason));
  state_ = State::Idle;
  session_id_.reset();
  pending_cseq_.reset();
  return actions;
}

std::vector<AudioSessionAction> AudioSession::end_stream(const std::string& reason,
                                                         std::int64_t /*now_millis*/) {
  std::vector<AudioSessionAction> actions;
  if (plane_ != nullptr) plane_->finish();
  state_ = State::Ended;
  pending_cseq_.reset();
  accepted_at_millis_.reset();
  actions.push_back(AudioSessionAction::stop_listener());
  actions.push_back(AudioSessionAction::note("音频数据会话结束：" + reason + "（" + summary_.to_string() + "）"));
  return actions;
}

std::vector<AudioSessionAction> AudioSession::on_message(const DmsdpMessage& message,
                                                         std::int64_t now_millis) {
  std::vector<AudioSessionAction> actions;

  if (message.is_response()) {
    const std::optional<std::string> cseq = message.header(HEADER_CSEQ);
    if (!cseq.has_value() || !pending_cseq_.has_value() || *cseq != *pending_cseq_) {
      actions.push_back(AudioSessionAction::note("这条应答不属于本会话的 SETUP，忽略"));
      return actions;
    }
    pending_cseq_.reset();
    summary_.setup_answers += 1;
    const std::optional<int> status = message.status_code();
    if (status.has_value() && *status == 200) {
      state_ = State::Established;
      accepted_at_millis_ = now_millis;
      actions.push_back(AudioSessionAction::note("手机接受了 SETUP（" + message.start_line() + "）"));
    } else {
      summary_.setups_refused += 1;
      actions.push_back(AudioSessionAction::note("手机没有接受 SETUP：" + message.start_line()));
    }
    return actions;
  }

  if (!is_speaker_request(message, config_.service_id)) return actions;

  const std::optional<std::string> cseq = valid_cseq(message);
  if (!cseq.has_value()) {
    actions.push_back(AudioSessionAction::note("扬声器触发消息缺少或非法的 CSeq，忽略"));
    return actions;
  }

  const std::optional<std::string> trigger = trigger_method(message);
  const std::string reply_session = session_for_reply(message, session_id_);

  if (trigger.has_value() && (*trigger == TRIGGER_TEARDOWN || *trigger == TRIGGER_CLOSE)) {
    summary_.teardowns += 1;
    actions.push_back(AudioSessionAction::send(reply_message(config_.service_id, reply_session, *cseq)));
    const std::vector<AudioSessionAction> ending = end_stream("手机拆除（" + *trigger + "）", now_millis);
    actions.insert(actions.end(), ending.begin(), ending.end());
    return actions;
  }

  if (trigger.has_value() && *trigger == TRIGGER_OPTIONS) {
    actions.push_back(AudioSessionAction::send(reply_message(config_.service_id, reply_session, *cseq)));
    actions.push_back(AudioSessionAction::note("手机查询能力（OPTIONS），已回 200"));
    return actions;
  }

  /* 其余（带 AudioParameter/ParaAudio 的触发，或没带触发字段的参数更新）：回 200，
     若带了会话号就开一条新的数据会话。 */
  actions.push_back(AudioSessionAction::send(reply_message(config_.service_id, reply_session, *cseq)));
  const std::optional<std::string> requested = hicar7::dmsdp::audio::data_session_id(message);
  const bool can_start = !active() || (requested.has_value() && session_id_ != requested);
  if (can_start) {
    session_id_ = requested.has_value() ? requested : std::optional<std::string>("0");
    transport_ = choose_transport();
    /* 采样参数来自 `ParaAudio`（如 `SampleRate=48000;Format=16;ChannelNum=2;Codec=0`）；
       没写或不合理的按 48kHz/双声道/16 位。注意限定命名空间：成员函数会遮蔽同名自由函数。 */
    const std::string para = message.header(HEADER_PARA_AUDIO).value_or("");
    stream_info_ = hicar7::dmsdp::audio::stream_info(*session_id_, para, transport_, config_.codec);
    state_ = State::WaitingListener;
    actions.push_back(AudioSessionAction::start_listener(0, transport_));
    actions.push_back(AudioSessionAction::note(
        "手机请求音频数据会话（" + *session_id_ + "，" +
        (transport_ == AudioTransport::TCP ? "TCP" : "UDP") + "）；等待数据端口就绪"));
  } else {
    actions.push_back(AudioSessionAction::note("已有进行中的音频数据会话，本条只回 200"));
  }
  const std::optional<std::string> parameter = audio_parameter(message);
  if (parameter.has_value()) {
    actions.push_back(AudioSessionAction::note("手机音频参数：" + *parameter));
  }
  return actions;
}

std::vector<AudioSessionAction> AudioSession::on_connected(std::int64_t /*now_millis*/) {
  std::vector<AudioSessionAction> actions;
  if (state_ != State::Established && state_ != State::SetupSent) {
    actions.push_back(AudioSessionAction::note("收到数据连接，但本会话不在等连接的状态，忽略"));
    return actions;
  }
  state_ = State::Connected;
  summary_.data_connected = true;
  accepted_at_millis_.reset();
  actions.push_back(AudioSessionAction::data_plane(transport_));
  const std::string medium = transport_ == AudioTransport::TCP ? "TCP" : "UDP";
  actions.push_back(AudioSessionAction::note("手机已连上音频数据端口（" + medium + "）"));
  return actions;
}

void AudioSession::feed(const std::uint8_t* data, std::size_t size, std::size_t offset,
                        std::size_t length) {
  if (length == 0) return;
  bytes_received_ += static_cast<std::int64_t>(length);
  summary_.data_bytes = bytes_received_;
  if (plane_ != nullptr) plane_->feed(data, size, offset, length);
}

std::vector<AudioSessionAction> AudioSession::on_closed(std::int64_t now_millis) {
  if (state_ == State::Ended || state_ == State::Idle) return {};
  return end_stream("数据连接关闭", now_millis);
}

std::vector<AudioSessionAction> AudioSession::finish(std::int64_t now_millis) {
  /* 从没开过音频（Idle）或已经结束（Ended）→ 不产生任何动作：
     会话层 close() 的返回值因此保持为空，不会给调用方造出无意义的输出。 */
  if (state_ == State::Idle || state_ == State::Ended) return {};
  return end_stream("会话结束", now_millis);
}

std::vector<AudioSessionAction> AudioSession::tick(std::int64_t now_millis) {
  std::vector<AudioSessionAction> actions;
  if (state_ != State::Established || !accepted_at_millis_.has_value()) return actions;
  if (transport_ != AudioTransport::TCP) return actions;
  if (now_millis - *accepted_at_millis_ < config_.accepted_no_connect_millis) return actions;

  summary_.accepted_no_connect += 1;
  accepted_at_millis_ = now_millis;   // 重新计时，避免同一次卡顿被反复计数
  actions.push_back(AudioSessionAction::note("手机应答了 SETUP 却没连数据端口（第 " +
                                             std::to_string(summary_.accepted_no_connect) + " 次）"));
  if (summary_.accepted_no_connect >= config_.accepted_no_connect_sessions) {
    udp_fallback_ = true;
    summary_.udp_fallback = true;
    const std::vector<AudioSessionAction> ending = end_stream("改用 UDP 重试", now_millis);
    actions.insert(actions.end(), ending.begin(), ending.end());
    actions.push_back(AudioSessionAction::note("同一次连接里已出现 " +
                                               std::to_string(summary_.accepted_no_connect) +
                                               " 次「应答了却不连」，下次数据会话改用 UDP"));
  }
  return actions;
}

AudioSessionSummary AudioSession::summary() const { return summary_; }

} // namespace hicar7::dmsdp::audio
