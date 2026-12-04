// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/auth/KotlinAccessoryAuthenticator.kt。
#include "auth/accessory_authenticator.h"

#include "auth/ed25519.h"
#include "common/error.h"

#include <string>
#include <utility>

namespace hicar7::auth {
namespace {

using hichain::field;
using hichain::number_as_int;
using hichain::parse_json_object;
using hichain::strict_int;

Bytes to_bytes(const std::string& text) { return Bytes(text.begin(), text.end()); }

bool is_sts_operation(int op) {
  return op == HcOperation::AUTHENTICATE || op == HcOperation::ADD_AUTHINFO ||
         op == HcOperation::REMOVE_AUTHINFO || op == HcOperation::UNBIND ||
         op == HcOperation::SEC_CLONE_OP;
}

// 本机长期身份：已有就用已有的，否则从随机源取 32 字节种子新建（只在内存里）。
LocalIdentity resolve_identity(TrustStore& store, const ServiceId& service_id, const Bytes& auth_id,
                               RandomSource& random) {
  const std::optional<LocalIdentity> existing = store.find_local_identity(service_id, auth_id);
  if (existing) return *existing;
  return LocalIdentity(service_id, auth_id, random.next(Ed25519::SEED_BYTES));
}

} // namespace

KotlinAccessoryAuthenticator::KotlinAccessoryAuthenticator(AccessoryAuthConfig config,
                                                           TrustStore& trust_store,
                                                           RandomSource& random)
    : service_id_(ServiceId::of(config.service)),
      self_id_(to_bytes(config.self_auth_id)),
      peer_id_(to_bytes(config.peer_auth_id)),
      trust_store_(trust_store),
      random_(random),
      identity_(resolve_identity(trust_store_, service_id_, self_id_, random_)) {
  if (config.pin) pin_ = to_bytes(*config.pin);
  peer_trusted_ = trust_store_.find_peer(service_id_, peer_id_).has_value();
}

AccessoryAuthenticatorFactory KotlinAccessoryAuthenticator::factory(TrustStore& trust_store,
                                                                   RandomSource& random) {
  return [&trust_store, &random](const AccessoryAuthConfig& config) -> std::unique_ptr<AccessoryAuthenticator> {
    return std::make_unique<KotlinAccessoryAuthenticator>(config, trust_store, random);
  };
}

std::vector<AccessoryAction> KotlinAccessoryAuthenticator::on_message(const std::string& message) {
  if (finished_) return {};
  common::JsonValue root;
  int code = 0;
  try {
    root = parse_json_object(message, "认证消息");
    const std::optional<std::int32_t> parsed = strict_int(root.is_object() ? root.find("message") : nullptr);
    if (!parsed) throw common::MalformedMessage("认证消息缺少整数 message 字段");
    code = *parsed;
  } catch (const common::MalformedMessage&) {
    finish();
    throw;
  }
  if (code == HiChainCode::INFORM_MESSAGE) {
    // 对端的错误通知：认证结束，不回包（否则双方会互发通知）。识别错误通知时字段名区分大小写。
    int error_code = static_cast<int>(HcError::INPUT_ERROR);
    if (root.is_object()) {
      const common::JsonValue* payload = root.find("payload");
      if (payload != nullptr && payload->is_object()) {
        const std::optional<std::int32_t> value = number_as_int(payload->find("errorCode"));
        if (value) error_code = *value;
      }
    }
    finish();
    return {AccessoryFailed{AuthFailure::peer(error_code)}};
  }
  return receive(root);
}

std::vector<AccessoryAction> KotlinAccessoryAuthenticator::receive(const common::JsonValue& root) {
  std::vector<AccessoryAction> actions;
  int received_code = 0;
  std::optional<std::string> reply;
  std::optional<HcError> error;
  bool silent = false;
  try {
    // 认证库按不区分大小写的字段名重新读 message（与入口处的区分大小写检查各自独立）。
    const std::optional<std::int32_t> code_value = number_as_int(field(root, "message"));
    const int code = code_value ? *code_value : -1;
    const Parsed parsed = deserialize(code, root);
    received_code = code;
    const Nav nav = navigate(code);
    check_message_support(nav, parsed);
    build_object(nav);
    reply = process(parsed);
  } catch (const HcFailure& failure) {
    error = failure.error();
  } catch (const SilentFailure& failure) {
    error = failure.error();
    silent = true;
  }
  if (error) {
    if (!silent) actions.push_back(AccessorySend{HiChainBuild::inform(static_cast<int>(*error))});
    last_state_ = state_;
    state_ = State::OVER;
    finish();
    actions.push_back(AccessoryFailed{AuthFailure::local(*error)});
    return actions;
  }
  actions.push_back(AccessorySend{*reply});
  set_result(received_code, actions);
  return actions;
}

KotlinAccessoryAuthenticator::Parsed KotlinAccessoryAuthenticator::deserialize(
    int code, const common::JsonValue& root) {
  // 原库把 -1 当作「没取到 message」；payload 字段缺失也在识别消息类型之前就失败。
  // 注意：这里按**不区分大小写**取 payload（探针 field-case-pake-request / field-case-confirm 要求如此），
  // 而上面的 0x8080 分支按原样区分大小写（探针 field-case-inform 要求如此）。
  if (code == -1) throw HcFailure(HcError::BUILD_OBJECT_FAILED);
  const JsonValue* payload_element = root.is_object() ? field(root, "payload") : nullptr;
  if (payload_element == nullptr) throw HcFailure(HcError::BUILD_OBJECT_FAILED);
  const auto parse = [&payload_element](auto&& block) {
    if (!payload_element->is_object()) throw HcFailure(HcError::BUILD_OBJECT_FAILED);
    try {
      return block(*payload_element);
    } catch (const common::MalformedMessage&) {
      throw HcFailure(HcError::BUILD_OBJECT_FAILED);
    }
  };

  Parsed parsed;
  switch (code) {
    case HiChainCode::PAKE_REQUEST:
      parsed.kind = Parsed::Kind::PAKE_START;
      parsed.pake_start = parse([&](const common::JsonValue& payload) {
        return HiChainParse::pake_request(payload);
      });
      return parsed;
    case HiChainCode::PAKE_CLIENT_CONFIRM:
      parsed.kind = Parsed::Kind::PAKE_END;
      parsed.pake_end = parse([&](const common::JsonValue& payload) {
        return HiChainParse::pake_client_confirm(payload);
      });
      return parsed;
    case HiChainCode::EXCHANGE_REQUEST:
      parsed.kind = Parsed::Kind::EXCHANGE;
      parsed.exchange = parse([&](const common::JsonValue& payload) {
        return HiChainParse::exchange(payload);
      });
      return parsed;
    case HiChainCode::AUTH_START_REQUEST:
      parsed.kind = Parsed::Kind::STS_START;
      parsed.sts_start = parse([&](const common::JsonValue& payload) {
        return HiChainParse::auth_start_request(payload);
      });
      return parsed;
    case HiChainCode::AUTH_ACK_REQUEST:
      parsed.kind = Parsed::Kind::STS_END;
      parsed.sts_end = parse([&](const common::JsonValue& payload) {
        return HiChainParse::auth_ack_request(payload);
      });
      return parsed;
    case HiChainCode::PAKE_RESPONSE:
    case HiChainCode::PAKE_SERVER_CONFIRM_RESPONSE:
    case HiChainCode::EXCHANGE_RESPONSE:
    case HiChainCode::AUTH_START_RESPONSE:
    case HiChainCode::AUTH_ACK_RESPONSE:
      parse([&](const common::JsonValue& payload) {
        HiChainParse::validate_response(code, payload);
        return 0;
      });
      parsed.kind = Parsed::Kind::RESPONSE;
      parsed.response_code = code;
      return parsed;
    // 授权增删、安全克隆不支持：按「解析失败」处理。
    case HiChainCode::ADD_AUTHINFO_REQUEST:
    case HiChainCode::REMOVE_AUTHINFO_REQUEST:
    case HiChainCode::ADD_AUTHINFO_RESPONSE:
    case HiChainCode::REMOVE_AUTHINFO_RESPONSE:
    case HiChainCode::SEC_CLONE_START_REQUEST:
    case HiChainCode::SEC_CLONE_ACK_REQUEST:
      throw HcFailure(HcError::BUILD_OBJECT_FAILED);
    default:
      throw HcFailure(HcError::UNKNOW_MESSAGE);
  }
}

KotlinAccessoryAuthenticator::Nav KotlinAccessoryAuthenticator::navigate(int code) const {
  Nav nav;
  switch (code & 0x7FFF) {
    case HiChainCode::PAKE_REQUEST:
    case HiChainCode::PAKE_CLIENT_CONFIRM:
      nav.modular = Modular::PAKE;
      break;
    case HiChainCode::EXCHANGE_REQUEST:
      nav.modular = Modular::EXCHANGE;
      break;
    case HiChainCode::AUTH_START_REQUEST:
    case HiChainCode::AUTH_ACK_REQUEST:
      nav.modular = Modular::STS;
      break;
    default:
      nav.modular = Modular::OTHER;
      break;
  }
  nav.step = code & 0xF;
  nav.is_request = (code & 0x8000) == 0;
  return nav;
}

void KotlinAccessoryAuthenticator::check_message_support(const Nav& nav, const Parsed& parsed) {
  const bool state_ok =
      (nav.modular == Modular::PAKE || nav.modular == Modular::STS)
          ? (state_ == State::INIT || state_ == State::KEY_AGREEMENT ||
             last_state_ == State::INIT || last_state_ == State::KEY_AGREEMENT)
          : (state_ == State::KEY_AGREEMENT || state_ == State::OPERATION ||
             last_state_ == State::KEY_AGREEMENT || last_state_ == State::OPERATION);
  if (!state_ok) throw HcFailure(HcError::STATE_ERROR);

  int op = HcOperation::NO_OPERATION;
  if (parsed.kind == Parsed::Kind::PAKE_START) {
    const int candidate = parsed.pake_start.operation_code;
    op = (candidate == HcOperation::BIND || candidate == HcOperation::AUTH_KEY_AGREEMENT)
             ? candidate
             : kInvalidOperation;
  } else if (parsed.kind == Parsed::Kind::STS_START) {
    const int candidate = parsed.sts_start.operation_code;
    op = is_sts_operation(candidate) ? candidate : kInvalidOperation;
  }
  if (op == kInvalidOperation) throw HcFailure(HcError::OPERATION_CODE_ERROR);
  if (op == HcOperation::NO_OPERATION) {
    if (!is_legal(operation_code_, nav.modular)) throw HcFailure(HcError::MESSAGE_INCONSISTENCY);
  } else {
    if (!confirm(op)) throw HcFailure(HcError::SERVICE_CONFIRM_ERROR);
    operation_code_ = op;
  }
}

bool KotlinAccessoryAuthenticator::confirm(int op) const {
  if (op == HcOperation::BIND) return pin_.has_value();
  if (op == HcOperation::AUTHENTICATE) return peer_trusted_;
  return false;
}

bool KotlinAccessoryAuthenticator::is_legal(int op, Modular modular) const {
  switch (modular) {
    case Modular::PAKE:
      return op == HcOperation::BIND || op == HcOperation::AUTH_KEY_AGREEMENT;
    case Modular::EXCHANGE:
      return op == HcOperation::BIND;
    case Modular::STS:
      return is_sts_operation(op);
    case Modular::OTHER:
      return false;
  }
  return false;
}

void KotlinAccessoryAuthenticator::build_object(const Nav& nav) {
  switch (nav.modular) {
    case Modular::PAKE:
      if (nav.is_request) {
        if (!pake_) {
          if (sts_) throw HcFailure(HcError::REPEATED_REFERENCE);
          pake_ = std::make_unique<PakeServer>(pin_.value_or(Bytes{}), SESSION_KEY_LENGTH, self_id_, random_);
        }
      } else if (!pake_client_built_) {
        if (sts_) throw HcFailure(HcError::REPEATED_REFERENCE);
        pake_client_built_ = true;
      }
      return;
    case Modular::STS:
      if (nav.is_request) {
        if (!sts_) {
          if (pake_ || pake_client_built_) throw HcFailure(HcError::REPEATED_REFERENCE);
          sts_ = std::make_unique<StsServer>(
              self_id_, peer_id_, SESSION_KEY_LENGTH, identity_, random_,
              [this]() -> std::optional<Bytes> {
                const std::optional<TrustedPeer> peer = trust_store_.find_peer(service_id_, peer_id_);
                if (!peer) return std::nullopt;
                return peer->public_key();
              });
        }
      } else {
        // 车机一侧没有 STS 客户端；能走到这里时 STS 服务端必然已存在，原库在此报互斥。
        throw HcFailure(HcError::REPEATED_REFERENCE);
      }
      return;
    case Modular::EXCHANGE:
    case Modular::OTHER:
      return;
  }
}

std::string KotlinAccessoryAuthenticator::process(const Parsed& parsed) {
  switch (parsed.kind) {
    case Parsed::Kind::PAKE_START:
      return pake_->start_response(parsed.pake_start);
    case Parsed::Kind::PAKE_END: {
      const std::string reply = pake_->end_response(parsed.pake_end);
      session_key_ = pake_->service_key();
      return reply;
    }
    case Parsed::Kind::EXCHANGE:
      return exchange(parsed.exchange);
    case Parsed::Kind::STS_START:
      return sts_->start_response(parsed.sts_start);
    case Parsed::Kind::STS_END: {
      const std::string reply = sts_->end_response(parsed.sts_end);
      session_key_ = sts_->service_key();
      return reply;
    }
    case Parsed::Kind::RESPONSE:
      switch (parsed.response_code) {
        case HiChainCode::PAKE_RESPONSE:
        case HiChainCode::PAKE_SERVER_CONFIRM_RESPONSE:
          // 应答类消息会落到新建的客户端子对象上，它还在初始态，原库报协议状态错误。
          throw HcFailure(HcError::PROTOCOL_STATE_ERROR);
        case HiChainCode::EXCHANGE_RESPONSE:
          // 原库在这里会空指针崩溃，不回包；这里同样不回包，按失败结束。
          throw SilentFailure(HcError::PAKE_OBJECT_ERROR);
        default:
          throw HcFailure(HcError::INNER_ERROR);
      }
  }
  throw HcFailure(HcError::INNER_ERROR);
}

std::string KotlinAccessoryAuthenticator::exchange(const ExchangeMessage& request) {
  if (!pake_) throw HcFailure(HcError::PAKE_OBJECT_ERROR);
  const ExchangeServer::Result result =
      ExchangeServer::respond(*pake_, request, identity_, random_);
  std::optional<TrustedPeer> peer;
  try {
    peer = TrustedPeer(service_id_, result.peer_auth_id, result.peer_public_key);
  } catch (const std::exception&) {
    throw HcFailure(HcError::SAVE_LTPK_FAILED);
  }
  try {
    trust_store_.commit_pairing(identity_, *peer);
  } catch (const std::exception&) {
    throw HcFailure(HcError::SAVE_LTPK_FAILED);
  }
  return result.response;
}

void KotlinAccessoryAuthenticator::set_result(int received_code,
                                             std::vector<AccessoryAction>& actions) {
  int mapped = 0;
  State target = State::INIT;
  bool has_mapping = true;
  switch (received_code) {
    case HiChainCode::PAKE_REQUEST:
    case HiChainCode::AUTH_START_REQUEST:
      mapped = HcResult::KEY_AGREEMENT_PROCESSING;
      target = State::KEY_AGREEMENT;
      break;
    case HiChainCode::PAKE_CLIENT_CONFIRM:
    case HiChainCode::AUTH_ACK_REQUEST:
      mapped = HcResult::KEY_AGREEMENT_END;
      target = State::OPERATION;
      break;
    case HiChainCode::EXCHANGE_REQUEST:
      mapped = HcResult::END_SUCCESS;
      target = State::OVER;
      break;
    default:
      has_mapping = false;
      break;
  }
  if (!has_mapping) return;

  int result = mapped;
  if (target == State::OPERATION &&
      (operation_code_ == HcOperation::AUTHENTICATE || operation_code_ == HcOperation::AUTH_KEY_AGREEMENT)) {
    if (state_ != State::OVER) {
      last_state_ = state_;
      state_ = State::OVER;
    }
    result = HcResult::END_SUCCESS;
  } else {
    if (state_ != target) {
      last_state_ = state_;
      state_ = target;
    }
  }
  if (result == HcResult::END_SUCCESS) {
    const std::optional<Bytes> key = session_key_;
    session_key_.reset();
    finish();
    if (key && key->size() == SESSION_KEY_LENGTH) {
      actions.push_back(AccessorySucceeded{*key});
    } else {
      actions.push_back(AccessoryFailed{AuthFailure::local(HcError::INNER_ERROR)});
    }
  } else {
    actions.push_back(AccessoryProgress{result});
  }
}

void KotlinAccessoryAuthenticator::finish() {
  finished_ = true;
  if (pake_) pake_->wipe();
  if (sts_) sts_->wipe();
}

} // namespace hicar7::auth
