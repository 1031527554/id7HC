// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/hisight/HiSightReceiver.kt。
//
// 一次 HiSight 投屏会话的纯协议逻辑：不持有连接、线程或定时器。调用方负责建连和收发，
// 把收到的字节喂进来，并按返回的动作/事件依次执行。**实现 session::HiSightLayer 端口**，
// 因此可以直接替换 session::UnavailableHiSightLayer 接进编排器（见 docs/hisight-control.md）。
//
// 流程（三条连接都由车机主动连到手机）：
// 1. 连上控制连接后调用 start()，把返回的明文 ANNOUNCE 发出去。
// 2. 控制连接上收到的字节交给 feed_control()。手机的 ANNOUNCE 选定加密后，后续每帧都是 AES-CTR；
//    OPTIONS、能力查询（GET_PARAMETER）、能力选择与 SETUP 触发（SET_PARAMETER）都在这里应答。
// 3. SETUP 应答到达时返回 StreamNegotiated 与 Connect：连视频端口，手机给了回控端口也要连。
//    各自连上后调用 on_video_connected()/on_remote_control_connected()，都就绪后才发 PLAY。
// 4. 视频连接收到的字节交给 feed_video()，每解出一帧就同步回调 VideoSink。
// 5. 触摸、按键用 send_input() 编码，返回的字节写到回控连接。
// 6. 结束：本机调用 shutdown()；手机要求结束或某条连接被关闭时对应方法返回收尾动作。
//
// 对端数据不合法抛 common::MalformedMessage：会话进入失败状态，之后应调用 shutdown() 收尾
// （会尽量发出 TEARDOWN）。同一次 feed_control 里、出错之前已经生成的应答不会丢，会排在
// shutdown() 返回列表的最前面，保证线上顺序与逐帧发送时一致。
//
// 线程：控制相关方法、视频方法、输入方法可以分别在不同线程调用，内部各有锁；同一组方法要串行调用。
// 视频回调在 feed_video 的线程上执行，回调里不要阻塞等待其他会话方法。
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "common/aes_ctr.h"
#include "common/bytes.h"
#include "hisight/capabilities.h"
#include "hisight/control_framing.h"
#include "hisight/hisight_config.h"
#include "hisight/input.h"
#include "hisight/rtsp.h"
#include "hisight/uibc_encoder.h"
#include "hisight/video_depacketizer.h"
#include "session/layers.h"

namespace hicar7::hisight {

class HiSightReceiver : public session::HiSightLayer {
public:
  static constexpr int NO_PORT = -1;

  // session_key 必须 16 字节（否则抛 RangeError）。utc_offset_minutes 用于 Date 头（上游取系统时区）。
  HiSightReceiver(common::Bytes session_key, const HiSightConfig& config, common::RandomSource& random,
                  session::VideoSink& video_sink, int utc_offset_minutes = 0);

  // ── session::HiSightLayer
  session::HiSightOutputs start() override;
  session::HiSightOutputs feed_control(const std::uint8_t* data, std::size_t offset,
                                       std::size_t length, std::int64_t wall_clock_millis) override;
  session::HiSightOutputs on_control_closed() override;
  session::HiSightOutputs on_video_connected() override;
  session::HiSightOutputs on_remote_control_connected() override;
  void feed_video(const std::uint8_t* data, std::size_t offset, std::size_t length) override;
  session::HiSightOutputs on_video_closed() override;
  void feed_remote_control(const std::uint8_t* data, std::size_t offset, std::size_t length) override;
  session::HiSightOutputs on_remote_control_closed() override;
  session::HiSightOutputs shutdown() override;

  // ── 输入（端口里没有这两个方法，调用方拿到具体类型时可用；回控连接未就绪时返回空）
  session::HiSightOutputs send_input(const Input& input);
  session::HiSightOutputs release_inputs() override;

  // 界面输入（session::HiSightLayer）：坐标已归一化到 0..1，这里按协商出的宽高换算成像素。
  //    还没协商出画面尺寸或回控通道没连上时**丢掉**（返回空），不报错。
  //    using：上面那个 `send_input(const Input&)` 会隐藏基类的同名重载（-Woverloaded-virtual）
  using session::HiSightLayer::send_input;
  session::HiSightOutputs send_input(const session::HiSightInput& input) override;

  bool ended() const { return ended_; }
  bool failed() const { return failed_; }
  bool crypto_ready() const { return crypto_ready_; }
  const std::optional<MediaSetup>& setup() const { return setup_; }

  // 结束原因文案（拼进 session 的"投屏结束（…）"里）。
  static const char* reason_text(int reason);

private:
  enum class Pending { kAnnounce, kOptions, kSetup, kPlay };

  session::HiSightOutput send_control(const std::string& text);
  void handle(const RtspMessage& message, session::HiSightOutputs* out, std::int64_t wall_clock_millis);
  void handle_response(const RtspMessage& message, session::HiSightOutputs* out);
  void handle_announce(const RtspMessage& message, session::HiSightOutputs* out,
                       std::int64_t wall_clock_millis);
  void handle_options(const RtspMessage& message, session::HiSightOutputs* out,
                      std::int64_t wall_clock_millis);
  void handle_get_parameter(const RtspMessage& message, session::HiSightOutputs* out);
  void handle_set_parameter(const RtspMessage& message, session::HiSightOutputs* out,
                            std::int64_t wall_clock_millis);
  void handle_setup_response(const RtspMessage& message, session::HiSightOutputs* out);
  session::HiSightOutputs maybe_play();
  void terminate(int reason, session::HiSightOutputs* out, bool send_teardown, bool release_inputs);
  void require_negotiation_ready(const RtspMessage& message, session::HiSightOutputs* out);
  std::string date(std::int64_t wall_clock_millis) const;
  int next_cseq() { return ++last_cseq_; }
  session::HiSightOutputs take_carry_over();
  void on_access_unit(const AccessUnit& unit);

  common::Bytes key_;
  const HiSightConfig* config_;
  common::RandomSource* random_;
  session::VideoSink* video_sink_;
  int utc_offset_minutes_ = 0;

  // 控制连接（control_mutex_）
  std::mutex control_mutex_;
  common::AesCtr control_cipher_;
  ControlFrameDecoder decoder_;
  Capabilities capabilities_;
  std::map<int, Pending> pending_;
  session::HiSightOutputs carry_over_;
  bool started_ = false;
  bool crypto_ready_ = false;
  bool options_received_ = false;
  bool content_type_noted_ = false;
  bool options_skip_noted_ = false;
  int last_cseq_ = 0;
  std::optional<MediaSetup> setup_;
  bool video_connected_ = false;
  bool remote_connected_ = false;
  bool play_requested_ = false;
  bool control_eof_ = false;
  bool failed_ = false;
  bool ended_ = false;

  // 视频连接（video_mutex_）
  std::mutex video_mutex_;
  VideoDepacketizer video_;

  // 回控连接（input_mutex_；加锁顺序只能是 control_mutex_ → input_mutex_）
  std::mutex input_mutex_;
  std::optional<UibcEncoder> encoder_;
  bool remote_open_ = false;
  // UibcEncoder 只借用指向源设备类型的指针：这里存住它（构造 SETUP 结果时赋值）。
  std::optional<int> source_device_type_storage_;
};

} // namespace hicar7::hisight
