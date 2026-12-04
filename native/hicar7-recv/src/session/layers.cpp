// SPDX-License-Identifier: GPL-3.0-only
#include "session/layers.h"

#include "media/alsa_audio_capture.h"   // 采集循环要调用 read_frames ✓（头里只前向声明 ✓）

#include "dmsdp/audio/audio_data_plane.h"
#include "dmsdp/audio/audio_focus.h"

#include <string>
#include <utility>

#include "auth/accessory_authenticator.h"
#include "hisight/hisight_config.h"
#include "hisight/hisight_receiver.h"

namespace hicar7::session {

// ── NearbyAdapter

NearbyOutputs NearbyAdapter::convert(const nearby::NearbyActions& actions) {
  NearbyOutputs out;
  out.reserve(actions.size());
  for (const nearby::NearbyAction& action : actions) {
    if (const auto* send = std::get_if<nearby::SendAction>(&action)) {
      out.push_back(NearbySend{send->frame});
    } else if (const auto* completed = std::get_if<nearby::HandshakeCompleted>(&action)) {
      out.push_back(NearbyHandshakeCompleted{completed->encrypted});
    } else if (std::holds_alternative<nearby::HandshakeTimedOut>(action)) {
      out.push_back(NearbyHandshakeTimedOut{});
    } else if (const auto* request = std::get_if<nearby::SocketRequested>(&action)) {
      out.push_back(NearbySocketRequest{request->business_id, request->channel, request->tag,
                                        *request});
    } else {
      // 其余事件（对端蓝牙地址、自动拒绝、未处理条目、丢弃的数据）的 to_string 都不含设备标识。
      out.push_back(NearbyNote{nearby::to_string(action)});
    }
  }
  return out;
}

NearbyOutputs NearbyAdapter::start(std::int64_t now_millis) { return convert(session_.start(now_millis)); }

NearbyOutputs NearbyAdapter::feed(const std::uint8_t* data, std::size_t offset, std::size_t length) {
  // 本仓库的 feed 形如 (data, size, offset, length)：size 是缓冲区长度，window 是 (offset,length)。
  return convert(session_.feed(data, offset + length, offset, length));
}

NearbyOutputs NearbyAdapter::on_tick(std::int64_t now_millis) {
  return convert(session_.on_tick(now_millis));
}

NearbyOutputs NearbyAdapter::accept(const NearbySocketRequest& request, int port) {
  return convert(session_.accept_socket(request.handle, port));
}

NearbyOutputs NearbyAdapter::reject(const NearbySocketRequest& request) {
  return convert(session_.reject_socket(request.handle));
}

// ── hisight 的诚实兜底（生产路径用真实现 ✓，见 ProductionLayers::hisight）

HiSightOutputs UnavailableHiSightLayer::start() {
  return HiSightOutputs{HiSightEnded{reason()}};
}

// ── 正式实现

namespace {

// 认证层：把 HiCarAuthSession 的两个入口原样转出来（Layers.kt:124-132）。
class ProductionAuthLayer : public AuthLayer {
public:
  ProductionAuthLayer(auth::HiCarAuthConfig config, auth::AccessoryAuthenticatorFactory factory,
                      auth::RandomSource& random,
                      std::vector<std::pair<std::string, std::string>> device_info)
      : session_(std::move(config), std::move(factory), random,
                 [info = std::move(device_info)](const auth::PhoneHandshake&) { return info; }) {}

  std::vector<auth::HiCarAuthAction> feed(const std::uint8_t* data, std::size_t offset,
                                          std::size_t length) override {
    return session_.feed(data, offset, length);
  }
  std::vector<auth::HiCarAuthAction> on_connection_closed() override {
    return session_.on_connection_closed();
  }

private:
  auth::HiCarAuthSession session_;
};

class ProductionDmsdpLayer : public DmsdpLayer {
public:
  ProductionDmsdpLayer(dmsdp::DmsdpConfig config, const Bytes& session_key,
                       auth::RandomSource& random, dmsdp::audio::AudioSink* audio_sink)
      : bridge_(random), audio_cipher_(session_key),
        session_(std::move(config), session_key, bridge_), audio_sink_(audio_sink) {}

  std::optional<std::int64_t> next_tick_at_millis() const override {
    std::optional<std::int64_t> next = session_.next_tick_at_millis();
    /* 推流中还要按 **20ms** 的节拍醒来取麦克风声音 ✓（否则 runner 不一定会调 on_tick ✗）。
       注意这里不能调非 const 的 mic() ✓ ⇒ 用成员 bool 记"是否在推流" ✓。 */
    if (mic_streaming_ && mic_next_at_millis_.has_value()) {
      if (!next.has_value() || *mic_next_at_millis_ < *next) next = mic_next_at_millis_;
    }
    return next;
  }
  dmsdp::DmsdpOutputs feed(dmsdp::DmsdpChannel channel, const std::uint8_t* data,
                           std::size_t offset, std::size_t length,
                           std::int64_t now_millis) override {
    return session_.feed(channel, data, offset + length, offset, length, now_millis);
  }
  dmsdp::DmsdpOutputs control_listener_ready(int port) override {
    return session_.control_listener_ready(port);
  }
  dmsdp::DmsdpOutputs on_connected(dmsdp::DmsdpChannel channel, std::int64_t now_millis) override {
    return session_.on_connected(channel, now_millis);
  }
  dmsdp::DmsdpOutputs on_closed(dmsdp::DmsdpChannel channel, std::int64_t now_millis) override {
    return session_.on_closed(channel, now_millis);
  }
  dmsdp::DmsdpOutputs on_datagram(const std::uint8_t* data, std::size_t offset, std::size_t length,
                                  std::int64_t now_millis) override {
    return session_.on_datagram(data, offset + length, offset, length, now_millis);
  }
  dmsdp::DmsdpOutputs on_tick(std::int64_t now_millis) override {
    dmsdp::DmsdpOutputs out = session_.on_tick(now_millis);
    mic_pump(now_millis, out);      // 借 runner 的节拍取麦克风声音 ✓
    return out;
  }
  dmsdp::DmsdpOutputs close() override { return session_.close(); }

  // 音频数据会话（M6b）：转发给会话状态机
  dmsdp::DmsdpOutputs audio_listener_ready(int port, std::int64_t now_millis) override {
    return session_.audio_listener_ready(port, now_millis);
  }
  dmsdp::DmsdpOutputs audio_connected(std::int64_t now_millis) override {
    return session_.audio_connected(now_millis);
  }
  dmsdp::DmsdpOutputs audio_closed(std::int64_t now_millis) override {
    return session_.audio_closed(now_millis);
  }
  void audio_feed(const std::uint8_t* data, std::size_t size, std::size_t offset,
                  std::size_t length) override {
    session_.audio_feed(data, size, offset, length);
  }
  dmsdp::audio::AudioSession* audio() override { return &session_.audio(); }
  void set_audio_sink(dmsdp::audio::AudioSink* sink) override { audio_sink_ = sink; }
  bool build_audio_plane() override {
    if (audio_sink_ == nullptr) return false;                   // 没配播放实现
    const std::optional<dmsdp::audio::AudioStreamInfo>& info = session_.audio().negotiated();
    if (!info.has_value()) return false;                        // 还没协商出参数
    session_.audio().set_data_plane(
        dmsdp::audio::make_audio_plane(audio_cipher_, *info, *audio_sink_));
    return true;
  }
  void apply_audio_focus(const dmsdp::audio::PhoneAudioFocus& focus) override {
    if (audio_sink_ != nullptr) audio_sink_->on_focus(focus);
  }

  // 麦克风数据会话：转发给会话状态机 ✓（采集实现在平台侧注入）
  dmsdp::DmsdpOutputs mic_listener_ready(int port, std::int64_t now_millis) override {
    return session_.mic_listener_ready(port, now_millis);
  }
  dmsdp::DmsdpOutputs mic_listener_failed(const std::string& reason) override {
    return session_.mic_listener_failed(reason);
  }
  dmsdp::DmsdpOutputs mic_connected(std::int64_t now_millis) override {
    return session_.mic_connected(now_millis);
  }
  dmsdp::DmsdpOutputs mic_closed(std::int64_t now_millis) override {
    return session_.mic_closed(now_millis);
  }
  dmsdp::DmsdpOutputs mic_close() override { return session_.mic_close(); }
  void mic_feed(const std::uint8_t* data, std::size_t size, std::size_t offset,
                std::size_t length) override {
    session_.mic_feed(data, size, offset, length);
  }
  dmsdp::DmsdpOutputs mic_send_audio(std::int64_t now_millis, const std::uint8_t* data,
                                     std::size_t size, std::size_t offset,
                                     std::size_t length) override {
    return session_.mic_send_audio(now_millis, data, size, offset, length);
  }
  dmsdp::audio::MicSessionState* mic() override { return &session_.mic(); }
  void set_mic_capture(hicar7::media::AlsaAudioCapture* capture) override {
    mic_capture_ = capture;
  }

  /** 采集一拍：推流中就从 ALSA 读一块（20ms ✓）并交给状态机打包 ⇒ 帧随输出写出 ✓。
      读不到（0 = 这次没数据，含 xrun 恢复 ✓；-1 = 出错，原因在采集侧 ✓）就什么都不做 ✓。 */
  void mic_pump(std::int64_t now_millis, dmsdp::DmsdpOutputs& out) {
    if (mic_capture_ == nullptr) return;
    dmsdp::audio::MicSessionState& mic = session_.mic();
    if (mic.state() != dmsdp::audio::MicSessionState::State::kStreaming) {
      mic_streaming_ = false;
      return;
    }
    if (!mic.parameters().has_value()) return;
    const int frame_bytes = mic.parameters()->frame_bytes();
    const int chunk_bytes = mic.parameters()->chunk_bytes();   // 20ms 一块 ✓
    if (frame_bytes <= 0 || chunk_bytes <= 0) return;
    const std::size_t frames = static_cast<std::size_t>(chunk_bytes / frame_bytes);
    if (frames == 0) return;
    mic_streaming_ = true;
    mic_next_at_millis_ = now_millis + 20;                    // 下一次 20ms 后再来 ✓
    std::vector<std::uint8_t> buffer(static_cast<std::size_t>(chunk_bytes));
    const long got = mic_capture_->read_frames(buffer.data(), frames);
    if (got <= 0) return;
    const std::size_t bytes = static_cast<std::size_t>(got) * static_cast<std::size_t>(frame_bytes);
    for (dmsdp::DmsdpOutput& item :
         session_.mic_send_audio(now_millis, buffer.data(), buffer.size(), 0, bytes)) {
      out.push_back(std::move(item));
    }
  }

private:
  RandomBridge bridge_;
  /* 音频数据连接用的是**同一个会话密钥**（上游 SpeakerSession 收的就是 DmsdpSession 的 cipher，
     见 docs/audio.md §10）；AesCtr::transform 是 const 且逐帧带 IV，所以新建实例与共用实例等价，
     而新建实例避免了共享计数器状态。 */
  common::AesCtr audio_cipher_;
  dmsdp::DmsdpSession session_;
  dmsdp::audio::AudioSink* audio_sink_ = nullptr;
  // 麦克风采集实现（平台注入 ✓）；本层只记住它，采集循环由平台侧驱动 ✓
  hicar7::media::AlsaAudioCapture* mic_capture_ = nullptr;
  /** 下一次取声音的时刻（推流中才有值 ✓）；`next_tick_at_millis` 是 const ⇒ 用成员记 ✓ */
  std::optional<std::int64_t> mic_next_at_millis_;
  bool mic_streaming_ = false;
};

} // namespace

NearbyLayer* ProductionLayers::nearby() {
  nearby::NearbySession session(config_->identity().host(), config_->identity().nearby_keys(),
                                config_->bluetooth_or_null(), config_->random());
  nearby_layers_.push_back(std::unique_ptr<NearbyLayer>(new NearbyAdapter(std::move(session))));
  return nearby_layers_.back().get();
}

AuthLayer* ProductionLayers::auth() {
  const auth::AccessoryAuthenticatorFactory factory =
      auth::KotlinAccessoryAuthenticator::factory(config_->trust_store(), config_->random());
  auth_layers_.push_back(std::unique_ptr<AuthLayer>(new ProductionAuthLayer(
      config_->auth_config(), factory, config_->random(), config_->auth_device_info())));
  return auth_layers_.back().get();
}

DmsdpLayer* ProductionLayers::dmsdp(const Bytes& session_key, const std::string& phone_ip,
                                    const std::optional<std::string>& phone_version) {
  dmsdp_layers_.push_back(std::unique_ptr<DmsdpLayer>(new ProductionDmsdpLayer(
      config_->dmsdp_config(phone_ip, phone_version), session_key, config_->random(),
      audio_sink_)));
  /* 麦克风采集注入这次建的 DMSDP 层 ✓（声明与否在 ReceiverConfig 侧决定 ✓） */
  dmsdp_layers_.back()->set_mic_capture(mic_capture_);
  return dmsdp_layers_.back().get();
}

HiSightLayer* ProductionLayers::hisight(const Bytes& session_key, VideoSink& sink) {
  // 投屏层的配置：屏幕尺寸来自车机显示的配置；**请求的视频尺寸按设计文档从 720p30 起步**
  // （M3 实测出硬解上限与稳定帧率后再调，见 docs/media-input-path.md §2.4）。
  const DisplaySettings& display = config_->display();
  /* 请求的视频流：**就用屏幕参数**（默认 1280×720@30；`--video 1920 720 60` 直接生效 ✓）。
     以前这里硬编码封顶 1280×720@30 ✗ ⇒ 命令行设了也没用 ✗（2026-12-02 修）。 */
  const VideoRequest video = video_request_for(display);
  const int video_width = video.width;
  const int video_height = video.height;
  const int video_fps = video.fps;
  const hisight::HiSightConfig hisight_config(display.width, display.height, video_width, video_height,
                                              video_fps, display.dpi, display.gop, display.bitrate,
                                              config_->touch_input(), config_->key_input(),
                                              config_->media_key_input(),
                                              /*text_input=*/false);
  // utc_offset_minutes：Date 头用；车机时区还没接进来，先按 UTC（0），车机侧实测时再取。
  hisight_layers_.push_back(std::unique_ptr<HiSightLayer>(new hisight::HiSightReceiver(
      session_key, hisight_config, hisight_random_, sink, /*utc_offset_minutes=*/0)));
  return hisight_layers_.back().get();
}

} // namespace hicar7::session
