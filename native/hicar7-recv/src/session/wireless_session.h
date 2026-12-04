// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/session/WirelessReceiverSession.kt：一次无线投屏连接的会话编排。
//
// 和 ReceiverSession 一样**不做 I/O**：调用方把 I/O 结果交进来，它返回一串按顺序执行的 WirelessOutput。
// 蓝牙、WiFi 资源和 TCP 资源共用一套 id（Platform I/O 由平台层按 id 交回同名方法）。
//
// 前半段在蓝牙上，由本类驱动（见 core/session/README.md「无线连接」）：
//   ① 开蓝牙控制监听（RFCOMM、服务 UUID FE35）→ PairingReady：显示二维码和连接码；
//   ② 手机连上 → 控制握手（车机是应答方、不报 TLV7）。控制监听这时先不关；
//   ③ 手机请求认证子通道（业务 19、协议 0）→ 开 RFCOMM 监听、拿到通道号回给手机；手机连上后关掉它和控制监听，
//      认证与有线相同（usb_connection=false、不下发连接码），得到会话密钥。**认证成功这时才开热点**；
//   ④ 手机发数据通道协商请求 → 回车机当组主和热点频率（热点没开好就等开好再回）→ 手机确认；
//   ⑤ 在车机热点地址上开随机端口的 TCP 监听；⑥ 监听开好 → 向手机要 MAC → 发连接串。
//
// 后半段**复用 ReceiverSession**（第 ⑤ 步建一个内嵌实例：控制通道通道 3、认证已完成）。
// 结束时：先让内嵌的有线编排器按它的顺序收尾，再关蓝牙认证子通道、蓝牙控制通道、热点，最后输出 Ended。
//
// 平台相关的 I/O（真开 RFCOMM、连 WiFi）**不在本类里**：它是 WirelessAction，由平台层执行并把结果交回
// （见 docs/wireless-session.md「哪一半等 M0」）。不是线程安全的：所有方法在同一个线程上串行调用。
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "io/socket_runner.h"
#include "nearby/wifi.h"
#include "session/layers.h"
#include "session/receiver_session.h"
#include "session/session_types.h"
#include "session/wireless_config.h"
#include "session/wireless_layers.h"
#include "session/wireless_output.h"

namespace hicar7::session {

class WirelessReceiverSession {
public:
  // 主动回连的目标：手机的蓝牙地址（规范格式）和业务标签。
  struct ReconnectTarget {
    std::string address;
    common::Bytes tag;
  };

  WirelessReceiverSession(const WirelessReceiverConfig& config, VideoSink& video_sink,
                          WirelessLayers& layers);
  // 便捷构造：用正式层（ProductionWirelessLayers）。
  WirelessReceiverSession(const WirelessReceiverConfig& config, VideoSink& video_sink);
  ~WirelessReceiverSession();

  WirelessReceiverSession(const WirelessReceiverSession&) = delete;
  WirelessReceiverSession& operator=(const WirelessReceiverSession&) = delete;

  bool is_ended() const { return ended_; }
  bool started() const { return started_; }
  const std::string& pin_code() const { return pin_code_; }
  // 下次希望 on_tick 被调用的时间（单调时钟毫秒）；没有定时任务时为 nullopt。
  std::optional<std::int64_t> next_tick_at_millis() const;
  // WiFi 阶段内嵌的有线编排器已经交给视频回调的帧数。
  std::int64_t video_frames() const;

  // 开始：开蓝牙控制监听。只能调用一次。
  WirelessOutputs start(std::int64_t now_millis);
  // 车机主动回连：连手机的蓝牙控制服务，不开监听、不出二维码。只能调用一次（和 start 二选一）。
  WirelessOutputs start_reconnect(const std::string& phone_address, const std::string& phone_name,
                                  std::int64_t now_millis);
  // 扫码等待，同时车机去拨手机：谁先连上就走谁。只能调用一次（三选一）。
  WirelessOutputs start_with_dial(const std::string& phone_address, const std::string& phone_name,
                                  std::int64_t now_millis);

  WirelessOutputs on_listening(int id, int port, std::int64_t now_millis);
  WirelessOutputs on_accepted(int id, const std::string& remote, std::int64_t now_millis);
  WirelessOutputs on_connected(int id, std::int64_t now_millis);
  WirelessOutputs on_data(int id, const std::uint8_t* data, std::size_t offset, std::size_t length,
                          std::int64_t now_millis);
  WirelessOutputs on_datagram(int id, const std::uint8_t* data, std::size_t offset,
                              std::size_t length, std::int64_t now_millis);
  WirelessOutputs on_closed(int id, std::int64_t now_millis);
  WirelessOutputs on_io_error(int id, const std::string& message, std::int64_t now_millis);
  // StartWifiNetwork 开好了热点；network 是平台交回的实际信息。
  WirelessOutputs on_wifi_network_ready(int id, const WifiNetwork& network, std::int64_t now_millis);
  WirelessOutputs on_tick(std::int64_t now_millis);
  // 本机结束会话：按顺序收尾、关闭全部资源。
  WirelessOutputs stop(std::int64_t now_millis);

  // 发一次触摸或按键；投屏还没开始时返回空。
  WirelessOutputs send_input(const HiSightInput& input);

  // 测试用：手机在主动回连应答里报的服务 UUID 被拿去连认证子通道时，能从这里看到目标（不参与协议）。
  const std::optional<ReconnectTarget>& reconnect_target() const { return reconnect_; }

  std::string describe() const;

private:
  enum class State { OPENING, OPEN, CLOSED };

  struct Endpoint {
    int id = 0;
    WirelessChannel channel = WirelessChannel::BLUETOOTH_CONTROL;
    bool listener = false;
    State state = State::OPENING;
    int port = 0;
    // 监听接受的那条连接的 id（监听时为非 0）。
    int accept_id = 0;
  };

  struct Out {
    WirelessOutputs list;
    void add(WirelessOutput output) { list.push_back(std::move(output)); }
    void common(const SessionOutput& output) { list.push_back(output); }
  };

  // 每个入口的统一外壳：已结束什么都不做；某一层抛错时按顺序收尾，不把异常抛给调用方。
  template <typename Fn>
  WirelessOutputs session(std::int64_t now_millis, Fn block);
  template <typename Fn>
  auto call(WirelessStep step, Fn block) -> decltype(block()) {
    active_step_ = step;
    return block();
  }

  void handle_bluetooth(const BluetoothOutputs& outputs, std::int64_t now_millis, Out& out);
  void handle_auth(const std::vector<auth::HiCarAuthAction>& actions, std::int64_t now_millis,
                   Out& out);

  void on_socket_request(const BluetoothSocketRequest& request, std::int64_t now_millis, Out& out);
  void on_auth_listening(int port, std::int64_t now_millis, Out& out);
  void answer_subchannel(const BluetoothSocketRequest& request, int channel, std::int64_t now_millis,
                         Out& out);
  void reject_subchannel(const BluetoothSocketRequest& request, const std::string& why,
                         std::int64_t now_millis, Out& out);

  void on_dial_connected(Endpoint& endpoint, std::int64_t now_millis, Out& out);
  void request_auth_channel(std::int64_t now_millis, Out& out);
  void on_auth_channel_ready(const BluetoothAuthChannelReady& ready, std::int64_t now_millis, Out& out);
  void on_reconnect_declined(int status, std::int64_t now_millis, Out& out);

  void on_data_channel_request(const BluetoothDataChannelRequest& request, std::int64_t now_millis,
                               Out& out);
  void answer_with_hotspot(const BluetoothDataChannelRequest& request, std::int64_t now_millis,
                           Out& out);
  void accept_data_channel(const BluetoothDataChannelRequest& request, int frequency_mhz,
                           std::int64_t now_millis, Out& out);
  void refuse(const BluetoothDataChannelRequest& request, nearby::DataChannelRefusal refusal,
              const std::string& why, std::int64_t now_millis, Out& out);
  void on_data_channel_result(const BluetoothDataChannelResult& result, std::int64_t now_millis,
                              Out& out);
  void start_network(std::int64_t now_millis, Out& out);
  std::optional<std::string> check_network(const WifiNetwork& network) const;
  nearby::WifiConnectionInfo connection_info(const WifiNetwork& network, int port) const;
  void start_wifi_phase(std::int64_t now_millis, Out& out);
  void on_wifi_control_listening(int port, std::int64_t now_millis, Out& out);
  void on_peer_mac(const std::string& mac, std::int64_t now_millis, Out& out);

  template <typename Fn>
  void route_wired(std::int64_t now_millis, Out& out, Fn block);
  void finish(const WirelessEndReason& reason, std::int64_t now_millis, Out& out);

  bool due(const std::optional<std::int64_t>& deadline, std::int64_t now_millis) const;
  Endpoint& new_endpoint(WirelessChannel channel, bool listener);
  Endpoint& listen_rfcomm(WirelessChannel channel, const common::Bytes& uuid,
                          bool need_channel_number, Out& out);
  void write(Endpoint* endpoint, const common::Bytes& bytes, Out& out);
  void close(Endpoint* endpoint, Out& out);
  void diag(SessionLayer layer, const std::string& message, Out& out);
  void wipe_key();
  Endpoint* find(int id);

  const WirelessReceiverConfig* config_;
  WirelessLayers* layers_;
  std::unique_ptr<ProductionWirelessLayers> owned_layers_;
  VideoSink* video_sink_;

  IdSource ids_;
  std::map<int, Endpoint> endpoints_;

  Endpoint* control_listener_ = nullptr;
  Endpoint* control_ = nullptr;
  Endpoint* auth_listener_ = nullptr;
  Endpoint* auth_conn_ = nullptr;
  Endpoint* network_ = nullptr;

  BluetoothNearbyLayer* nearby_ = nullptr;
  AuthLayer* auth_ = nullptr;
  // 内嵌有线编排器用的配置：**必须比它活得久**（ReceiverSession 只持有指针），所以放在它前面。
  std::optional<ReceiverConfig> wired_config_;
  std::unique_ptr<ReceiverSession> wired_;

  bool started_ = false;
  bool ended_ = false;
  WirelessStep active_step_ = WirelessStep::BLUETOOTH;
  std::string pin_code_;
  bool auth_succeeded_ = false;
  std::optional<std::string> phone_version_;
  std::optional<common::Bytes> session_key_;
  std::optional<ReconnectTarget> reconnect_;
  std::optional<ReconnectTarget> pending_dial_;
  Endpoint* dial_endpoint_ = nullptr;
  std::optional<std::int64_t> reconnect_deadline_;
  bool awaiting_phone_ = false;
  std::int64_t auth_requested_at_ = 0;
  std::vector<BluetoothSocketRequest> pending_auth_requests_;
  std::optional<BluetoothDataChannelRequest> pending_data_channel_;
  int negotiated_frequency_ = 0;
  bool negotiation_confirmed_ = false;
  std::optional<WifiNetwork> network_info_;
  int wifi_port_ = 0;
  bool mac_requested_ = false;
  bool connection_info_sent_ = false;
  bool phone_on_wifi_ = false;
  std::optional<std::int64_t> auth_accept_deadline_;
  std::optional<std::int64_t> auth_deadline_;
  std::optional<std::int64_t> network_deadline_;
  std::optional<std::int64_t> join_deadline_;
};

// 让 SocketRunner 执行无线会话（派生自 WirelessRunnerBridge.kt）：Common（TCP 动作与会话事件）交给执行器，
// 蓝牙、WiFi 动作与无线事件交给平台回调。**两边严格按会话给出的顺序**：一批输出里排在 TCP 动作后面的
// 平台输出，要等执行器做完前面那段 TCP 动作再交出（例如收尾时先发完投屏的 TEARDOWN，再关热点）。
//
// 平台回调在协议线程上调用，里面不要阻塞、也不要直接调本类的方法（结果一律经 runner.submit 交回）。
class WirelessRunnerBridge : public SessionLogic {
public:
  using Begin = std::function<WirelessOutputs(std::int64_t)>;
  using Platform = std::function<void(const WirelessOutput&)>;
  // 「排到协议线程上稍后执行」——测试可自己提供（与上游 internal attach 同义）。
  using Submit = std::function<void(std::function<SessionOutputs(std::int64_t)>)>;

  // begin 默认是 session.start；车机主动回连时传 session.start_reconnect 的包装。
  WirelessRunnerBridge(WirelessReceiverSession& session, Platform platform, Begin begin = {});

  // 接上执行器：在 runner.start() 之前调用。
  void attach(io::SocketRunner& runner);
  void attach(Submit submit);
  /** 平台侧把"起网/收网之后会话产出的输出"喂回协议流（内部 `route` 是私有的，这是它的公开入口）。
      平台回调拿到 `on_wifi_network_ready(...)` 的结果后调用它；顺序与背压由桥负责。 */
  void deliver(WirelessOutputs outputs);

  std::optional<std::int64_t> next_tick_at_millis() const override;
  bool is_ended() const override;

  SessionOutputs start(std::int64_t now_millis) override;
  SessionOutputs on_listening(int id, int port, std::int64_t now_millis) override;
  SessionOutputs on_accepted(int id, const std::string& remote_host, std::int64_t now_millis) override;
  SessionOutputs on_connected(int id, std::int64_t now_millis) override;
  SessionOutputs on_data(int id, const std::uint8_t* data, std::size_t offset, std::size_t length,
                         std::int64_t now_millis) override;
  SessionOutputs on_datagram(int id, const std::uint8_t* data, std::size_t offset,
                             std::size_t length, std::int64_t now_millis) override;
  SessionOutputs on_closed(int id, std::int64_t now_millis) override;
  SessionOutputs on_io_error(int id, const std::string& message, std::int64_t now_millis) override;
  SessionOutputs on_tick(std::int64_t now_millis) override;
  SessionOutputs stop(std::int64_t now_millis) override;

  // 平台交回：热点开好了。
  SessionOutputs on_wifi_network_ready(int id, const WifiNetwork& network, std::int64_t now_millis);
  // 界面输入（在协议线程上调用）。
  SessionOutputs send_input(const HiSightInput& input);

  std::size_t pending() const { return backlog_.size(); }
  std::string describe() const;

private:
  SessionOutputs route(const WirelessOutputs& outputs);
  SessionOutputs drain();

  WirelessReceiverSession* session_;
  Platform platform_;
  Submit submit_;
  Begin begin_;
  std::deque<WirelessOutput> backlog_;
  bool drain_scheduled_ = false;
};

} // namespace hicar7::session