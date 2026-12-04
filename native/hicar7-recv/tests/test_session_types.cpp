// SPDX-License-Identifier: GPL-3.0-only
// 会话契约（session_types.h）的自测：文案、variant 分派、以及"日志里绝不出现连接码"这条硬规则。
#include "session/session_types.h"

#include "check.h"

#include <string>
#include <variant>

using namespace hicar7::session;

namespace {

std::string describe(const SessionAction& action) {
  return std::visit(
      [](const auto& a) -> std::string {
        using T = std::decay_t<decltype(a)>;
        if constexpr (std::is_same_v<T, ListenAction>) {
          return "Listen(" + std::to_string(a.id) + "," + channel_label(a.channel) + "," + a.host +
                 ":" + std::to_string(a.port) + "," + std::to_string(a.accept_id) + ")";
        } else if constexpr (std::is_same_v<T, ConnectAction>) {
          return "Connect(" + std::to_string(a.id) + "," + a.host + ":" + std::to_string(a.port) + ")";
        } else if constexpr (std::is_same_v<T, WriteAction>) {
          return "Write(" + std::to_string(a.id) + "," + std::to_string(a.bytes.size()) + ")";
        } else if constexpr (std::is_same_v<T, CloseAction>) {
          return "Close(" + std::to_string(a.id) + ")";
        } else if constexpr (std::is_same_v<T, OpenUdpAction>) {
          return "OpenUdp(" + std::to_string(a.id) + "," + a.local_host + "->" + a.remote_host + ")";
        } else if constexpr (std::is_same_v<T, BindUdpAction>) {
          return "BindUdp(" + std::to_string(a.id) + "," + a.local_host + ":" +
                 std::to_string(a.local_port) + ")";
        } else {
          return "SendDatagram(" + std::to_string(a.id) + "," + std::to_string(a.bytes.size()) + ")";
        }
      },
      action);
}

} // namespace

HICAR7_TEST(session_labels_match_upstream) {
  CHECK_EQ(std::string(channel_label(SessionChannel::CONTROL)), std::string("控制通道"));
  CHECK_EQ(std::string(channel_label(SessionChannel::AUTH)), std::string("认证连接"));
  CHECK_EQ(std::string(channel_label(SessionChannel::DMSDP_SESSION)), std::string("设备会话连接"));
  CHECK_EQ(std::string(channel_label(SessionChannel::DMSDP_CONTROL)), std::string("设备控制连接"));
  CHECK_EQ(std::string(channel_label(SessionChannel::KEEPALIVE)), std::string("UDP 保活"));
  CHECK_EQ(std::string(channel_label(SessionChannel::HISIGHT_CONTROL)), std::string("投屏控制连接"));
  CHECK_EQ(std::string(channel_label(SessionChannel::VIDEO)), std::string("视频连接"));
  CHECK_EQ(std::string(channel_label(SessionChannel::REMOTE_CONTROL)), std::string("回控连接"));
  CHECK_EQ(std::string(channel_label(SessionChannel::AUDIO)), std::string("音频数据连接"));
  CHECK_EQ(std::string(channel_label(SessionChannel::MIC)), std::string("麦克风数据连接"));
  CHECK_EQ(std::string(layer_name(SessionLayer::NEARBY)), std::string("NEARBY"));
  CHECK_EQ(std::string(auth_mode_name(AuthMode::PIN_PAIRING)), std::string("PIN_PAIRING"));
  CHECK_EQ(std::string(keep_alive_name(KeepAliveMode::UDP)), std::string("UDP"));
}

HICAR7_TEST(session_actions_dispatch_by_variant) {
  SessionAction listen = ListenAction{7, SessionChannel::AUTH, "192.168.88.2", 0, 8, std::nullopt};
  CHECK_EQ(describe(listen), std::string("Listen(7,认证连接,192.168.88.2:0,8)"));
  CHECK_TRUE(std::holds_alternative<ListenAction>(listen));

  SessionAction connect = ConnectAction{9, SessionChannel::HISIGHT_CONTROL, "192.168.88.3", 41000};
  CHECK_EQ(describe(connect), std::string("Connect(9,192.168.88.3:41000)"));

  SessionAction write = WriteAction{9, {1, 2, 3}};
  CHECK_EQ(describe(write), std::string("Write(9,3)"));

  SessionAction close = CloseAction{5};
  CHECK_EQ(describe(close), std::string("Close(5)"));

  SessionAction open_udp = OpenUdpAction{3, SessionChannel::KEEPALIVE, "172.16.222.97", "192.168.88.3", 5000};
  CHECK_EQ(describe(open_udp), std::string("OpenUdp(3,172.16.222.97->192.168.88.3)"));

  SessionAction bind_udp = BindUdpAction{4, SessionChannel::AUDIO, "172.16.222.97", 0};
  CHECK_EQ(describe(bind_udp), std::string("BindUdp(4,172.16.222.97:0)"));

  SessionAction dgram = SendDatagramAction{3, {9, 9}};
  CHECK_EQ(describe(dgram), std::string("SendDatagram(3,2)"));

  // 动作与事件混排在同一个列表里，按顺序处理
  SessionOutputs outputs;
  outputs.push_back(listen);
  SessionEvent ev;
  ev.kind = SessionEventKind::CONTROL_LISTENING;
  ev.port = 41000;
  outputs.push_back(ev);
  CHECK_EQ(outputs.size(), std::size_t{2});
  CHECK_TRUE(std::holds_alternative<SessionAction>(outputs[0]));
  CHECK_TRUE(std::holds_alternative<SessionEvent>(outputs[1]));
}

HICAR7_TEST(session_event_rendering_hides_pin) {
  SessionEvent pin;
  pin.kind = SessionEventKind::SHOW_PIN_CODE;
  pin.text = "123456";
  const std::string pin_text = pin.to_string();
  CHECK_EQ(pin_text, std::string("ShowPinCode(内容不显示)"));
  CHECK_TRUE(pin_text.find("123456") == std::string::npos); // 连接码绝不进日志

  SessionEvent listening;
  listening.kind = SessionEventKind::CONTROL_LISTENING;
  listening.port = 41000;
  CHECK_EQ(listening.to_string(), std::string("ControlListening(41000)"));

  SessionEvent handshake;
  handshake.kind = SessionEventKind::CONTROL_HANDSHAKE_COMPLETED;
  handshake.flag = true;
  CHECK_EQ(handshake.to_string(), std::string("ControlHandshakeCompleted(加密=true)"));

  SessionEvent auth;
  auth.kind = SessionEventKind::AUTHENTICATED;
  auth.auth_mode = AuthMode::TRUSTED_RECONNECT;
  CHECK_EQ(auth.to_string(), std::string("Authenticated(TRUSTED_RECONNECT)"));

  SessionEvent ready;
  ready.kind = SessionEventKind::DEVICE_SESSION_READY;
  ready.keep_alive = KeepAliveMode::UDP;
  CHECK_EQ(ready.to_string(), std::string("DeviceSessionReady(UDP)"));

  SessionEvent video;
  video.kind = SessionEventKind::VIDEO_NEGOTIATED;
  video.video = VideoParameters{1920, 1080, 30, true, false, false};
  CHECK_EQ(video.to_string(), std::string("VideoNegotiated(1920x1080@30)"));

  SessionEvent no_video;
  no_video.kind = SessionEventKind::VIDEO_STARTED;
  CHECK_EQ(no_video.to_string(), std::string("VideoStarted(null)"));

  SessionEvent diag;
  diag.kind = SessionEventKind::DIAGNOSTIC;
  diag.layer = SessionLayer::NEARBY;
  diag.text = "忽略了未处理的消息 0x12";
  CHECK_EQ(diag.to_string(), std::string("Diagnostic(NEARBY: 忽略了未处理的消息 0x12)"));
}

HICAR7_TEST(end_reason_rendering) {
  EndReason local;
  local.kind = EndReasonKind::LOCAL_STOP;
  CHECK_EQ(to_string(local), std::string("本机停止"));

  EndReason timeout;
  timeout.kind = EndReasonKind::CONTROL_HANDSHAKE_TIMEOUT;
  CHECK_EQ(to_string(timeout), std::string("控制通道握手超时"));

  EndReason auth;
  auth.kind = EndReasonKind::AUTH_FAILED;
  auth.detail = "PIN 不匹配";
  CHECK_EQ(to_string(auth), std::string("认证失败（PIN 不匹配）"));

  EndReason proto;
  proto.kind = EndReasonKind::PROTOCOL_ERROR;
  proto.layer = SessionLayer::DMSDP;
  proto.detail = "帧长度越界";
  CHECK_EQ(to_string(proto), std::string("协议错误（DMSDP：帧长度越界）"));

  EndReason peer;
  peer.kind = EndReasonKind::PEER_CLOSED;
  peer.channel = SessionChannel::VIDEO;
  peer.detail = "读到 EOF";
  CHECK_EQ(to_string(peer), std::string("手机关闭了视频连接（读到 EOF）"));

  EndReason net;
  net.kind = EndReasonKind::NETWORK_ERROR;
  net.channel = SessionChannel::CONTROL;
  net.detail = "连接被拒绝";
  CHECK_EQ(to_string(net), std::string("控制通道网络错误（连接被拒绝）"));

  EndReason ka;
  ka.kind = EndReasonKind::KEEPALIVE_TIMEOUT;
  ka.detail = "UDP";
  CHECK_EQ(to_string(ka), std::string("设备会话保活超时（UDP）"));

  EndReason sink;
  sink.kind = EndReasonKind::VIDEO_SINK_FAILED;
  sink.detail = "解码器初始化失败";
  CHECK_EQ(to_string(sink), std::string("视频输出失败（解码器初始化失败）"));

  EndReason internal;
  internal.kind = EndReasonKind::INTERNAL_ERROR;
  internal.detail = "动作 id 重复";
  CHECK_EQ(to_string(internal), std::string("内部错误（动作 id 重复）"));

  SessionEvent ended;
  ended.kind = SessionEventKind::ENDED;
  ended.reason = local;
  CHECK_EQ(ended.to_string(), std::string("Ended(本机停止)"));
}
