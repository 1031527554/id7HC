// SPDX-License-Identifier: GPL-3.0-only
// 麦克风数据会话的**状态机**（simple 流程）。镜像上游 OpenHC `core/dmsdp/MicSession.kt`（GPL-3.0-only）✓。
//
// 为什么把 I/O 抽出去：上游把"发一条消息/开端口/关连接"直接做成回调 ✗，测起来要模拟一堆外部件 ✓。
// 这里改成：状态机只**产出**①要发出去的文本；②两个动作标志（开监听 / 关连接）；
// ③事件（给上层/日志）。这样每个状态迁移都能**单独测** ✓，接线时再把这些落到真实 socket ✓。
//
// 状态迁移（与上游一致 ✓）：
//   （无） --SET_PARAMETER: OPTIONS--> NEGOTIATING（回 200 + 发能力协商 OPTIONS）
//   NEGOTIATING --SETUP(client_port)--> SETTING_UP（要求外部开监听）
//   SETTING_UP --监听开好(S)--> LISTENING（回 200，Transport 带 server_port=S--1）
//   LISTENING --手机连入--> STREAMING（开始推流；时间戳对齐手机时钟）
//   任意 --TEARDOWN/CLOSE 或对端关闭--> 结束（给 MicSummary ✓）
//   新的 DataSessionID 触发 ⇒ 先结束旧的（REPLACED ✓）
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "common/bytes.h"
#include "dmsdp/audio/mic_packetizer.h"
#include "dmsdp/audio/mic_stream.h"
#include "dmsdp/dmsdp_message.h"

namespace hicar7::dmsdp::audio {

/** 状态机要求外部做的事（不直接做 I/O ✓）。 */
struct MicActions {
  /** 开一个 TCP 监听，端口由系统分配；开好后调用 `listener_ready(port)` ✓ */
  bool open_listener = false;
  /** 关掉这次的数据连接/监听 ✓ */
  bool close_transport = false;
  /** 要发到加密控制连接上的文本消息（按顺序 ✓）。 */
  std::vector<common::Bytes> texts;
  /** 要发到数据连接上的帧（推流用 ✓）。 */
  std::vector<common::Bytes> frames;

  bool empty() const { return !open_listener && !close_transport && texts.empty() && frames.empty(); }
};

class MicSessionState {
public:
  enum class State { kIdle, kNegotiating, kSettingUp, kListening, kStreaming };

  /** `next_cseq`：本机请求用的 CSeq（与保活、扬声器共用计数器 ✓）；
      `phone_clock_us`：手机单调时钟的估计（微秒），没收到时间同步时返回 nullopt ✓。 */
  MicSessionState(const MicProfile& profile, const common::AesCtr& cipher,
                  common::RandomSource& random, std::function<int()> next_cseq,
                  std::function<std::optional<long long>(long)> phone_clock_us);

  /** 服务声明里给手机看的麦克风能力（2102 的 JSON ✓）。 */
  const MicProfile& profile() const { return profile_; }

  /** 这条消息归不归麦克风管：请求看 ServiceID，响应看 CSeq 是不是本机发出的 OPTIONS ✓。 */
  bool accepts(const DmsdpMessage& message) const;

  void on_message(const DmsdpMessage& message, long now_millis, MicActions* actions);
  void listener_ready(int port, MicActions* actions);
  void listener_failed(const std::string& reason, MicActions* actions);
  void on_connected(long now_millis, MicActions* actions);
  void feed(std::size_t length, MicActions* actions);
  void on_closed(MicActions* actions);
  /** 送一块声音（PCM 或 AAC，按这次会话的参数 ✓）；没连上就丢掉并计数 ✓。 */
  void send_audio(const std::uint8_t* data, std::size_t size, std::size_t offset, std::size_t length,
                  MicActions* actions);
  /** 整个设备会话结束 ✓。 */
  void close(MicActions* actions);

  void set_listener(MicStreamListener* listener) { listener_ = listener; }

  State state() const { return state_; }
  bool active() const { return state_ != State::kIdle; }
  const std::optional<MicParameters>& parameters() const { return parameters_; }
  int server_port() const { return server_port_; }
  /** 最近一次会话结束时给出的汇总（供上层/日志 ✓）。 */
  const std::optional<MicSummary>& last_summary() const { return last_summary_; }
  /** 这个状态机产生的事件（按顺序 ✓），便于测试与诊断。 */
  const std::vector<MicEvent>& events() const { return events_; }
  void clear_events() { events_.clear(); }

  /** 本机请求的 CSeq 计数（测试用 ✓）。 */
  int issued_cseq() const { return issued_cseq_; }
  std::uint64_t packets() const { return packetizer_.packets(); }
  std::uint64_t bytes() const { return packetizer_.bytes(); }

private:
  void note(const std::string& message);
  void emit(MicEvent event);
  void end(MicEndReason reason, MicActions* actions);
  void send_options(MicActions* actions);
  void reply(const std::string& session_id, const std::string& cseq, MicActions* actions);
  void on_request(const DmsdpMessage& message, MicActions* actions);
  void on_response(const DmsdpMessage& message);
  void on_trigger_options(const DmsdpMessage& message, MicActions* actions);
  void on_setup(const DmsdpMessage& message, MicActions* actions);
  void on_teardown(const DmsdpMessage& message, MicActions* actions);
  void on_audio_parameter(const DmsdpMessage& message, MicActions* actions);
  std::optional<std::string> valid_cseq(const DmsdpMessage& message);
  std::optional<std::string> valid_session_id(const DmsdpMessage& message);
  void unhandled(const DmsdpMessage& message, const std::string& why);
  void advance(long frames);
  long timestamp() const;

  MicProfile profile_;
  std::function<int()> next_cseq_;
  std::function<std::optional<long long>(long)> phone_clock_us_;

  State state_ = State::kIdle;
  std::optional<MicParameters> parameters_;
  MicPacketizer packetizer_;
  std::string setup_cseq_;
  int client_rtp_port_ = 0;
  int client_rtcp_port_ = -1;
  int server_port_ = 0;
  bool connected_ = false;
  long long timestamp_base_ = 0;
  long samples_ = 0;
  long long total_millis_ = 0;
  long long dropped_ = 0;
  bool peer_bytes_noted_ = false;
  bool oversize_noted_ = false;
  bool listener_failed_note_ = false;

  int issued_cseq_ = 0;                            // 本机发出的最大 CSeq（测试用 ✓）
  std::vector<std::string> pending_options_;        // 发出、未应答的 OPTIONS 的 CSeq ✓
  std::vector<MicEvent> events_;
  std::optional<MicSummary> last_summary_;
  MicStreamListener* listener_ = nullptr;
};

} // namespace hicar7::dmsdp::audio
