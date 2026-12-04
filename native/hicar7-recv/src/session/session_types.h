// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/session 的 SessionOutput.kt 与 SessionLogic.kt。
//
// 这是"不做 I/O 的会话逻辑"（SessionLogic）与"执行 I/O 的执行器"（SocketRunner）之间的**唯一契约**：
//   · 逻辑侧每个方法的返回是一串按顺序执行的 SessionOutput（动作与事件混排）；
//   · 执行器只认这个接口，动作执行结果按 SessionLogic 的对应方法交回；
//   · **所有方法在同一线程串行调用**（不是线程安全的），时间一律是单调时钟毫秒。
//
// 与 Kotlin 的对应关系写在每个类型上；Kotlin 的 sealed class 用 std::variant 表达。
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "common/bytes.h"

namespace hicar7::session {

using common::Bytes;

// ── SessionChannel（SessionOutput.kt:15-45）：监听用它接受的连接的通道表示。
enum class SessionChannel {
  CONTROL,          // 控制通道：手机连进来的第一条 TCP（nearby 帧）
  AUTH,             // 认证 TCP（业务 19），手机连车机
  DMSDP_SESSION,    // 设备会话 TCP（业务 20），只做首轮协商
  DMSDP_CONTROL,    // 设备会话的控制 TCP
  KEEPALIVE,        // 设备会话的 UDP 保活
  HISIGHT_CONTROL,  // 投屏控制 TCP（RTSP）
  VIDEO,            // 视频 TCP
  REMOTE_CONTROL,   // 回控 TCP（触摸、按键）
  AUDIO,            // 音频数据 TCP
  MIC,              // 麦克风数据 TCP
};

const char* channel_label(SessionChannel channel); // 与上游 label 同文案（日志用）

// ── SessionLayer（SessionOutput.kt:48）
enum class SessionLayer { NEARBY, AUTH, DMSDP, HISIGHT, SESSION };
const char* layer_name(SessionLayer layer);

// ── AuthMode（core/auth）、KeepAliveMode（core/dmsdp）
enum class AuthMode { PIN_PAIRING, TRUSTED_RECONNECT };
enum class KeepAliveMode { TCP, UDP };
const char* auth_mode_name(AuthMode mode);
const char* keep_alive_name(KeepAliveMode mode);

// ── VideoParameters（SessionOutput.kt:126-138）：实际画面尺寸以码流里的 SPS 为准。
struct VideoParameters {
  int width = 0;
  int height = 0;
  int fps = 0;
  bool touch_input = false;
  bool key_input = false;
  bool text_input = false;
};

// 界面输入（与具体投屏层的编码无关）。坐标**归一化到 0..1**（相对视频画面），由层自己乘上
// 协商出的宽高——这样界面侧不需要知道手机屏幕分辨率，也避免上层替下层猜像素。
// `CANCEL`（"抬起没看到、手指没了"）**由服务侧丢弃**，不该到层里（见 docs/app-shell.md §3）。
struct HiSightInput {
  enum class Kind { TOUCH, KEY };
  enum class Phase { DOWN, MOVE, UP, CANCEL };

  Kind kind = Kind::TOUCH;
  Phase phase = Phase::DOWN;
  int id = 0;       // 多指编号（TOUCH）
  double x = 0.0;   // 0..1（TOUCH）
  double y = 0.0;   // 0..1（TOUCH）
  int key_code = 0; // KEY
};

// ── 动作（SessionOutput.kt:54-123）
struct ListenAction {           // 开 TCP 监听；port=0 由系统分配；只接受一条连接（accept_id）
  int id = 0;
  SessionChannel channel = SessionChannel::CONTROL;
  std::string host;
  int port = 0;
  int accept_id = 0;
  std::optional<std::string> require_local_host; // 不为空时：本端地址不是它的连接直接关掉、继续等
};
struct ConnectAction {          // 主动连接 host:port 作为连接 id
  int id = 0;
  SessionChannel channel = SessionChannel::CONTROL;
  std::string host;
  int port = 0;
};
struct WriteAction {            // 把 bytes 原样写到连接 id（已是完整线上字节）
  int id = 0;
  Bytes bytes;
};
struct CloseAction {            // 关闭 id 的监听/连接/UDP；之后它的数据和错误不再交回
  int id = 0;
};
struct OpenUdpAction {          // 绑临时端口 + connect 到远端（本机端口不告诉手机）
  int id = 0;
  SessionChannel channel = SessionChannel::KEEPALIVE;
  std::string local_host;
  std::string remote_host;
  int remote_port = 0;
};
struct BindUdpAction {          // 绑 local_host:local_port，不 connect，收任意来源
  int id = 0;
  SessionChannel channel = SessionChannel::AUDIO;
  std::string local_host;
  int local_port = 0;
};
struct SendDatagramAction {     // 经 UDP socket id 发一个数据报
  int id = 0;
  Bytes bytes;
};

using SessionAction =
    std::variant<ListenAction, ConnectAction, WriteAction, CloseAction, OpenUdpAction,
                 BindUdpAction, SendDatagramAction>;

// ── 结束原因（SessionOutput.kt:221-269）
enum class EndReasonKind {
  LOCAL_STOP,                 // 本机调用了 stop
  CONTROL_HANDSHAKE_TIMEOUT,  // 控制通道连上后 5 秒内握手没完成
  AUTH_FAILED,                // 认证失败（detail 为失败种类）
  PROTOCOL_ERROR,             // 某层收到不合法数据/顺序不对（layer + detail）
  PEER_CLOSED,                // 手机在还需要这条连接时关了它（channel + detail）
  NETWORK_ERROR,              // 监听/连接/收发失败（channel + detail）
  KEEPALIVE_TIMEOUT,          // 设备会话保活超时
  PROJECTION_ENDED,           // 投屏层结束了会话
  VIDEO_SINK_FAILED,          // 视频回调抛了异常
  INTERNAL_ERROR,             // 编排器自己出错（程序缺陷）
};

struct EndReason {
  EndReasonKind kind = EndReasonKind::INTERNAL_ERROR;
  SessionLayer layer = SessionLayer::SESSION;
  SessionChannel channel = SessionChannel::CONTROL;
  std::string detail; // 不含密钥与设备标识，可直接进日志
};

std::string to_string(const EndReason& reason);

// ── 事件（SessionOutput.kt:144-218）：界面与日志用；toString 不含密钥、连接码与设备标识。
enum class SessionEventKind {
  CONTROL_LISTENING,
  PHONE_CONNECTED,
  CONTROL_HANDSHAKE_COMPLETED,
  AUTH_STARTED,
  SHOW_PIN_CODE,
  AUTHENTICATED,
  DEVICE_SESSION_READY,
  PROJECTION_REQUESTED,
  VIDEO_NEGOTIATED,
  PLAY_ACCEPTED,
  VIDEO_STARTED,
  PROJECTION_PAUSED,
  DIAGNOSTIC,
  ENDED,
};

struct SessionEvent {
  SessionEventKind kind = SessionEventKind::DIAGNOSTIC;
  int port = 0;                             // ControlListening / ProjectionRequested
  std::string text;                         // PhoneConnected: 手机 IP；ShowPinCode: 连接码；Diagnostic: 说明
  bool flag = false;                        // ControlHandshakeCompleted: encrypted
  AuthMode auth_mode = AuthMode::PIN_PAIRING;
  KeepAliveMode keep_alive = KeepAliveMode::TCP;
  std::optional<VideoParameters> video;     // VideoNegotiated / VideoStarted
  SessionLayer layer = SessionLayer::SESSION;
  EndReason reason;                         // ENDED

  std::string to_string() const; // 与上游 toString 同风格（连接码不显示）
};

// 动作与事件混排的返回列表，按顺序处理。
using SessionOutput = std::variant<SessionAction, SessionEvent>;
using SessionOutputs = std::vector<SessionOutput>;

// ── SessionLogic（SessionLogic.kt:10-46）
class SessionLogic {
public:
  virtual ~SessionLogic() = default;

  // 下次希望 on_tick 被调用的单调毫秒时间；没有定时任务时为 nullopt。
  virtual std::optional<std::int64_t> next_tick_at_millis() const = 0;

  // 是否已经输出过 ENDED。
  virtual bool is_ended() const = 0;

  virtual SessionOutputs start(std::int64_t now_millis) = 0;
  virtual SessionOutputs on_listening(int id, int port, std::int64_t now_millis) = 0;
  virtual SessionOutputs on_accepted(int id, const std::string& remote_host, std::int64_t now_millis) = 0;
  virtual SessionOutputs on_connected(int id, std::int64_t now_millis) = 0;
  // data 在返回后可被调用方复用，实现方不得保留（对应 Kotlin 的 ByteArray 复用约定）。
  virtual SessionOutputs on_data(int id, const std::uint8_t* data, std::size_t offset, std::size_t length,
                                 std::int64_t now_millis) = 0;
  virtual SessionOutputs on_datagram(int id, const std::uint8_t* data, std::size_t offset,
                                     std::size_t length, std::int64_t now_millis) = 0;
  virtual SessionOutputs on_closed(int id, std::int64_t now_millis) = 0;
  virtual SessionOutputs on_io_error(int id, const std::string& message, std::int64_t now_millis) = 0;
  virtual SessionOutputs on_tick(std::int64_t now_millis) = 0;
  virtual SessionOutputs stop(std::int64_t now_millis) = 0;
};

} // namespace hicar7::session
