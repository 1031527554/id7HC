// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/session/Layers.kt。
//
// 编排器看到的各层接口。正式实现（ProductionLayers）原样转给各层的会话对象；
// 单元测试换成假的层，只验证编排器的交接顺序与异常路径，不依赖各层内部的加密细节。
//
// 上游 auth、dmsdp、hisight 的输出类型可以直接构造、假层原样复用；nearby 的事件只能由它自己构造，
// 所以这里转成 NearbyOutput（与上游 NearbyOutput 一一对应）。
//
// **范围**：有线（+ 无线那套在 wireless_layers.*）。hisight（投屏）层**已移植** ✓（`src/hisight/`：
// rtsp / capabilities / video_depacketizer / uibc_encoder / access_unit ✓），生产实现在
// `ProductionLayers::hisight` 里构造真的 `hisight::HiSightReceiver` ✓；下面那个
// `UnavailableHiSightLayer` 只是**测试替身/兜底**（不再是被生产使用的路径 ✓）。
// 这里先把端口定下来，生产实现给出 UnavailableHiSightLayer：真被要求投屏时以
// Ended(ProjectionEnded) 结束，而不是假装成功。
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "auth/hicar_auth_session.h"
#include "auth/trust_store.h"
#include "common/bytes.h"
#include "dmsdp/dmsdp_session.h"
#include "nearby/nearby_action.h"

// 采集实现（麦克风的 ALSA 采集 ✓）：接口里只存指针，前向声明足够 ✓（避免把 media 头拖进来）
namespace hicar7::media {
class AlsaAudioCapture;
} // namespace hicar7::media
#include "nearby/nearby_session.h"
#include "session/receiver_config.h"
#include "session/session_types.h"

namespace hicar7::dmsdp::audio {
class AudioSession;
class AudioSink;
class PhoneAudioFocus;
} // namespace hicar7::dmsdp::audio

namespace hicar7::session {

using common::Bytes;

// ── nearby 的输出（Layers.kt:43-55）
struct NearbySend {
  Bytes bytes;
};
struct NearbyHandshakeCompleted {
  bool encrypted = false;
};
struct NearbyHandshakeTimedOut {};
struct NearbySocketRequest {
  int business_id = 0;
  int channel = 0;
  std::string tag;
  nearby::SocketRequested handle; // 原样交回 nearby 层
};
struct NearbyNote {
  std::string text;
};
using NearbyOutput = std::variant<NearbySend, NearbyHandshakeCompleted, NearbyHandshakeTimedOut,
                                  NearbySocketRequest, NearbyNote>;
using NearbyOutputs = std::vector<NearbyOutput>;

class NearbyLayer {
public:
  virtual ~NearbyLayer() = default;
  virtual const std::optional<std::int64_t>& next_tick_at_millis() const = 0;
  virtual NearbyOutputs start(std::int64_t now_millis) = 0;
  virtual NearbyOutputs feed(const std::uint8_t* data, std::size_t offset, std::size_t length) = 0;
  virtual NearbyOutputs on_tick(std::int64_t now_millis) = 0;
  virtual NearbyOutputs accept(const NearbySocketRequest& request, int port) = 0;
  virtual NearbyOutputs reject(const NearbySocketRequest& request) = 0;
};

class AuthLayer {
public:
  virtual ~AuthLayer() = default;
  virtual std::vector<auth::HiCarAuthAction> feed(const std::uint8_t* data, std::size_t offset,
                                                  std::size_t length) = 0;
  virtual std::vector<auth::HiCarAuthAction> on_connection_closed() = 0;
};

class DmsdpLayer {
public:
  virtual ~DmsdpLayer() = default;
  // 按值返回：DmsdpSession::next_tick_at_millis() 本来就是按值返回的（返回引用会悬垂）。
  virtual std::optional<std::int64_t> next_tick_at_millis() const = 0;
  virtual dmsdp::DmsdpOutputs feed(dmsdp::DmsdpChannel channel, const std::uint8_t* data,
                                   std::size_t offset, std::size_t length,
                                   std::int64_t now_millis) = 0;
  virtual dmsdp::DmsdpOutputs control_listener_ready(int port) = 0;
  virtual dmsdp::DmsdpOutputs on_connected(dmsdp::DmsdpChannel channel, std::int64_t now_millis) = 0;
  virtual dmsdp::DmsdpOutputs on_closed(dmsdp::DmsdpChannel channel, std::int64_t now_millis) = 0;
  virtual dmsdp::DmsdpOutputs on_datagram(const std::uint8_t* data, std::size_t offset,
                                          std::size_t length, std::int64_t now_millis) = 0;
  virtual dmsdp::DmsdpOutputs on_tick(std::int64_t now_millis) = 0;
  virtual dmsdp::DmsdpOutputs close() = 0;

  // ── 音频数据会话（M6b，docs/audio.md §7-9）。**都给了默认实现**：这样既有的测试替身
  // 不必为了新增接口而全部改写；生产实现（ProductionLayers）覆盖它们转发给 DmsdpSession。
  virtual dmsdp::DmsdpOutputs audio_listener_ready(int /*port*/, std::int64_t /*now_millis*/) {
    return {};
  }
  virtual dmsdp::DmsdpOutputs audio_connected(std::int64_t /*now_millis*/) { return {}; }
  virtual dmsdp::DmsdpOutputs audio_closed(std::int64_t /*now_millis*/) { return {}; }
  virtual void audio_feed(const std::uint8_t* /*data*/, std::size_t /*size*/, std::size_t /*offset*/,
                          std::size_t /*length*/) {}
  // 注入播放数据面用；没有音频能力的实现返回空指针。
  virtual dmsdp::audio::AudioSession* audio() { return nullptr; }
  // 把播放实现交给层：**由层用自己的会话密钥**建数据面（密钥不外泄到编排器）。默认不支持。
  virtual void set_audio_sink(dmsdp::audio::AudioSink* /*sink*/) {}
  // 现在就建数据面（协商结果与播放实现都齐了才成功）。返回 false = 没建（调用方如实记诊断）。
  virtual bool build_audio_plane() { return false; }
  // 手机焦点消息（module 4）：落到播放实现的每路增益/静音。默认什么都不做。
  virtual void apply_audio_focus(const dmsdp::audio::PhoneAudioFocus& /*focus*/) {}

  // ── 麦克风数据会话（与音频同构；**同样都给默认实现**，既有替身不必改写 ✓）
  // 生产流程：MicActionOutput.open_listener ⇒ 开监听 ⇒ mic_listener_ready(port) ⇒ 手机连入 ⇒
  // mic_connected ⇒ 采集到声音 ⇒ mic_send_audio（帧在动作里 ✓）；结束 ⇒ mic_closed/mic_close。
  virtual dmsdp::DmsdpOutputs mic_listener_ready(int /*port*/, std::int64_t /*now_millis*/) {
    return {};
  }
  virtual dmsdp::DmsdpOutputs mic_listener_failed(const std::string& /*reason*/) { return {}; }
  virtual dmsdp::DmsdpOutputs mic_connected(std::int64_t /*now_millis*/) { return {}; }
  virtual dmsdp::DmsdpOutputs mic_closed(std::int64_t /*now_millis*/) { return {}; }
  virtual dmsdp::DmsdpOutputs mic_close() { return {}; }
  virtual void mic_feed(const std::uint8_t* /*data*/, std::size_t /*size*/, std::size_t /*offset*/,
                        std::size_t /*length*/) {}
  virtual dmsdp::DmsdpOutputs mic_send_audio(std::int64_t /*now_millis*/, const std::uint8_t* /*data*/,
                                             std::size_t /*size*/, std::size_t /*offset*/,
                                             std::size_t /*length*/) {
    return {};
  }
  // 注入采集实现（麦克风）用；没有麦克风能力的实现返回空指针。
  virtual dmsdp::audio::MicSessionState* mic() { return nullptr; }
  virtual void set_mic_capture(hicar7::media::AlsaAudioCapture* /*capture*/) {}
};

// ── 投屏层的端口（HiSightOutput.kt / Layers.kt:100-112）。
// AccessUnit 的缓冲区复用规则随真正的 hisight 移植一起定；这里的视图只在回调期间有效。
struct AccessUnit {
  const std::uint8_t* data = nullptr;
  std::size_t size = 0;
  bool keyframe = false;
  std::optional<std::string> gap_before;
};

class VideoSink {
public:
  virtual ~VideoSink() = default;
  virtual void on_access_unit(const AccessUnit& unit) = 0;
};

enum class HiSightChannel { CONTROL, VIDEO, REMOTE_CONTROL };

struct HiSightSend {
  HiSightChannel channel = HiSightChannel::CONTROL;
  Bytes bytes;
};
struct HiSightConnect {
  HiSightChannel channel = HiSightChannel::VIDEO;
  int port = 0;
};
struct HiSightStreamNegotiated {
  int width = 0;
  int height = 0;
  int fps = 0;
  bool touch_input = false;
  bool key_input = false;
  bool text_input = false;
};
struct HiSightPlayAccepted {};
struct HiSightCloseAll {};
struct HiSightNote {
  std::string text;
};
struct HiSightEnded {
  std::string reason;
};
using HiSightOutput = std::variant<HiSightSend, HiSightConnect, HiSightStreamNegotiated,
                                   HiSightPlayAccepted, HiSightCloseAll, HiSightNote, HiSightEnded>;
using HiSightOutputs = std::vector<HiSightOutput>;

class HiSightLayer {
public:
  virtual ~HiSightLayer() = default;
  virtual HiSightOutputs start() = 0;
  virtual HiSightOutputs feed_control(const std::uint8_t* data, std::size_t offset, std::size_t length,
                                      std::int64_t wall_clock_millis) = 0;
  virtual HiSightOutputs on_control_closed() = 0;
  virtual HiSightOutputs on_video_connected() = 0;
  virtual HiSightOutputs on_remote_control_connected() = 0;
  virtual void feed_video(const std::uint8_t* data, std::size_t offset, std::size_t length) = 0;
  virtual HiSightOutputs on_video_closed() = 0;
  virtual void feed_remote_control(const std::uint8_t* data, std::size_t offset, std::size_t length) = 0;
  virtual HiSightOutputs on_remote_control_closed() = 0;
  // 界面输入 → 回控。**默认空实现**：还没实现回控的层直接忽略，而不是让调用方去判断类型
  // （编排器不需要知道具体是哪个层）。层自己决定"还没协商好就先丢掉"。
  virtual HiSightOutputs send_input(const HiSightInput& input) {
    (void)input;
    return {};
  }
  virtual HiSightOutputs release_inputs() { return {}; }
  virtual HiSightOutputs shutdown() = 0;
};

// ── 层的工厂（Layers.kt:28-41）
//
// 返回的层由 Layers 实现**持有**，必须活得比使用它的会话久（上游靠 GC，这里靠持有者把对象存住）；
// 编排器只借用，不释放。
class Layers {
public:
  virtual ~Layers() = default;
  virtual NearbyLayer* nearby() = 0;
  virtual AuthLayer* auth() = 0;
  virtual DmsdpLayer* dmsdp(const Bytes& session_key, const std::string& phone_ip,
                            const std::optional<std::string>& phone_version) = 0;
  virtual HiSightLayer* hisight(const Bytes& session_key, VideoSink& sink) = 0;
};

// nearby 层的正式适配：把 NearbyAction/NearbyEvent 转成 NearbyOutput（Layers.kt:178-203）。
class NearbyAdapter : public NearbyLayer {
public:
  explicit NearbyAdapter(nearby::NearbySession session) : session_(std::move(session)) {}

  const std::optional<std::int64_t>& next_tick_at_millis() const override {
    return session_.next_tick_at_millis();
  }
  NearbyOutputs start(std::int64_t now_millis) override;
  NearbyOutputs feed(const std::uint8_t* data, std::size_t offset, std::size_t length) override;
  NearbyOutputs on_tick(std::int64_t now_millis) override;
  NearbyOutputs accept(const NearbySocketRequest& request, int port) override;
  NearbyOutputs reject(const NearbySocketRequest& request) override;

private:
  static NearbyOutputs convert(const nearby::NearbyActions& actions);
  nearby::NearbySession session_;
};

// hisight 的**兜底/测试替身**：任何进入投屏的请求都以 Ended 结束（诚实失败，不假装成功）。
// 生产路径**不用它** ✓ —— `ProductionLayers::hisight` 建的是真的 `HiSightReceiver` ✓。
class UnavailableHiSightLayer : public HiSightLayer {
public:
  HiSightOutputs start() override;
  HiSightOutputs feed_control(const std::uint8_t*, std::size_t, std::size_t, std::int64_t) override {
    return {};
  }
  HiSightOutputs on_control_closed() override { return {}; }
  HiSightOutputs on_video_connected() override { return {}; }
  HiSightOutputs on_remote_control_connected() override { return {}; }
  void feed_video(const std::uint8_t*, std::size_t, std::size_t) override {}
  HiSightOutputs on_video_closed() override { return {}; }
  void feed_remote_control(const std::uint8_t*, std::size_t, std::size_t) override {}
  HiSightOutputs on_remote_control_closed() override { return {}; }
  HiSightOutputs shutdown() override { return {}; }

  static const char* reason() { return "投屏层不可用（这是兜底实现；生产用真的 HiSightReceiver）"; }
};

// 正式实现：按 ReceiverConfig 创建各层的会话对象（Layers.kt:115-175）。
// dmsdp 层用的是 common::RandomSource（common/aes_ctr.h），auth 层用的是 auth::RandomSource
// （auth/random.h）——两个同名不同命名空间的接口。这里做一个转发桥，注入的随机源两边共用同一份序列。
class RandomBridge : public common::RandomSource {
public:
  explicit RandomBridge(auth::RandomSource& inner) : inner_(&inner) {}
  void next_bytes(std::uint8_t* out, std::size_t count) override { inner_->next_bytes(out, count); }

private:
  auth::RandomSource* inner_;
};

class ProductionLayers : public Layers {
public:
  explicit ProductionLayers(const ReceiverConfig& config)
      : config_(&config), hisight_random_(config.random()) {}

  NearbyLayer* nearby() override;
  AuthLayer* auth() override;
  DmsdpLayer* dmsdp(const Bytes& session_key, const std::string& phone_ip,
                    const std::optional<std::string>& phone_version) override;
  HiSightLayer* hisight(const Bytes& session_key, VideoSink& sink) override;

  // 音频播放实现（车上 = ALSA；可空 = 不做音频，如实记诊断）
  void set_audio_sink(dmsdp::audio::AudioSink* sink) { audio_sink_ = sink; }
  // 麦克风采集实现（可为空 ✓）：与音频 sink 同路数 —— 先存下，建 DMSDP 层时注入 ✓
  void set_mic_capture(hicar7::media::AlsaAudioCapture* capture) { mic_capture_ = capture; }
  // 摘要用：最近一次建过的 DMSDP 层的麦克风状态机（还没建层时返回空指针 ✓）。
  // 与音频字段同风格 —— 让"上车哑了"这类问题一眼查得出 ✓。
  dmsdp::audio::MicSessionState* mic_state() {
    if (dmsdp_layers_.empty()) return nullptr;
    return dmsdp_layers_.back()->mic();
  }

private:
  const ReceiverConfig* config_;
  hicar7::media::AlsaAudioCapture* mic_capture_ = nullptr;
  RandomBridge hisight_random_;
  dmsdp::audio::AudioSink* audio_sink_ = nullptr;
  std::vector<std::unique_ptr<NearbyLayer>> nearby_layers_;
  std::vector<std::unique_ptr<AuthLayer>> auth_layers_;
  std::vector<std::unique_ptr<DmsdpLayer>> dmsdp_layers_;
  std::vector<std::unique_ptr<HiSightLayer>> hisight_layers_;
};

} // namespace hicar7::session
