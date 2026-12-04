// SPDX-License-Identifier: GPL-3.0-only
// 音频数据会话的**状态机**（派生自 OpenHC GPL-3.0-only core/dmsdp/SpeakerSession.kt）。
//
// 它只做决定，不做 I/O：需要平台做的事以**动作**返回（`AudioSessionAction`），
// 于是整条控制流程能在离车、无 socket 的情况下被逐条断言（与 video/hisight 那几层同构）。
//
// 流程（上游文件头注释 + sendSetup/onSetupAnswer）：
//   手机触发（含 DataSessionID/ParaAudio）→ 车机开数据端口 → 发 SETUP（CSeq）→
//   手机按 CSeq 应答；TCP 时先 200 再连车机端口推流 → 连接到来后把字节喂拆包器 → 结束/拆除
//
// 数据面（拆包器 + 播放）通过 `AudioDataPlane` 协作者注入：生产实现是
// `AudioDepacketizer` + `SinkOutput` + `AlsaAudioSink`，测试注入假实现。
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "common/bytes.h"
#include "dmsdp/audio/audio_focus.h"
#include "dmsdp/audio/audio_session_messages.h"
#include "dmsdp/audio/audio_types.h"
#include "dmsdp/dmsdp_message.h"

namespace hicar7::dmsdp::audio {

/** 数据面：拿到字节就喂拆包器，交给播放实现。 */
class AudioDataPlane {
public:
  virtual ~AudioDataPlane() = default;
  virtual void feed(const std::uint8_t* data, std::size_t size, std::size_t offset,
                    std::size_t length) = 0;
  virtual void finish() = 0;
};

/** 会话要平台做的事。 */
struct AudioSessionAction {
  enum class Kind {
    StartListener,      // 开数据端口；开好后调 on_listener_ready(port)
    StopListener,       // 关掉（拆除/结束）
    SendText,           // 往控制连接发一条文本消息（SETUP / 200）
    DataPlaneReady,     // 连接已建立：平台创建数据面（拆包器 + 播放）并开始喂字节
    Focus,              // 手机发来一条音频焦点消息（module 4）：平台据此调增益/静音
    Note,               // 诊断/日志（人类可读）
  };
  Kind kind = Kind::Note;
  common::Bytes text;      // SendText
  std::string message;     // Note（不叫 note：会与下面的静态工厂 note() 同名冲突）
  int port = 0;            // StartListener（0 = 平台自选）
  AudioTransport transport = AudioTransport::TCP;   // StartListener / DataPlaneReady
  PhoneAudioFocus focus;   // Focus

  static AudioSessionAction start_listener(int port, AudioTransport transport);
  static AudioSessionAction stop_listener();
  static AudioSessionAction send(common::Bytes text);
  static AudioSessionAction data_plane(AudioTransport transport);
  static AudioSessionAction focus_action(PhoneAudioFocus focus);
  static AudioSessionAction note(std::string text);
};

/** 会话参数（都来自配置/手机能力，便于测试时改小）。 */
struct AudioSessionConfig {
  std::string service_id = "speaker1";
  AudioTransport preferred_transport = AudioTransport::TCP;
  AudioCodec codec = AudioCodec::PCM;
  /** 应答了 200 却一直不连数据端口，超过这么久算一次「应答了却不连」。 */
  std::int64_t accepted_no_connect_millis = 5000;
  /** 出现这么多次就改用 UDP（同一次连接内）。 */
  int accepted_no_connect_sessions = 2;
  /** 早于这个 HiCar 主版本直接用 UDP（上游 TCP_MIN_HICAR_MAJOR=15）。 */
  int tcp_min_hicar_major = 15;
};

/** 一次音频数据会话的摘要（对齐上游 AudioSummary 的可核验子集）。 */
struct AudioSessionSummary {
  std::string data_session_id;
  bool data_connected = false;
  std::int64_t data_bytes = 0;
  std::int64_t setups_sent = 0;
  std::int64_t setup_answers = 0;
  std::int64_t setups_refused = 0;
  std::int64_t accepted_no_connect = 0;
  std::int64_t teardowns = 0;
  bool udp_fallback = false;
  std::int64_t focus_messages = 0;

  std::string to_string() const;
};

class AudioSession {
public:
  explicit AudioSession(AudioSessionConfig config);

  /** 数据面在建立后由平台创建并注入；没注入也能只跑控制流程（测试用）。 */
  void set_data_plane(std::unique_ptr<AudioDataPlane> plane);
  AudioDataPlane* data_plane() { return plane_.get(); }

  /** 手机的设备信息（命令 101）：用于定传输方式（老手机直接用 UDP）。 */
  void on_peer_version(const std::string& version);

  /** 这条消息归不归本会话管：请求看 ServiceID，响应看 CSeq 是不是本机发出的 SETUP。 */
  bool accepts(const DmsdpMessage& message) const;

  /** 处理一条消息，返回要平台做的动作（按产生顺序）。 */
  std::vector<AudioSessionAction> on_message(const DmsdpMessage& message, std::int64_t now_millis);

  /** 平台开好数据端口。 */
  std::vector<AudioSessionAction> on_listener_ready(int port, std::int64_t now_millis);
  std::vector<AudioSessionAction> on_listener_failed(const std::string& reason);

  /** 手机连上数据端口。 */
  std::vector<AudioSessionAction> on_connected(std::int64_t now_millis);

  /** 数据面收到字节（连接建立后由平台转发）。 */
  void feed(const std::uint8_t* data, std::size_t size, std::size_t offset, std::size_t length);

  /** 连接关闭 / 会话结束。 */
  std::vector<AudioSessionAction> on_closed(std::int64_t now_millis);
  std::vector<AudioSessionAction> finish(std::int64_t now_millis);

  /** 周期调用：判"应答了却不连"，必要时改用 UDP。 */
  std::vector<AudioSessionAction> tick(std::int64_t now_millis);

  /** 手机发来一条音频焦点消息（设备消息 module 4）：解析后带出 Focus 动作。
      格式不对只附一条诊断，不抛异常、不中断会话。 */
  std::vector<AudioSessionAction> on_focus_message(int type, const common::Bytes& data);

  /** 会话是否还在进行中。 */
  bool active() const { return state_ != State::Idle && state_ != State::Ended; }
  bool established() const { return state_ == State::Established || state_ == State::Connected; }
  bool connected() const { return state_ == State::Connected; }
  const std::optional<std::string>& data_session_id() const { return session_id_; }
  /** 协商出来的音频参数（采样率/声道/位深/编码/传输），供平台建数据面。
      不叫 stream_info()：那会遮蔽同名的自由函数（audio.md §5.2 记过这个坑）。 */
  const std::optional<AudioStreamInfo>& negotiated() const { return stream_info_; }
  AudioTransport transport() const { return transport_; }
  bool udp_fallback() const { return udp_fallback_; }
  std::int64_t bytes_received() const { return bytes_received_; }
  std::int64_t focus_messages() const { return focus_messages_; }

  AudioSessionSummary summary() const;

private:
  enum class State { Idle, WaitingListener, SetupSent, Established, Connected, Ended };

  std::vector<AudioSessionAction> send_setup(std::int64_t now_millis);
  std::vector<AudioSessionAction> end_stream(const std::string& reason, std::int64_t now_millis);
  AudioTransport choose_transport() const;

  AudioSessionConfig config_;
  std::unique_ptr<AudioDataPlane> plane_;
  State state_ = State::Idle;
  std::optional<std::string> session_id_;
  std::optional<AudioStreamInfo> stream_info_;
  std::optional<std::string> peer_version_;
  AudioTransport transport_ = AudioTransport::TCP;
  bool udp_fallback_ = false;
  int next_cseq_ = 1;
  int listener_port_ = 0;
  std::optional<std::string> pending_cseq_;   // 本机发出、还没收到应答的 SETUP
  std::optional<std::int64_t> accepted_at_millis_;
  std::int64_t bytes_received_ = 0;
  std::int64_t focus_messages_ = 0;
  AudioSessionSummary summary_{};
};

} // namespace hicar7::dmsdp::audio
