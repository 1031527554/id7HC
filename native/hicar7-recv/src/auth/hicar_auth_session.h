// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/auth/：
//   AccessoryAuthenticator.kt（接口、配置、动作、失败原因、工厂）
//   HiCarAuthSession.kt（外层 oper_type 会话、分帧、连接码）
//
// 两层结构（与上游一致）：
//   · AccessoryAuthenticator：认证库（HiChain）一层的接口，默认实现见 accessory_authenticator.h；
//   · HiCarAuthSession：承载它的外层 JSON 消息（oper_type 1 握手 / 3 认证数据），负责分帧与拼装。
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "auth/hichain_messages.h"
#include "auth/random.h"
#include "auth/trust_store.h"
#include "common/bytes.h"
#include "common/identity.h"
#include "common/json.h"

namespace hicar7::auth {

using common::Bytes;

// ── 认证失败原因（AccessoryAuthenticator.kt:106-134）
enum class AuthFailureKind {
  LOCAL,                  // 本机按认证库规则判定失败（error 即要发给对端的错误码）
  PEER,                   // 手机发来 0x8080 错误通知
  NOT_TRUSTED,            // 手机要求免码回连，但本机没有它的长期信任记录
  UNSUPPORTED_CONNECTION, // 握手声明的 usb_connection 与本会话配置不一致
  CONNECTION_CLOSED,      // 认证还没结束，认证 TCP 就断了
};

struct AuthFailure {
  AuthFailureKind kind = AuthFailureKind::LOCAL;
  HcError local_error = HcError::OK;
  int peer_error_code = 0;
  bool incomplete_message = false;

  static AuthFailure local(HcError error) { return AuthFailure{AuthFailureKind::LOCAL, error, 0, false}; }
  static AuthFailure peer(int code) { return AuthFailure{AuthFailureKind::PEER, HcError::OK, code, false}; }
  static AuthFailure not_trusted() { return AuthFailure{AuthFailureKind::NOT_TRUSTED, HcError::OK, 0, false}; }
  static AuthFailure unsupported_connection() {
    return AuthFailure{AuthFailureKind::UNSUPPORTED_CONNECTION, HcError::OK, 0, false};
  }
  static AuthFailure connection_closed(bool incomplete) {
    return AuthFailure{AuthFailureKind::CONNECTION_CLOSED, HcError::OK, 0, incomplete};
  }

  std::string to_string() const;
};

// ── 认证器动作（AccessoryAuthenticator.kt:83-103）
struct AccessorySend {
  std::string message;
};
struct AccessoryProgress {
  int result = 0;
};
struct AccessorySucceeded {
  Bytes session_key; // 16 字节，调用方用完应清零
};
struct AccessoryFailed {
  AuthFailure failure;
};
using AccessoryAction = std::variant<AccessorySend, AccessoryProgress, AccessorySucceeded, AccessoryFailed>;

std::string to_string(const AccessoryAction& action);

// ── 创建认证器所需的参数（AccessoryAuthConfig）
struct AccessoryAuthConfig {
  static constexpr std::size_t MAX_AUTH_ID_BYTES = 64;
  static constexpr std::size_t MAX_PIN_BYTES = 16;
  static constexpr std::size_t MAX_SERVICE_FIELD_BYTES = 256;

  common::AuthServiceIdentity service;
  std::string self_auth_id;
  std::string peer_auth_id;
  std::optional<std::string> pin;

  // 校验：身份 1～64 个可打印 ASCII；pin 指定时 1～16 个可打印 ASCII；服务身份字段不超长。
  static AccessoryAuthConfig make(common::AuthServiceIdentity service, std::string self_auth_id,
                                  std::string peer_auth_id, std::optional<std::string> pin);
  static void require_auth_id(const std::string& id, const char* what);

  bool has_pin() const { return pin.has_value(); }
};

// ── 认证器接口
class AccessoryAuthenticator {
public:
  virtual ~AccessoryAuthenticator() = default;

  // 本机是否已有这台手机的长期信任记录（决定能否免码回连）。创建时确定。
  virtual bool peer_trusted() const = 0;
  virtual bool is_finished() const = 0;

  // 处理一条手机发来的认证消息；消息不是 JSON 对象或 message 不是整数时抛 common::MalformedMessage
  //（认证随即结束，不回包）。
  virtual std::vector<AccessoryAction> on_message(const std::string& message) = 0;
};

using AccessoryAuthenticatorFactory =
    std::function<std::unique_ptr<AccessoryAuthenticator>(const AccessoryAuthConfig&)>;

// ── 认证 TCP 的分帧（AuthJsonFramer.kt）
//
// 这条连接上是一个接一个的 UTF-8 JSON 对象，没有长度头也没有换行：按字节跟踪括号深度与字符串状态，
// 深度回到 0 即得到一条完整消息；跨包的半条消息与半个 UTF-8 字符留到下次。
class AuthJsonFramer {
public:
  static constexpr std::size_t MAX_MESSAGE_BYTES = 10240;

  explicit AuthJsonFramer(std::size_t max_message_bytes = MAX_MESSAGE_BYTES)
      : max_message_bytes_(max_message_bytes) {}

  bool has_pending_data() const { return started_; }

  // 喂入任意切分的字节；返回这次凑齐的完整消息。格式不对抛 common::MalformedMessage。
  std::vector<std::string> feed(const std::uint8_t* bytes, std::size_t offset, std::size_t length);

private:
  std::size_t max_message_bytes_;
  Bytes current_;
  bool started_ = false;
  int depth_ = 0;
  bool in_string_ = false;
  bool escaped_ = false;
};

// ── 6 位连接码
struct PinCodes {
  static constexpr std::size_t LENGTH = 6;
  static bool is_valid(const std::string& pin);
  // 6 位数字（保留前导零）。与上游的差异：上游用 SecureRandom.nextInt(1_000_000)，
  // 这里从注入的随机源取 4 字节再取模——分布不同，但连接码不参与任何向量比对。
  static std::string random(RandomSource& random);
};

// ── 外层会话（HiCarAuthSession.kt）
enum class AuthMode {
  PIN_PAIRING,        // 首次连接：6 位连接码 + 长期身份交换
  TRUSTED_RECONNECT,  // 再次连接：用已保存的信任关系免码认证
};

std::string auth_mode_name(AuthMode mode);

struct HiCarAuthConfig {
  // 认证服务身份，来自身份资产。
  common::AuthServiceIdentity service;
  // 车机认证身份（ASCII 原文，1～64 字节）。
  std::string self_auth_id;
  // 车机应答外层 version 字段的取值（协议常量，由调用方提供）。
  std::string envelope_version;
  // 首次配对用的连接码；为 nullopt 时会话在需要时自己随机生成（只限有线）。
  // **无线时必须给出**（就是二维码里、屏幕上显示的那一个）。
  std::optional<std::string> pin;
  // 这条认证连接是不是有线（写进握手应答的 usb_connection）。默认有线。
  bool usb_connection = true;

  static HiCarAuthConfig make(common::AuthServiceIdentity service, std::string self_auth_id,
                              std::string envelope_version, std::optional<std::string> pin,
                              bool usb_connection = true);
};

// 手机的设备握手（oper_type=1）。data 是握手 data 的完整内容，供上层读取其他字段。
struct PhoneHandshake {
  std::string device_id;
  bool has_pin = false;
  bool usb_connection = false;
  std::optional<std::string> version;
  common::JsonValue data;
};

// 会话动作，按顺序执行。
struct HiCarAuthSend {
  Bytes bytes; // 写回认证 TCP（握手应答含连接码，不要写日志）
};
struct HiCarAuthHandshakeAnswered {
  Bytes peer_auth_id;
  AuthMode mode = AuthMode::PIN_PAIRING;
  std::optional<std::string> pin_code;
};
struct HiCarAuthSucceeded {
  Bytes session_key; // 16 字节会话密钥，不要写日志，用完清零
  Bytes peer_auth_id;
  AuthMode mode = AuthMode::PIN_PAIRING;
  std::optional<std::string> phone_version;
};
struct HiCarAuthFailed {
  AuthFailure failure;
};
struct HiCarAuthNote {
  std::string text; // 只用于诊断（不含 deviceId、连接码、密钥）
};
using HiCarAuthAction =
    std::variant<HiCarAuthSend, HiCarAuthHandshakeAnswered, HiCarAuthSucceeded, HiCarAuthFailed,
                 HiCarAuthNote>;

std::string to_string(const HiCarAuthAction& action);

class HiCarAuthSession {
public:
  using DeviceInfo = std::function<std::vector<std::pair<std::string, std::string>>(const PhoneHandshake&)>;

  HiCarAuthSession(HiCarAuthConfig config, AccessoryAuthenticatorFactory authenticators, RandomSource& random,
                   DeviceInfo device_info);

  bool is_finished() const { return finished_; }

  // 喂入认证 TCP 上收到的字节（可以是任意切分）。
  // 对端数据不合法（分帧、JSON、字段类型或消息顺序不对）抛 common::MalformedMessage，会话随即结束。
  std::vector<HiCarAuthAction> feed(const std::uint8_t* bytes, std::size_t offset, std::size_t length);

  // 认证 TCP 被关闭时调用。会话还没结束就按失败处理。
  std::vector<HiCarAuthAction> on_connection_closed();

  // 处理一条完整的外层 JSON 消息（测试与上层直接驱动用）。
  std::vector<HiCarAuthAction> on_json_message(const std::string& text);

private:
  std::vector<HiCarAuthAction> on_handshake(const common::JsonValue& root, const std::string& data);
  std::vector<HiCarAuthAction> on_hi_chain(const std::string& data);
  std::string envelope_head(int oper_type, const std::string& data) const;

  static constexpr int kOperHandshake = 1;
  static constexpr int kOperHiChain = 3;
  static constexpr int kDiscoverType = 1;
  static constexpr int kMaxHandshakes = 3;

  HiCarAuthConfig config_;
  AccessoryAuthenticatorFactory authenticators_;
  RandomSource& random_;
  DeviceInfo device_info_;
  AuthJsonFramer framer_;
  std::unique_ptr<AccessoryAuthenticator> authenticator_;
  std::optional<PhoneHandshake> handshake_;
  std::optional<AuthMode> mode_;
  bool hi_chain_seen_ = false;
  int handshakes_ = 0;
  std::optional<std::string> generated_pin_;
  bool finished_ = false;
};

} // namespace hicar7::auth
