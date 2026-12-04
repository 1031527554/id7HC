// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/auth/HcError.kt、hichain/HiChainMessages.kt。
#include "auth/hichain_messages.h"

#include "common/bytes.h"
#include "common/error.h"

#include <string>
#include <vector>

namespace hicar7::auth {
namespace {

common::MalformedMessage malformed() {
  return common::MalformedMessage("认证消息字段缺失或格式不对");
}

Bytes require_hex(const JsonValue& payload, const std::string& name, std::size_t max_bytes) {
  const std::optional<Bytes> value = hichain::hex_value(payload, name, max_bytes);
  if (!value) throw malformed();
  return *value;
}

int require_operation_code(const JsonValue& payload) {
  const std::optional<std::int32_t> op = hichain::int_value(payload, "operationCode");
  if (!op || *op == -1) throw malformed();
  return *op;
}

std::pair<KeyAgreementVersion, KeyAgreementVersion> require_version(const JsonValue& payload) {
  const JsonValue* version = hichain::object_value(payload, "version");
  if (version == nullptr) throw malformed();
  const std::optional<std::string> current = hichain::string_value(*version, "currentVersion");
  const std::optional<std::string> minimum = hichain::string_value(*version, "minVersion");
  if (!current || !minimum) throw malformed();
  return {KeyAgreementVersion::parse(*current), KeyAgreementVersion::parse(*minimum)};
}

Bytes require_exchange_cipher(const JsonValue& payload) {
  const std::optional<std::string> text = hichain::string_value(payload, "exAuthInfo");
  if (!text) throw malformed();
  const std::optional<Bytes> cipher = hichain::decode_hex(*text, HiChainLimits::EXCHANGE_CIPHER);
  if (!cipher || cipher->empty()) throw malformed();
  return *cipher;
}

std::string hex_upper(const Bytes& bytes) { return common::to_hex(bytes, true); }

const std::string& version_fields() {
  static const std::string fields = "\"version\":{\"currentVersion\":\"" +
                                    KeyAgreementVersion::current().to_string() + "\",\"minVersion\":\"" +
                                    KeyAgreementVersion::current().to_string() + "\"}";
  return fields;
}

} // namespace

const char* hc_error_name(HcError error) {
  switch (error) {
    case HcError::OK: return "OK";
    case HcError::INPUT_ERROR: return "INPUT_ERROR";
    case HcError::INNER_ERROR: return "INNER_ERROR";
    case HcError::STATE_ERROR: return "STATE_ERROR";
    case HcError::SERVICE_CONFIRM_ERROR: return "SERVICE_CONFIRM_ERROR";
    case HcError::UNKNOW_MESSAGE: return "UNKNOW_MESSAGE";
    case HcError::NO_MESSAGE_TO_SEND: return "NO_MESSAGE_TO_SEND";
    case HcError::REPEATED_REFERENCE: return "REPEATED_REFERENCE";
    case HcError::NEED_DEPEND: return "NEED_DEPEND";
    case HcError::BUILD_OBJECT_FAILED: return "BUILD_OBJECT_FAILED";
    case HcError::BUILD_SEND_DATA_FAILED: return "BUILD_SEND_DATA_FAILED";
    case HcError::MALLOC_FAILED: return "MALLOC_FAILED";
    case HcError::VERSION_UNSUPPORT: return "VERSION_UNSUPPORT";
    case HcError::LARGE_PRIME_NUMBER_LEN_UNSUPPORT: return "LARGE_PRIME_NUMBER_LEN_UNSUPPORT";
    case HcError::CAL_BIGNUM_EXP_FAILED: return "CAL_BIGNUM_EXP_FAILED";
    case HcError::INTERNAL_ERROR: return "INTERNAL_ERROR";
    case HcError::IMPORT_AUTH_DATA_FAILED: return "IMPORT_AUTH_DATA_FAILED";
    case HcError::VERIFY_PROOF_FAILED: return "VERIFY_PROOF_FAILED";
    case HcError::GENERATE_PROOF_FAILED: return "GENERATE_PROOF_FAILED";
    case HcError::GENERATE_SESSION_KEY_FAILED: return "GENERATE_SESSION_KEY_FAILED";
    case HcError::ST_KEY_PAIR_FAILED: return "ST_KEY_PAIR_FAILED";
    case HcError::COMPUTE_STS_SHARED_SECRET_FAILED: return "COMPUTE_STS_SHARED_SECRET_FAILED";
    case HcError::COMPUTE_HKDF_FAILED: return "COMPUTE_HKDF_FAILED";
    case HcError::PAKE_SESSION_KEY_ERROR: return "PAKE_SESSION_KEY_ERROR";
    case HcError::PAKE_OBJECT_ERROR: return "PAKE_OBJECT_ERROR";
    case HcError::STS_OBJECT_ERROR: return "STS_OBJECT_ERROR";
    case HcError::DECRYPT_FAILED: return "DECRYPT_FAILED";
    case HcError::ENCRYPT_FAILED: return "ENCRYPT_FAILED";
    case HcError::SIGN_TOO_SHORT: return "SIGN_TOO_SHORT";
    case HcError::VERIFY_EXCHANGE_FAILED: return "VERIFY_EXCHANGE_FAILED";
    case HcError::SIGN_EXCHANGE_FAILED: return "SIGN_EXCHANGE_FAILED";
    case HcError::SAVE_LTPK_FAILED: return "SAVE_LTPK_FAILED";
    case HcError::DELETE_LTPK_FAILED: return "DELETE_LTPK_FAILED";
    case HcError::GET_LTPK_FAILED: return "GET_LTPK_FAILED";
    case HcError::GEN_ALIAS_FAILED: return "GEN_ALIAS_FAILED";
    case HcError::GEN_SERVICE_ID_FAILED: return "GEN_SERVICE_ID_FAILED";
    case HcError::GEN_RANDOM_FAILED: return "GEN_RANDOM_FAILED";
    case HcError::UNSUPPORT: return "UNSUPPORT";
    case HcError::MESSAGE_INCONSISTENCY: return "MESSAGE_INCONSISTENCY";
    case HcError::OPERATION_CODE_ERROR: return "OPERATION_CODE_ERROR";
    case HcError::MEMCPY_ERROR: return "MEMCPY_ERROR";
    case HcError::PROTOCOL_STATE_ERROR: return "PROTOCOL_STATE_ERROR";
    case HcError::PROTOCOL_SET_STATE_ERROR: return "PROTOCOL_SET_STATE_ERROR";
    case HcError::PROTOCOL_TIMEOUT_ERROR: return "PROTOCOL_TIMEOUT_ERROR";
    case HcError::PROTOCOL_SHARED_SECRET_FAIL: return "PROTOCOL_SHARED_SECRET_FAIL";
    case HcError::PROTOCOL_HKDF_FAIL: return "PROTOCOL_HKDF_FAIL";
    case HcError::PROTOCOL_SHA_FAIL: return "PROTOCOL_SHA_FAIL";
    case HcError::PROTOCOL_RAND_FAIL: return "PROTOCOL_RAND_FAIL";
    case HcError::PROTOCOL_ENCRYPT_FAIL: return "PROTOCOL_ENCRYPT_FAIL";
    case HcError::PROTOCOL_DECRYPT_FAIL: return "PROTOCOL_DECRYPT_FAIL";
    case HcError::PROTOCOL_VERIFY_DATA_FAIL: return "PROTOCOL_VERIFY_DATA_FAIL";
    case HcError::PROTOCOL_KEY_ALG_FAIL: return "PROTOCOL_KEY_ALG_FAIL";
    case HcError::PROTOCOL_RESULT_ERROR: return "PROTOCOL_RESULT_ERROR";
    case HcError::KEK_NOT_EXIST: return "KEK_NOT_EXIST";
    case HcError::DEK_NOT_EXIST: return "DEK_NOT_EXIST";
    case HcError::TEMP_KEY_GEN_FAILED: return "TEMP_KEY_GEN_FAILED";
    case HcError::INPUT_PTR_NULL: return "INPUT_PTR_NULL";
  }
  return "UNKNOWN";
}

// ── KeyAgreementVersion

namespace {

// 取开头的十进制数：跳过空白、可选正负号；没有数字则为 0；溢出饱和到 u64；负数按 2^64-value；
// 最后只取低 32 位（原库如此）。
std::uint32_t leading_unsigned(const std::string& token) {
  static const std::string kWhitespace = " \t\n\v\f\r";
  std::size_t i = 0;
  while (i < token.size() && kWhitespace.find(token[i]) != std::string::npos) ++i;
  bool negative = false;
  if (i < token.size() && (token[i] == '+' || token[i] == '-')) {
    negative = token[i] == '-';
    ++i;
  }
  const unsigned __int128 kU64Max = (static_cast<unsigned __int128>(1) << 64) - 1;
  unsigned __int128 value = 0;
  int digits = 0;
  while (i < token.size() && token[i] >= '0' && token[i] <= '9') {
    if (value <= kU64Max) { // 超过上限后不再累加，避免 __int128 溢出（结果反正会被钳到 u64 上限）
      value = value * 10 + static_cast<unsigned>(token[i] - '0');
    }
    ++i;
    ++digits;
  }
  if (digits == 0) return 0;
  std::uint64_t result;
  if (value > kU64Max) {
    result = static_cast<std::uint64_t>(kU64Max);
  } else if (negative) {
    result = static_cast<std::uint64_t>(0) - static_cast<std::uint64_t>(value);
  } else {
    result = static_cast<std::uint64_t>(value);
  }
  return static_cast<std::uint32_t>(result & 0xFFFFFFFFu);
}

} // namespace

KeyAgreementVersion KeyAgreementVersion::parse(const std::string& text) {
  std::vector<std::string> tokens;
  std::string current;
  for (char c : text) {
    if (c == '.') {
      if (!current.empty()) tokens.push_back(current);
      current.clear();
    } else {
      current.push_back(c);
    }
  }
  if (!current.empty()) tokens.push_back(current);
  const auto part = [&tokens](std::size_t index) -> std::uint32_t {
    return index < tokens.size() ? leading_unsigned(tokens[index]) : 0u;
  };
  return KeyAgreementVersion{part(0), part(1), part(2)};
}

int KeyAgreementVersion::compare_to(const KeyAgreementVersion& other) const {
  const std::uint32_t a[3] = {first, second, third};
  const std::uint32_t b[3] = {other.first, other.second, other.third};
  for (int i = 0; i < 3; ++i) {
    if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
  }
  return 0;
}

std::string KeyAgreementVersion::to_string() const {
  return std::to_string(first) + "." + std::to_string(second) + "." + std::to_string(third);
}

bool KeyAgreementVersion::is_peer_supported(const KeyAgreementVersion& peer_current,
                                            const KeyAgreementVersion& peer_minimum) {
  return peer_current.compare_to(current()) >= 0 && peer_minimum.compare_to(current()) <= 0;
}

// ── HiChainParse

PakeStartRequest HiChainParse::pake_request(const JsonValue& payload) {
  PakeStartRequest request;
  request.operation_code = require_operation_code(payload);
  const auto versions = require_version(payload);
  request.current = versions.first;
  request.minimum = versions.second;
  // support256mod：本实现固定用 3072 位素数（与原库一致），这个字段不影响结果。
  return request;
}

PakeEndRequest HiChainParse::pake_client_confirm(const JsonValue& payload) {
  PakeEndRequest request;
  request.challenge = require_hex(payload, "challenge", HiChainLimits::CHALLENGE);
  request.kcf = require_hex(payload, "kcfData", HiChainLimits::HMAC);
  request.epk = require_hex(payload, "epk", HiChainLimits::PAKE_EPK);
  return request;
}

ExchangeMessage HiChainParse::exchange(const JsonValue& payload) {
  ExchangeMessage message;
  message.cipher = require_exchange_cipher(payload);
  return message;
}

StsStartRequest HiChainParse::auth_start_request(const JsonValue& payload) {
  StsStartRequest request;
  request.operation_code = require_operation_code(payload);
  request.challenge = require_hex(payload, "challenge", HiChainLimits::CHALLENGE);
  request.epk = require_hex(payload, "epk", HiChainLimits::STS_EPK);
  // pkgName、peerAuthId、peerUserType、keyLength：车机一侧不用，缺失或格式不对也不拒收。
  const auto versions = require_version(payload);
  request.current = versions.first;
  request.minimum = versions.second;
  return request;
}

StsEndRequest HiChainParse::auth_ack_request(const JsonValue& payload) {
  StsEndRequest request;
  request.auth_data = require_hex(payload, "authData", HiChainLimits::AUTH_DATA);
  return request;
}

void HiChainParse::validate_response(int code, const JsonValue& payload) {
  switch (code) {
    case HiChainCode::PAKE_RESPONSE:
      require_hex(payload, "challenge", HiChainLimits::CHALLENGE);
      require_hex(payload, "salt", HiChainLimits::SALT);
      require_hex(payload, "epk", HiChainLimits::PAKE_EPK);
      require_version(payload);
      return;
    case HiChainCode::PAKE_SERVER_CONFIRM_RESPONSE:
      require_hex(payload, "kcfData", HiChainLimits::HMAC);
      return;
    case HiChainCode::AUTH_START_RESPONSE:
      require_hex(payload, "authData", HiChainLimits::AUTH_DATA);
      require_hex(payload, "challenge", HiChainLimits::CHALLENGE);
      require_hex(payload, "salt", HiChainLimits::SALT);
      require_hex(payload, "epk", HiChainLimits::STS_EPK);
      require_version(payload);
      return;
    case HiChainCode::AUTH_ACK_RESPONSE:
      require_hex(payload, "authReturn", HiChainLimits::AUTH_DATA);
      return;
    case HiChainCode::EXCHANGE_RESPONSE:
      require_exchange_cipher(payload);
      return;
    default:
      throw malformed();
  }
}

std::pair<Bytes, Bytes> HiChainParse::exchange_auth_info(const JsonValue& payload) {
  return {require_hex(payload, "authId", HiChainLimits::AUTH_ID),
          require_hex(payload, "authPk", HiChainLimits::EXCHANGE_PUBLIC_KEY)};
}

// ── HiChainBuild

std::string HiChainBuild::pake_response(const Bytes& challenge, const Bytes& salt, const Bytes& epk) {
  return "{\"message\":" + std::to_string(HiChainCode::PAKE_RESPONSE) + ",\"payload\":{" +
         version_fields() + ",\"challenge\":\"" + hex_upper(challenge) + "\",\"salt\":\"" +
         hex_upper(salt) + "\",\"epk\":\"" + hex_upper(epk) + "\"}}";
}

std::string HiChainBuild::pake_server_confirm(const Bytes& kcf) {
  return "{\"message\":" + std::to_string(HiChainCode::PAKE_SERVER_CONFIRM_RESPONSE) +
         ",\"payload\":{\"kcfData\":\"" + hex_upper(kcf) + "\"}}";
}

std::string HiChainBuild::exchange_response(const Bytes& cipher) {
  return "{\"message\":" + std::to_string(HiChainCode::EXCHANGE_RESPONSE) +
         ",\"payload\":{\"exAuthInfo\":\"" + hex_upper(cipher) + "\"}}";
}

std::string HiChainBuild::auth_start_response(const Bytes& auth_data, const Bytes& challenge,
                                              const Bytes& epk, const Bytes& salt,
                                              const Bytes& self_auth_id, int peer_user_type) {
  return "{\"authForm\":0,\"message\":" + std::to_string(HiChainCode::AUTH_START_RESPONSE) +
         ",\"payload\":{\"authData\":\"" + hex_upper(auth_data) + "\",\"challenge\":\"" +
         hex_upper(challenge) + "\",\"epk\":\"" + hex_upper(epk) + "\",\"salt\":\"" + hex_upper(salt) +
         "\"," + version_fields() + ",\"peerAuthId\":\"" + hex_upper(self_auth_id) +
         "\",\"peerUserType\":\"" + std::to_string(peer_user_type) + "\"}}";
}

std::string HiChainBuild::auth_ack_response(const Bytes& auth_return) {
  return "{\"authForm\":0,\"message\":" + std::to_string(HiChainCode::AUTH_ACK_RESPONSE) +
         ",\"payload\":{\"authReturn\":\"" + hex_upper(auth_return) + "\"}}";
}

std::string HiChainBuild::exchange_auth_info(const Bytes& auth_id, const Bytes& public_key) {
  return "{\"authId\":\"" + hex_upper(auth_id) + "\", \"authPk\":\"" + hex_upper(public_key) + "\"}";
}

std::string HiChainBuild::inform(int error_code) {
  return "{\"message\":" + std::to_string(HiChainCode::INFORM_MESSAGE) +
         ", \"payload\":{\"errorCode\":" + std::to_string(error_code & 0xFFFF) + "}}";
}

} // namespace hicar7::auth
