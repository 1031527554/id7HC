// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/session 的 SessionOutput.kt（文案与 toString 风格照抄）。
#include "session/session_types.h"

namespace hicar7::session {

const char* channel_label(SessionChannel channel) {
  switch (channel) {
    case SessionChannel::CONTROL: return "控制通道";
    case SessionChannel::AUTH: return "认证连接";
    case SessionChannel::DMSDP_SESSION: return "设备会话连接";
    case SessionChannel::DMSDP_CONTROL: return "设备控制连接";
    case SessionChannel::KEEPALIVE: return "UDP 保活";
    case SessionChannel::HISIGHT_CONTROL: return "投屏控制连接";
    case SessionChannel::VIDEO: return "视频连接";
    case SessionChannel::REMOTE_CONTROL: return "回控连接";
    case SessionChannel::AUDIO: return "音频数据连接";
    case SessionChannel::MIC: return "麦克风数据连接";
  }
  return "未知通道";
}

const char* layer_name(SessionLayer layer) {
  switch (layer) {
    case SessionLayer::NEARBY: return "NEARBY";
    case SessionLayer::AUTH: return "AUTH";
    case SessionLayer::DMSDP: return "DMSDP";
    case SessionLayer::HISIGHT: return "HISIGHT";
    case SessionLayer::SESSION: return "SESSION";
  }
  return "unknown";
}

const char* auth_mode_name(AuthMode mode) {
  switch (mode) {
    case AuthMode::PIN_PAIRING: return "PIN_PAIRING";
    case AuthMode::TRUSTED_RECONNECT: return "TRUSTED_RECONNECT";
  }
  return "?";
}

const char* keep_alive_name(KeepAliveMode mode) {
  switch (mode) {
    case KeepAliveMode::TCP: return "TCP";
    case KeepAliveMode::UDP: return "UDP";
  }
  return "?";
}

std::string to_string(const EndReason& reason) {
  switch (reason.kind) {
    case EndReasonKind::LOCAL_STOP:
      return "本机停止";
    case EndReasonKind::CONTROL_HANDSHAKE_TIMEOUT:
      return "控制通道握手超时";
    case EndReasonKind::AUTH_FAILED:
      return "认证失败（" + reason.detail + "）";
    case EndReasonKind::PROTOCOL_ERROR:
      return "协议错误（" + std::string(layer_name(reason.layer)) + "：" + reason.detail + "）";
    case EndReasonKind::PEER_CLOSED:
      return std::string("手机关闭了") + channel_label(reason.channel) + "（" + reason.detail + "）";
    case EndReasonKind::NETWORK_ERROR:
      return std::string(channel_label(reason.channel)) + "网络错误（" + reason.detail + "）";
    case EndReasonKind::KEEPALIVE_TIMEOUT:
      return "设备会话保活超时（" + reason.detail + "）";
    case EndReasonKind::PROJECTION_ENDED:
      return "投屏结束（" + reason.detail + "）";
    case EndReasonKind::VIDEO_SINK_FAILED:
      return "视频输出失败（" + reason.detail + "）";
    case EndReasonKind::INTERNAL_ERROR:
      return "内部错误（" + reason.detail + "）";
  }
  return "未知结束原因";
}

std::string SessionEvent::to_string() const {
  switch (kind) {
    case SessionEventKind::CONTROL_LISTENING:
      return "ControlListening(" + std::to_string(port) + ")";
    case SessionEventKind::PHONE_CONNECTED:
      return "PhoneConnected(" + text + ")";
    case SessionEventKind::CONTROL_HANDSHAKE_COMPLETED:
      return std::string("ControlHandshakeCompleted(加密=") + (flag ? "true" : "false") + ")";
    case SessionEventKind::AUTH_STARTED:
      return std::string("AuthStarted(") + auth_mode_name(auth_mode) + ")";
    case SessionEventKind::SHOW_PIN_CODE:
      return "ShowPinCode(内容不显示)";
    case SessionEventKind::AUTHENTICATED:
      return std::string("Authenticated(") + auth_mode_name(auth_mode) + ")";
    case SessionEventKind::DEVICE_SESSION_READY:
      return std::string("DeviceSessionReady(") + keep_alive_name(keep_alive) + ")";
    case SessionEventKind::PROJECTION_REQUESTED:
      return "ProjectionRequested(" + std::to_string(port) + ")";
    case SessionEventKind::VIDEO_NEGOTIATED:
      return "VideoNegotiated(" + (video ? std::to_string(video->width) + "x" +
                                             std::to_string(video->height) + "@" +
                                             std::to_string(video->fps)
                                       : std::string("null")) +
             ")";
    case SessionEventKind::PLAY_ACCEPTED:
      return "PlayAccepted";
    case SessionEventKind::VIDEO_STARTED:
      return "VideoStarted(" + (video ? std::to_string(video->width) + "x" +
                                            std::to_string(video->height) + "@" +
                                            std::to_string(video->fps)
                                      : std::string("null")) +
             ")";
    case SessionEventKind::PROJECTION_PAUSED:
      return "ProjectionPaused";
    case SessionEventKind::DIAGNOSTIC:
      return std::string("Diagnostic(") + layer_name(layer) + ": " + text + ")";
    case SessionEventKind::ENDED:
      // 注意：成员函数也叫 to_string，未限定的名字会查到它自己（无参）——这里必须写全名。
      return "Ended(" + hicar7::session::to_string(reason) + ")";
  }
  return "?";
}

} // namespace hicar7::session
