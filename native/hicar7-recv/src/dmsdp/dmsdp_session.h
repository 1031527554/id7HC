// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/dmsdp/DmsdpSession.kt（**最小可测切片**）。
//
// DMSDP 设备会话：认证之后、投屏之前的那一层。一个对象对应一次手机连接。
//
// 本类不碰 socket、线程和定时器：收到的字节用 feed / on_datagram 喂进来，要发的字节和需要调用方做的事
// 以 DmsdpAction 返回，协议事件以 DmsdpEvent 返回，二者按产生顺序混排在同一个列表里。时间一律由参数
// now_millis（单调毫秒）给出。不是线程安全的，所有调用要在同一个线程里串行。
//
// 本切片覆盖：
//   1. 业务 20 首轮协商 → 输出 OpenControlListener → control_listener_ready(port) 回协商应答（可重复）；
//   2. 控制连接建立 → 明文 OPTIONS；
//   3. 手机明文选择加密 → 先明文回 200，再切 AES-128-CTR，并按选择启动 TCP/UDP 保活
//      （UDP 时输出 OpenKeepAliveSocket）；
//   4. 加密控制连接上的时间同步（回只含 CSeq 的 200，值原样交出）、保活、认不出的载荷；
//   5. **设备消息分派**（module 3：101/102/103/104/105，含"104 请求 → 回 102"）与
//      **显示端口通告**（module 5 的 101，端口必须精确匹配）；
//   6. on_tick 推进保活、on_closed 收尾（控制连接关闭后不再产生保活）。
//
// 本切片**未覆盖**（见 docs/dmsdp.md）：麦克风/文件分享（麦克风按手机的编码与传输、文件分享的管理消息
// 都属那些切片），因此它们的动作与事件也没进 DmsdpOutput。
//
// 音频数据会话（M6b）**已接入**：内部持有一个 `audio::AudioSession`，加密控制连接上 `ServiceID=speaker1`
// 的消息会被路由给它，其决定以 `AudioActionOutput` 带出（SendText/StartListener/StopListener/
// DataPlaneReady/Note）。开监听、写控制连接、建数据面这些 I/O 仍由调用方做（见 docs/audio.md §7-8）。
//
// 出错规则（与上游一致）：业务 20 或控制连接的数据格式不对时抛 MalformedMessage，之后这个对象作废
// （failed），再喂数据抛 StateError；格式正确但本层没实现的消息只出事件，不应答、不中断会话。
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "common/aes_ctr.h"
#include "common/bytes.h"
#include "dmsdp/audio/audio_session.h"
#include "dmsdp/device_message_handler.h"
#include "dmsdp/dmsdp_config.h"
#include "dmsdp/dmsdp_output.h"
#include "dmsdp/framing.h"
#include "dmsdp/keep_alive.h"

namespace hicar7::dmsdp {

class DmsdpSession {
public:
  // session_key 必须是认证层给的 16 字节会话密钥（AesCtr 会校验长度）。
  DmsdpSession(DmsdpConfig config, common::Bytes session_key, common::RandomSource& random);

  DmsdpSession(const DmsdpSession&) = delete;
  DmsdpSession& operator=(const DmsdpSession&) = delete;

  // 喂入 channel 上收到的一段字节（半包、粘包都可以）。
  DmsdpOutputs feed(DmsdpChannel channel, const std::uint8_t* data, std::size_t size,
                    std::size_t offset, std::size_t length, std::int64_t now_millis);
  DmsdpOutputs feed(DmsdpChannel channel, const common::Bytes& data, std::int64_t now_millis) {
    return feed(channel, data.data(), data.size(), 0, data.size(), now_millis);
  }

  // 控制监听已就绪：返回对首轮协商的应答（写到业务 20 连接）。之后重复的协商用同一端口自动应答。
  DmsdpOutputs control_listener_ready(int port);

  // channel 的连接已建立。控制连接建立后返回明文 OPTIONS。
  DmsdpOutputs on_connected(DmsdpChannel channel, std::int64_t now_millis);

  // channel 的连接已被对端关闭（EOF）或出错断开。留下半帧时抛 MalformedMessage。
  DmsdpOutputs on_closed(DmsdpChannel channel, std::int64_t now_millis);

  // UDP 保活 socket 收到一个数据报。格式不对抛 MalformedMessage（不计存活），但会话不作废。
  DmsdpOutputs on_datagram(const std::uint8_t* data, std::size_t size, std::size_t offset,
                           std::size_t length, std::int64_t now_millis);
  DmsdpOutputs on_datagram(const common::Bytes& data, std::int64_t now_millis) {
    return on_datagram(data.data(), data.size(), 0, data.size(), now_millis);
  }

  // 推进定时任务（保活）。可以早调、晚调；晚了也只执行一轮，不追补。
  DmsdpOutputs on_tick(std::int64_t now_millis);

  // 在加密的控制连接上发一条设备消息（`$` 记录）。data 不含 11 字节记录头，长度 1～65508。
  DmsdpOutputs send_device_data(std::uint32_t module, std::int32_t type, const common::Bytes& data);

  // ── 音频数据会话（M6b，docs/audio.md §7-8）
  // 手机触发（加密控制连接上 ServiceID=speaker1 的消息）会被路由给内部的 AudioSession，
  // 其决定以 `AudioActionOutput` 带出由调用方做 I/O：SendText → 写控制连接；StartListener →
  // 开数据端口，开好后调 audio_listener_ready(port)；DataPlaneReady → 平台建数据面并开始 feed。
  DmsdpOutputs audio_listener_ready(int port, std::int64_t now_millis);
  DmsdpOutputs audio_listener_failed(const std::string& reason);
  DmsdpOutputs audio_connected(std::int64_t now_millis);
  DmsdpOutputs audio_closed(std::int64_t now_millis);
  // 数据连接上收到的字节（连接建立后由平台转发）。
  void audio_feed(const std::uint8_t* data, std::size_t size, std::size_t offset, std::size_t length);
  // 平台用它注入数据面（拆包器 + 播放）与读协商结果；密钥与播放实现都不进本层。
  audio::AudioSession& audio() { return audio_; }
  const audio::AudioSession& audio() const { return audio_; }

  // ── 麦克风数据会话（与音频那套同构：会话不做 I/O ✓，动作透传给调用方 ✓）
  // 平台流程：收到 OpenMicListener（MicActionOutput.open_listener ✓）⇒ 开监听 ⇒ mic_listener_ready(port)
  // ⇒ 手机连入 ⇒ mic_connected ⇒ 采到声音 ⇒ mic_send_audio（帧在 MicActionOutput.frames 里 ✓）；
  // 结束 ⇒ mic_close。
  DmsdpOutputs mic_listener_ready(int port, std::int64_t now_millis);
  DmsdpOutputs mic_listener_failed(const std::string& reason);
  DmsdpOutputs mic_connected(std::int64_t now_millis);
  DmsdpOutputs mic_closed(std::int64_t now_millis);
  DmsdpOutputs mic_close();
  /** 数据连接上收到的字节（麦克风连接上不该有数据；状态机只记一笔 ✓）。 */
  void mic_feed(const std::uint8_t* data, std::size_t size, std::size_t offset, std::size_t length);
  /** 送一块采集到的声音（PCM/AAC 由这次会话的参数决定 ✓）；帧从**返回的动作**里取 ✓。 */
  DmsdpOutputs mic_send_audio(std::int64_t now_millis, const std::uint8_t* data, std::size_t size,
                              std::size_t offset, std::size_t length);
  audio::MicSessionState& mic() { return mic_; }
  const audio::MicSessionState& mic() const { return mic_; }

  // 结束会话：之后不再产生输出。连接由调用方关闭。
  DmsdpOutputs close();

  // 下一次希望被 on_tick 调用的时间；nullopt 表示目前没有定时任务（含已作废/已关闭）。
  std::optional<std::int64_t> next_tick_at_millis() const;

  bool is_encrypted() const { return control_state_ == ControlState::ENCRYPTED; }
  bool failed() const { return failed_; }
  bool closed() const { return closed_; }

private:
  enum class ControlState { NOT_CONNECTED, PLAINTEXT, ENCRYPTED, CLOSED };

  static constexpr int UNRECOGNIZED_REPORTED = 3;
  static constexpr int UNRECOGNIZED_REPORT_EVERY = 100;

  void check_usable() const;
  void check_range(std::size_t size, std::size_t offset, std::size_t length) const;
  // 协议错误之后把会话标记为作废并清掉定时任务（对应上游 fatalOnError）。
  void mark_failed();

  void feed_session(const std::uint8_t* data, std::size_t size, std::size_t offset,
                    std::size_t length, DmsdpOutputs& out);
  void feed_control(const std::uint8_t* data, std::size_t size, std::size_t offset,
                    std::size_t length, std::int64_t now_millis, DmsdpOutputs& out);
  void on_plain_payload(const Bytes& payload, std::int64_t now_millis, DmsdpOutputs& out);
  void on_crypto_selection(const DmsdpMessage& message, std::int64_t now_millis, DmsdpOutputs& out);
  void on_encrypted_payload(const Bytes& payload, std::int64_t now_millis, DmsdpOutputs& out);
  void on_device_record(const DeviceRecord& record, DmsdpOutputs& out);

  void send_request(const std::string& method, const std::vector<DmsdpMessage::Header>& headers,
                    DmsdpOutputs& out);
  void send_text(const Bytes& text, DmsdpOutputs& out);
  void send_record(std::uint32_t module, std::int32_t type, const Bytes& data, DmsdpOutputs& out);
  std::vector<DmsdpMessage::Header> options_headers() const;

  bool is_keep_alive_request(const DmsdpMessage& message) const;
  bool is_time_sync_request(const DmsdpMessage& message) const;
  void remember_phone_time(const DmsdpMessage& message, std::int64_t now_millis);
  void report_unrecognized(const Bytes& payload, DmsdpOutputs& out);
  /** 把麦克风动作透传出去（空动作不发，避免噪声 ✓）。 */
  void mic_emit(const audio::MicActions& actions, DmsdpOutputs& out);

  DmsdpConfig config_;
  DeviceMessageHandler devices_;
  common::AesCtr cipher_;
  common::RandomSource& random_;

  SessionFrameDecoder session_decoder_;
  ControlFrameDecoder control_decoder_;

  int control_port_ = 0;
  int pending_negotiations_ = 0;
  bool listener_requested_ = false;

  ControlState control_state_ = ControlState::NOT_CONNECTED;
  int next_cseq_ = 1;
  std::optional<TcpKeepAlive> tcp_keep_alive_;
  std::optional<UdpKeepAlive> udp_keep_alive_;

  std::int64_t last_now_millis_ = 0;
  std::optional<std::int64_t> phone_time_us_;
  std::int64_t phone_time_at_millis_ = 0;
  int unrecognized_payloads_ = 0;

  bool failed_ = false;
  bool closed_ = false;
  // 声明在最后：构造顺序上它依赖 config_（用 config_ 里的扬声器声明定编码）。
  audio::AudioSession audio_;
  // 同样依赖前面的成员（密钥、随机源、CSeq 计数器、手机时钟）⇒ 必须声明在它们之后 ✓。
  audio::MicSessionState mic_;
};

} // namespace hicar7::dmsdp
