// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/auth/HiCarAuthSession.kt、AccessoryAuthenticator.kt。
#include "auth/hicar_auth_session.h"

#include "common/error.h"
#include "common/utf8.h"

#include <string>
#include <vector>

namespace hicar7::auth {
namespace {

using hichain::CompactJson;
using hichain::exact_string;
using hichain::object_value;
using hichain::parse_json_object;
using hichain::strict_int;
using hichain::strict_int_field;

bool is_printable_ascii(const std::string& text) {
  if (text.empty()) return false;
  for (char c : text) {
    if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7E) return false;
  }
  return true;
}

bool is_valid_auth_id(const std::string& id) {
  return id.size() <= AccessoryAuthConfig::MAX_AUTH_ID_BYTES && is_printable_ascii(id);
}

// 布尔字段：缺失、是字符串、或是别的类型都抛（对应上游 booleanField）。
bool boolean_field(const common::JsonValue& object, const std::string& name) {
  const common::JsonValue* value = object.is_object() ? object.find(name) : nullptr;
  if (value == nullptr || value->kind() != common::JsonValue::Kind::Bool) {
    throw common::MalformedMessage(name + " 必须是布尔值");
  }
  return value->as_bool();
}

Bytes to_bytes(const std::string& text) { return Bytes(text.begin(), text.end()); }

std::string code_text(std::optional<std::int32_t> code) {
  if (!code) return "无消息码";
  static const char* kHex = "0123456789ABCDEF";
  const int value = *code;
  std::string out = "0x";
  for (int shift = 12; shift >= 0; shift -= 4) {
    out.push_back(kHex[(value >> shift) & 0xF]);
  }
  return out;
}

} // namespace

// ── AuthFailure

std::string AuthFailure::to_string() const {
  switch (kind) {
    case AuthFailureKind::LOCAL:
      return std::string("Local(") + hc_error_name(local_error) + "=" +
             std::to_string(static_cast<int>(local_error)) + ")";
    case AuthFailureKind::PEER:
      return "Peer(" + std::to_string(peer_error_code) + ")";
    case AuthFailureKind::NOT_TRUSTED:
      return "NotTrusted";
    case AuthFailureKind::UNSUPPORTED_CONNECTION:
      return "UnsupportedConnection";
    case AuthFailureKind::CONNECTION_CLOSED:
      return std::string("ConnectionClosed(incompleteMessage=") + (incomplete_message ? "true" : "false") + ")";
  }
  return "?";
}

// ── AccessoryAuthConfig

void AccessoryAuthConfig::require_auth_id(const std::string& id, const char* what) {
  if (id.size() < 1 || id.size() > MAX_AUTH_ID_BYTES || !is_printable_ascii(id)) {
    throw common::RangeError(std::string(what) + " 必须是 1～64 个可打印 ASCII 字符");
  }
}

AccessoryAuthConfig AccessoryAuthConfig::make(common::AuthServiceIdentity service,
                                             std::string self_auth_id, std::string peer_auth_id,
                                             std::optional<std::string> pin) {
  require_auth_id(self_auth_id, "selfAuthId");
  require_auth_id(peer_auth_id, "peerAuthId");
  if (service.package_name.size() > MAX_SERVICE_FIELD_BYTES ||
      service.service_type.size() > MAX_SERVICE_FIELD_BYTES) {
    throw common::RangeError("packageName/serviceType 过长");
  }
  if (pin) {
    if (pin->size() < 1 || pin->size() > MAX_PIN_BYTES || !is_printable_ascii(*pin)) {
      throw common::RangeError("连接码必须是 1～16 个可打印 ASCII 字符");
    }
  }
  AccessoryAuthConfig config;
  config.service = std::move(service);
  config.self_auth_id = std::move(self_auth_id);
  config.peer_auth_id = std::move(peer_auth_id);
  config.pin = std::move(pin);
  return config;
}

// ── AuthJsonFramer

std::vector<std::string> AuthJsonFramer::feed(const std::uint8_t* bytes, std::size_t offset,
                                             std::size_t length) {
  if (offset > length) throw common::RangeError("范围非法");
  std::vector<std::string> messages;
  constexpr std::uint8_t kSpace = 0x20, kTab = 0x09, kLf = 0x0A, kCr = 0x0D;
  constexpr std::uint8_t kQuote = 0x22, kBackslash = 0x5C;
  constexpr std::uint8_t kOpenBrace = 0x7B, kCloseBrace = 0x7D;
  constexpr std::uint8_t kOpenBracket = 0x5B, kCloseBracket = 0x5D;

  for (std::size_t i = offset; i < offset + length; ++i) {
    const std::uint8_t b = bytes[i];
    if (!started_) {
      if (b == kSpace || b == kTab || b == kLf || b == kCr) continue;
      if (b != kOpenBrace) throw common::MalformedMessage("认证消息必须是 JSON 对象");
      started_ = true;
      depth_ = 0;
      in_string_ = false;
      escaped_ = false;
    }
    current_.push_back(b);
    if (current_.size() > max_message_bytes_) {
      throw common::MalformedMessage("认证消息超过 " + std::to_string(max_message_bytes_) + " 字节");
    }
    if (in_string_) {
      if (escaped_) {
        escaped_ = false;
      } else if (b == kBackslash) {
        escaped_ = true;
      } else if (b == kQuote) {
        in_string_ = false;
      }
      continue;
    }
    switch (b) {
      case kQuote:
        in_string_ = true;
        break;
      case kOpenBrace:
      case kOpenBracket:
        ++depth_;
        break;
      case kCloseBrace:
      case kCloseBracket:
        --depth_;
        if (depth_ == 0) {
          try {
            messages.push_back(common::Utf8::decode_strict(current_));
          } catch (const common::Utf8Error&) {
            throw common::MalformedMessage("认证消息不是合法的 UTF-8");
          }
          current_.clear();
          started_ = false;
        }
        break;
      default:
        break;
    }
  }
  return messages;
}

// ── PinCodes

bool PinCodes::is_valid(const std::string& pin) {
  if (pin.size() != LENGTH) return false;
  for (char c : pin) {
    if (c < '0' || c > '9') return false;
  }
  return true;
}

std::string PinCodes::random(RandomSource& random) {
  const Bytes raw = random.next(4);
  std::uint32_t value = 0;
  for (std::uint8_t b : raw) value = (value << 8) | b;
  const std::string digits = std::to_string(value % 1000000u);
  return std::string(LENGTH - digits.size(), '0') + digits;
}

// ── 其他

std::string auth_mode_name(AuthMode mode) {
  return mode == AuthMode::PIN_PAIRING ? "PIN_PAIRING" : "TRUSTED_RECONNECT";
}

HiCarAuthConfig HiCarAuthConfig::make(common::AuthServiceIdentity service, std::string self_auth_id,
                                      std::string envelope_version, std::optional<std::string> pin,
                                      bool usb_connection) {
  AccessoryAuthConfig::require_auth_id(self_auth_id, "selfAuthId");
  if (envelope_version.empty()) throw common::RangeError("envelopeVersion 不能为空");
  if (pin && !PinCodes::is_valid(*pin)) throw common::RangeError("连接码必须是 6 位 ASCII 数字");
  if (!usb_connection && !pin) {
    throw common::RangeError("无线认证必须给出当前连接码（二维码和屏幕上显示的那一个）");
  }
  HiCarAuthConfig config;
  config.service = std::move(service);
  config.self_auth_id = std::move(self_auth_id);
  config.envelope_version = std::move(envelope_version);
  config.pin = std::move(pin);
  config.usb_connection = usb_connection;
  return config;
}

std::string to_string(const AccessoryAction& action) {
  return std::visit(
      [](const auto& concrete) -> std::string {
        using T = std::decay_t<decltype(concrete)>;
        if constexpr (std::is_same_v<T, AccessorySend>) {
          return "Send(" + std::to_string(concrete.message.size()) + " 字符)";
        } else if constexpr (std::is_same_v<T, AccessoryProgress>) {
          return "Progress(" + std::to_string(concrete.result) + ")";
        } else if constexpr (std::is_same_v<T, AccessorySucceeded>) {
          return "Succeeded(sessionKey=" + std::to_string(concrete.session_key.size()) + " 字节)";
        } else {
          return "Failed(" + concrete.failure.to_string() + ")";
        }
      },
      action);
}

std::string to_string(const HiCarAuthAction& action) {
  return std::visit(
      [](const auto& concrete) -> std::string {
        using T = std::decay_t<decltype(concrete)>;
        if constexpr (std::is_same_v<T, HiCarAuthSend>) {
          return "Send(" + std::to_string(concrete.bytes.size()) + " 字节)";
        } else if constexpr (std::is_same_v<T, HiCarAuthHandshakeAnswered>) {
          return "HandshakeAnswered(mode=" + auth_mode_name(concrete.mode) + ")";
        } else if constexpr (std::is_same_v<T, HiCarAuthSucceeded>) {
          return "Succeeded(mode=" + auth_mode_name(concrete.mode) + ", sessionKey=" +
                 std::to_string(concrete.session_key.size()) + " 字节)";
        } else if constexpr (std::is_same_v<T, HiCarAuthFailed>) {
          return "Failed(" + concrete.failure.to_string() + ")";
        } else {
          return "Note(" + concrete.text + ")";
        }
      },
      action);
}

// ── HiCarAuthSession

HiCarAuthSession::HiCarAuthSession(HiCarAuthConfig config, AccessoryAuthenticatorFactory authenticators,
                                   RandomSource& random, DeviceInfo device_info)
    : config_(std::move(config)),
      authenticators_(std::move(authenticators)),
      random_(random),
      device_info_(std::move(device_info)) {}

std::vector<HiCarAuthAction> HiCarAuthSession::feed(const std::uint8_t* bytes, std::size_t offset,
                                                    std::size_t length) {
  if (finished_) return {};
  try {
    std::vector<HiCarAuthAction> actions;
    for (const std::string& message : framer_.feed(bytes, offset, length)) {
      if (finished_) break;
      std::vector<HiCarAuthAction> more = on_json_message(message);
      for (HiCarAuthAction& action : more) actions.push_back(std::move(action));
    }
    return actions;
  } catch (const common::MalformedMessage&) {
    finished_ = true;
    throw;
  }
}

std::vector<HiCarAuthAction> HiCarAuthSession::on_connection_closed() {
  if (finished_) return {};
  finished_ = true;
  return {HiCarAuthFailed{AuthFailure::connection_closed(framer_.has_pending_data())}};
}

std::vector<HiCarAuthAction> HiCarAuthSession::on_json_message(const std::string& text) {
  const common::JsonValue root = parse_json_object(text, "认证外层消息");
  const std::optional<std::int32_t> oper_type = strict_int_field(root, "oper_type");
  if (!oper_type) throw common::MalformedMessage("缺少整数 oper_type");
  const std::optional<std::string> data = exact_string(root, "data");
  if (!data) throw common::MalformedMessage("缺少字符串 data");
  if (*oper_type == kOperHandshake) return on_handshake(root, *data);
  if (*oper_type == kOperHiChain) return on_hi_chain(*data);
  throw common::MalformedMessage("不支持的 oper_type: " + std::to_string(*oper_type));
}

std::vector<HiCarAuthAction> HiCarAuthSession::on_handshake(const common::JsonValue& root,
                                                            const std::string& data) {
  const common::JsonValue body = parse_json_object(data, "设备握手");
  const bool has_pin = boolean_field(body, "has_pin");
  const bool usb_connection = boolean_field(body, "usb_connection");
  const std::optional<std::string> version = exact_string(root, "version");
  // 诊断只记这几个标志，不记 deviceId。
  const std::string flags = "has_pin=" + std::string(has_pin ? "true" : "false") +
                            "，usb_connection=" + std::string(usb_connection ? "true" : "false") +
                            "，version=" + (version ? *version : "无");
  const std::optional<PhoneHandshake> previous = handshake_;
  if (previous && (hi_chain_seen_ || handshakes_ >= kMaxHandshakes)) {
    const std::string why = hi_chain_seen_ ? "认证数据已经开始交换"
                                           : "这条连接上已经握手 " + std::to_string(handshakes_) + " 次";
    throw common::MalformedMessage(
        "本轮认证出现重复的设备握手（上次 has_pin=" + std::string(previous->has_pin ? "true" : "false") +
        "；这次 " + flags + "；" + why + "）");
  }
  const std::optional<std::string> device_id_text = exact_string(body, "deviceId");
  if (!device_id_text || !is_valid_auth_id(*device_id_text)) {
    throw common::MalformedMessage("deviceId 必须是 1～64 个可打印 ASCII 字符");
  }
  if (previous && *device_id_text != previous->device_id) {
    throw common::MalformedMessage(
        "重发的设备握手换了 deviceId（上次 has_pin=" + std::string(previous->has_pin ? "true" : "false") +
        "；这次 " + flags + "）");
  }
  ++handshakes_;
  std::vector<HiCarAuthAction> actions;
  if (previous) {
    actions.push_back(HiCarAuthNote{
        "手机在认证数据交换之前重发了设备握手（第 " + std::to_string(handshakes_) + " 次；上次 has_pin=" +
        std::string(previous->has_pin ? "true" : "false") + "），按这次的握手重新应答"});
  }
  authenticator_.reset();
  mode_.reset();
  PhoneHandshake phone;
  phone.device_id = *device_id_text;
  phone.has_pin = has_pin;
  phone.usb_connection = usb_connection;
  phone.version = version;
  phone.data = body;
  handshake_ = phone;
  if (usb_connection != config_.usb_connection) {
    // 有线会话收到无线握手，或反过来：两边对连接方式的理解不一致。
    finished_ = true;
    actions.push_back(HiCarAuthNote{"手机握手：" + flags});
    actions.push_back(HiCarAuthFailed{AuthFailure::unsupported_connection()});
    return actions;
  }
  std::optional<std::string> pin;
  if (has_pin) {
    if (config_.pin) {
      pin = config_.pin;
    } else {
      if (!generated_pin_) generated_pin_ = PinCodes::random(random_);
      pin = generated_pin_;
    }
  }
  std::unique_ptr<AccessoryAuthenticator> auth =
      authenticators_(AccessoryAuthConfig::make(config_.service, config_.self_auth_id, phone.device_id, pin));
  const std::string note = "手机握手：" + flags + "；本机有这台手机的配对记录=" +
                           std::string(auth->peer_trusted() ? "true" : "false");
  if (!has_pin && !auth->peer_trusted()) {
    // 手机要求免码回连，但本机没有它的信任记录：不回应答，由上层断开。
    finished_ = true;
    actions.push_back(HiCarAuthNote{note});
    actions.push_back(HiCarAuthFailed{AuthFailure::not_trusted()});
    return actions;
  }
  authenticator_ = std::move(auth);
  const AuthMode auth_mode = has_pin ? AuthMode::PIN_PAIRING : AuthMode::TRUSTED_RECONNECT;
  mode_ = auth_mode;
  const std::string info = CompactJson::write_string_map(device_info_(phone));
  std::string response = envelope_head(kOperHandshake, info);
  response += ",\"usb_connection\":";
  response += config_.usb_connection ? "true" : "false";
  // 无线时手机已经从二维码或用户输入拿到连接码，车机不下发。
  if (pin && config_.usb_connection) response += ",\"pin_code\":" + CompactJson::quote(*pin);
  response += '}';

  actions.push_back(HiCarAuthNote{note});
  actions.push_back(HiCarAuthSend{to_bytes(response)});
  actions.push_back(HiCarAuthHandshakeAnswered{to_bytes(phone.device_id), auth_mode, pin});
  return actions;
}

std::vector<HiCarAuthAction> HiCarAuthSession::on_hi_chain(const std::string& data) {
  if (!authenticator_) throw common::MalformedMessage("设备握手之前收到认证数据");
  hi_chain_seen_ = true;
  const std::string received = [&data]() -> std::string {
    try {
      const common::JsonValue parsed = parse_json_object(data, "认证库消息");
      return code_text(strict_int_field(parsed, "message"));
    } catch (const common::MalformedMessage&) {
      return "无法解析的消息";
    }
  }();

  std::vector<std::string> replies;
  std::vector<HiCarAuthAction> actions;
  for (AccessoryAction& action : authenticator_->on_message(data)) {
    if (auto* send = std::get_if<AccessorySend>(&action)) {
      // 认证库消息先规整成紧凑 JSON 再放进 data。
      const common::JsonValue parsed = parse_json_object(send->message, "认证库消息");
      replies.push_back(code_text(strict_int_field(parsed, "message")));
      const std::string inner = CompactJson::write(parsed);
      actions.push_back(HiCarAuthSend{to_bytes(envelope_head(kOperHiChain, inner) + "}")});
    } else if (std::get_if<AccessoryProgress>(&action)) {
      // 进度不影响外层
    } else if (auto* succeeded = std::get_if<AccessorySucceeded>(&action)) {
      finished_ = true;
      HiCarAuthSucceeded out;
      out.session_key = succeeded->session_key;
      out.peer_auth_id = to_bytes(handshake_->device_id);
      out.mode = *mode_;
      out.phone_version = handshake_->version;
      actions.push_back(std::move(out));
    } else if (auto* failed = std::get_if<AccessoryFailed>(&action)) {
      finished_ = true;
      actions.push_back(HiCarAuthFailed{failed->failure});
    }
  }
  std::string answer = "不回";
  if (!replies.empty()) {
    answer = "回 ";
    for (std::size_t i = 0; i < replies.size(); ++i) {
      if (i != 0) answer += "、";
      answer += replies[i];
    }
  }
  actions.insert(actions.begin(),
                 HiCarAuthNote{"认证库消息：收到 " + received + "，" + answer});
  return actions;
}

std::string HiCarAuthSession::envelope_head(int oper_type, const std::string& data) const {
  return "{\"version\":" + CompactJson::quote(config_.envelope_version) +
         ",\"discover_type\":" + std::to_string(kDiscoverType) +
         ",\"oper_type\":" + std::to_string(oper_type) + ",\"data\":" + CompactJson::quote(data);
}

} // namespace hicar7::auth
