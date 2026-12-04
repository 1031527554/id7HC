// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/session/ReceiverSession.kt。
//
// 一次有线投屏连接的会话编排：持有 nearby、auth、dmsdp、hisight 四层的会话对象，负责层与层之间的交接。
// 本身不做 I/O：用法见 session::SessionLogic，配套的执行器是 io::SocketRunner。
//
// 交接顺序（谁连谁、什么时候开监听、什么时候回端口）：
// 1. 在控制端口开监听 → ControlListening（之后才能发 carInfo）。
// 2. 手机连上控制通道 → nearby 发 connectId、握手。
// 3. 手机请求业务 19 → 在本机地址开认证监听，开好后把端口回给手机；手机连上后交给 auth。
// 4. 手机请求业务 20：认证握手之前拒绝；认证进行中先留着；认证成功后开监听、回端口。
// 5. 手机连上业务 20 → 用会话密钥建 dmsdp；首轮协商要求另开控制监听，开好后把端口回到业务 20 连接上。
// 6. 手机连上控制监听 → 明文 OPTIONS → 手机选加密和保活（UDP 时车机去连手机给的端口）。
// 7. 手机通告投屏端口 → 用同一个会话密钥建 hisight，车机去连（投屏层**已移植** ✓：`src/hisight/`）。
//
// 结束时（任何原因）：先让投屏层收尾，再结束设备会话，然后由上到下关闭全部资源
// （投屏控制、视频、回控 → UDP 保活、设备控制连接与监听、业务 20 连接与监听 → 认证连接与监听 →
// 控制通道与监听），最后输出 Ended。
//
// 不是线程安全的：所有方法必须在同一个线程上串行调用（io::SocketRunner 的协议线程）。
#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "dmsdp/audio/audio_session.h"
#include "session/control_link.h"
#include "session/layers.h"
#include "session/receiver_config.h"
#include "session/session_types.h"

namespace hicar7::session {

// 编排器给监听、连接等资源分配 id（ControlLink.kt:54-59）。
class IdSource {
public:
  int next() { return next_++; }

private:
  int next_ = 1;
};

class ReceiverSession : public SessionLogic {
public:
  // 视频回调抛出的异常，与各层的协议错误区分开。
  class SinkFailure : public std::runtime_error {
  public:
    explicit SinkFailure(const std::string& message) : std::runtime_error(message) {}
  };

  ReceiverSession(const ReceiverConfig& config, VideoSink& video_sink, Layers& layers, IdSource& ids);
  // 无线 WiFi 阶段用：控制通道在 WiFi 链路上（通道 3）、认证已经在蓝牙上做完（会话密钥随 link 交进来）。
  // **有线路径不调用它**，行为与之前完全一致（见 docs/wireless-session.md「对有线文件的最小改动」）。
  ReceiverSession(const ReceiverConfig& config, VideoSink& video_sink, Layers& layers, IdSource& ids,
                  ControlLink link);
  ~ReceiverSession() override;

  ReceiverSession(const ReceiverSession&) = delete;
  ReceiverSession& operator=(const ReceiverSession&) = delete;

  std::optional<std::int64_t> next_tick_at_millis() const override;
  bool is_ended() const override { return ended_; }

  SessionOutputs start(std::int64_t now_millis) override;
  SessionOutputs on_listening(int id, int port, std::int64_t now_millis) override;
  SessionOutputs on_accepted(int id, const std::string& remote_host, std::int64_t now_millis) override;
  SessionOutputs on_connected(int id, std::int64_t now_millis) override;
  SessionOutputs on_data(int id, const std::uint8_t* data, std::size_t offset, std::size_t length,
                         std::int64_t now_millis) override;
  SessionOutputs on_datagram(int id, const std::uint8_t* data, std::size_t offset, std::size_t length,
                             std::int64_t now_millis) override;
  SessionOutputs on_closed(int id, std::int64_t now_millis) override;
  SessionOutputs on_io_error(int id, const std::string& message, std::int64_t now_millis) override;
  SessionOutputs on_tick(std::int64_t now_millis) override;
  SessionOutputs stop(std::int64_t now_millis) override;

  // 界面输入与释放：应用线程经执行器 `submit()` 调用 —— 因此已经在协议线程上，与其它层调用天然串行。
  // 没在投屏时**静默丢弃**（界面可能比会话快一步），不报错、不结束会话。
  SessionOutputs send_input(const HiSightInput& input);
  SessionOutputs release_inputs();

  // 已经交给视频回调的帧数。
  std::int64_t video_frames() const { return frames_delivered_; }
  // 认证成功后的 16 字节会话密钥是否已经被用掉并清零（调试用，不返回密钥本身）。
  bool session_key_cleared() const { return !session_key_.has_value(); }
  bool authenticated() const { return auth_succeeded_; }
  bool projection_started() const { return hisight_ != nullptr; }

  // 当前是否有**活着的对端连接**。用途：`--relisten` 下服务一直在监听，光看 `is_ended()`
  // 分不清"在等手机"和"手机已连上"——这两个状态对界面/诊断的含义完全不同。
  bool has_open_peer() const {
    for (const auto& entry : endpoints_) {
      const Endpoint& endpoint = entry.second;
      // **监听端点不算对端**：服务一直在监听（那正是 --relisten 的常态），
      // 把 listener 当成"有对端"会让"在等手机"显示成"手机已连上"（我自己先踩了一次）。
      if (endpoint.kind != Kind::LISTENER && endpoint.state == State::OPEN) return true;
    }
    return false;
  }

  // 一句话说清这一轮会话处在哪个阶段（给 status 用；不含任何地址/密钥）。
  std::string phase() const {
    if (ended_) return "ended";
    if (hisight_ != nullptr) return "projecting";
    if (auth_succeeded_) return "authenticated";
    if (has_open_peer()) return "connected";
    return "waiting";
  }

  std::string to_string() const;

private:
  enum class Kind { LISTENER, TCP, UDP };
  enum class State { OPENING, OPEN, CLOSED };

  struct Endpoint {
    int id = 0;
    SessionChannel channel = SessionChannel::CONTROL;
    Kind kind = Kind::TCP;
    State state = State::OPENING;
    int port = 0;
    std::optional<std::string> remote_host;
    Endpoint* accept = nullptr; // 监听接受的那条连接
  };

  struct Out {
    SessionOutputs list;
    void add(SessionOutput output) { list.push_back(std::move(output)); }
  };

  // 把视频回调的异常变成 SinkFailure（Kotlin 里是 AccessUnitSink 的 lambda）。
  class SinkAdapter : public VideoSink {
  public:
    explicit SinkAdapter(ReceiverSession& session) : session_(&session) {}
    void on_access_unit(const AccessUnit& unit) override;

  private:
    ReceiverSession* session_;
  };

  // 每个入口的统一外壳：会话已结束时什么都不做；某一层抛协议错误（或编排器自己的缺陷）时
  // 按顺序收尾，不把异常抛给调用方。
  template <typename Fn>
  SessionOutputs guarded(Fn block) {
    if (ended_) return {};
    Out out;
    try {
      block(out);
    } catch (const common::MalformedMessage& e) {
      finish(EndReason{EndReasonKind::PROTOCOL_ERROR, active_layer_, SessionChannel::CONTROL, e.what()},
             out);
    } catch (const SinkFailure& e) {
      finish(EndReason{EndReasonKind::VIDEO_SINK_FAILED, SessionLayer::SESSION,
                       SessionChannel::CONTROL, e.what()},
             out);
    } catch (const std::exception& e) {
      finish(EndReason{EndReasonKind::INTERNAL_ERROR, active_layer_, SessionChannel::CONTROL,
                       std::string(layer_name(active_layer_)) + "：" + e.what()},
             out);
    }
    return std::move(out.list);
  }

  // 调某一层：记下当前层，出错时用来标明是哪一层。
  template <typename Fn>
  auto call(SessionLayer layer, Fn block) -> decltype(block()) {
    active_layer_ = layer;
    return block();
  }

  // ── nearby
  void handle_nearby(const NearbyOutputs& outputs, Out& out);
  void on_socket_request(const NearbySocketRequest& request, Out& out);
  bool is_dmsdp_request(const NearbySocketRequest& request) const;
  void accept_dmsdp(const NearbySocketRequest& request, Out& out);
  void answer_all(std::vector<NearbySocketRequest>& requests, int port, Out& out);
  void answer(const NearbySocketRequest& request, int port, Out& out);
  void reject(const NearbySocketRequest& request, const std::string& why, Out& out);
  void on_control_closed(Out& out);

  // ── auth
  void handle_auth(const std::vector<auth::HiCarAuthAction>& actions, Out& out);

  // ── dmsdp
  void feed_dmsdp(dmsdp::DmsdpChannel channel, const std::uint8_t* data, std::size_t offset,
                  std::size_t length, std::int64_t now_millis, Out& out);
  void handle_dmsdp(const dmsdp::DmsdpOutputs& outputs, Out& out);
  void open_keep_alive(int remote_port, Out& out);
  // 音频数据会话（M6b）的动作落地：发文本、开/关监听、数据面就绪、诊断。
  void handle_audio_action(const dmsdp::audio::AudioSessionAction& action, Out& out);
  /** 麦克风动作：文本写控制连接 ✓、开/关数据连接 ✓、推流帧走麦克风数据连接 ✓。 */
  void handle_mic_actions(const dmsdp::audio::MicActions& actions, Out& out);
  Endpoint* dmsdp_endpoint(dmsdp::DmsdpChannel channel) const;

  // ── hisight
  void begin_hisight(int port, Out& out);
  void handle_hisight(const HiSightOutputs& outputs, Out& out);
  void feed_video(const std::uint8_t* data, std::size_t offset, std::size_t length, Out& out);
  void on_hisight_control_closed(Out& out);
  bool hisight_active() const { return hisight_ != nullptr && !hisight_ended_; }
  Endpoint* hisight_endpoint(HiSightChannel channel) const;

  // ── 结束与工具
  void finish(const EndReason& reason, Out& out);
  template <typename T, typename Fn>
  std::vector<T> quietly(Fn block) {
    try {
      return block();
    } catch (...) {
      return {};
    }
  }
  Endpoint* new_endpoint(SessionChannel channel, Kind kind);
  Endpoint* listen(SessionChannel channel, const std::string& host, int port,
                   std::optional<std::string> require_local, Out& out);
  Endpoint* connect(SessionChannel channel, const std::string& host, int port, Out& out);
  void write(Endpoint* ep, const Bytes& bytes, Out& out);
  void close(Endpoint* ep, Out& out);
  void diag(SessionLayer layer, const std::string& message, Out& out);
  void wipe_key();

  const ReceiverConfig* config_;
  Layers* layers_;
  IdSource* ids_;
  // 有值 = 无线 WiFi 阶段：控制通道按它开（通道 3、系统分配端口），会话密钥也来自它。
  std::optional<ControlLink> control_link_;
  VideoSink* video_sink_ = nullptr;

  SinkAdapter sink_;

  std::unordered_map<int, Endpoint> endpoints_;

  Endpoint* control_listener_ = nullptr;
  Endpoint* control_ = nullptr;
  Endpoint* auth_listener_ = nullptr;
  Endpoint* auth_conn_ = nullptr;
  Endpoint* dmsdp_listener_ = nullptr;
  Endpoint* dmsdp_conn_ = nullptr;
  Endpoint* dmsdp_control_listener_ = nullptr;
  Endpoint* dmsdp_control_ = nullptr;
  // 音频数据连接（M6b）：手机连上来的那条；监听端点在绑定后拿到端口并回给 DmsdpSession
  Endpoint* dmsdp_audio_listener_ = nullptr;
  Endpoint* dmsdp_audio_ = nullptr;
  /** 麦克风数据连接（与音频同构 ✓）：监听端点 + 手机连入的那条。 */
  Endpoint* dmsdp_mic_listener_ = nullptr;
  Endpoint* dmsdp_mic_ = nullptr;
  Endpoint* keep_alive_ = nullptr;
  Endpoint* hisight_control_ = nullptr;
  Endpoint* video_ = nullptr;
  Endpoint* remote_ = nullptr;

  // 层由 Layers 实现持有（见 layers.h 的生命周期约定），编排器只借用。
  NearbyLayer* nearby_ = nullptr;
  AuthLayer* auth_ = nullptr;
  DmsdpLayer* dmsdp_ = nullptr;
  HiSightLayer* hisight_ = nullptr;

  bool started_ = false;
  bool ended_ = false;
  SessionLayer active_layer_ = SessionLayer::SESSION;
  bool auth_answered_ = false;
  bool auth_succeeded_ = false;
  // 认证给的 16 字节会话密钥：交给 dmsdp 与 hisight（各自复制）后清零。
  std::optional<Bytes> session_key_;
  std::optional<std::string> phone_version_;

  std::vector<NearbySocketRequest> pending_auth_requests_;
  std::vector<NearbySocketRequest> pending_dmsdp_requests_;

  std::string hisight_host_;
  int hisight_port_ = 0;
  bool hisight_ended_ = false;
  bool play_accepted_ = false;
  int pending_remote_port_ = 0;
  std::optional<VideoParameters> video_parameters_;
  std::int64_t frames_delivered_ = 0;

  // 这一轮喂视频时交出的帧带的断档情况，喂完各写一条诊断。
  std::vector<std::string> video_gaps_;
};

} // namespace hicar7::session
