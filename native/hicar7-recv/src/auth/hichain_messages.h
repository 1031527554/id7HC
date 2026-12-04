// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/auth/HcError.kt 与 hichain/HiChainMessages.kt。
// 上游这两部分含 OpenHarmony security_device_auth（Apache-2.0）的移植内容，见上游文件头。
//
// 认证库（HiChain）的消息层：错误码、消息类型号、版本解析、请求解析与应答拼装。
// 字段顺序、空白和十六进制大小写（大写）都与原库格式串一致——**不要**换成通用序列化器输出。
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include "auth/json_values.h"
#include "common/bytes.h"

namespace hicar7::auth {

using common::Bytes;
using common::JsonValue;

// ── 认证库错误码（数值会写进 0x8080 通知的 errorCode 字段发给对端）
enum class HcError : int {
  OK = 0,
  INPUT_ERROR = 1,
  INNER_ERROR = 2,
  STATE_ERROR = 3,
  SERVICE_CONFIRM_ERROR = 4,
  UNKNOW_MESSAGE = 5,
  NO_MESSAGE_TO_SEND = 6,
  REPEATED_REFERENCE = 7,
  NEED_DEPEND = 8,
  BUILD_OBJECT_FAILED = 9,
  BUILD_SEND_DATA_FAILED = 10,
  MALLOC_FAILED = 11,
  VERSION_UNSUPPORT = 12,
  LARGE_PRIME_NUMBER_LEN_UNSUPPORT = 13,
  CAL_BIGNUM_EXP_FAILED = 14,
  INTERNAL_ERROR = 15,
  IMPORT_AUTH_DATA_FAILED = 16,
  VERIFY_PROOF_FAILED = 17,
  GENERATE_PROOF_FAILED = 18,
  GENERATE_SESSION_KEY_FAILED = 19,
  ST_KEY_PAIR_FAILED = 20,
  COMPUTE_STS_SHARED_SECRET_FAILED = 21,
  COMPUTE_HKDF_FAILED = 22,
  PAKE_SESSION_KEY_ERROR = 23,
  PAKE_OBJECT_ERROR = 24,
  STS_OBJECT_ERROR = 25,
  DECRYPT_FAILED = 26,
  ENCRYPT_FAILED = 27,
  SIGN_TOO_SHORT = 28,
  VERIFY_EXCHANGE_FAILED = 29,
  SIGN_EXCHANGE_FAILED = 30,
  SAVE_LTPK_FAILED = 31,
  DELETE_LTPK_FAILED = 32,
  GET_LTPK_FAILED = 33,
  GEN_ALIAS_FAILED = 34,
  GEN_SERVICE_ID_FAILED = 35,
  GEN_RANDOM_FAILED = 36,
  UNSUPPORT = 37,
  MESSAGE_INCONSISTENCY = 38,
  OPERATION_CODE_ERROR = 39,
  MEMCPY_ERROR = 40,
  PROTOCOL_STATE_ERROR = 41,
  PROTOCOL_SET_STATE_ERROR = 42,
  PROTOCOL_TIMEOUT_ERROR = 43,
  PROTOCOL_SHARED_SECRET_FAIL = 44,
  PROTOCOL_HKDF_FAIL = 45,
  PROTOCOL_SHA_FAIL = 46,
  PROTOCOL_RAND_FAIL = 47,
  PROTOCOL_ENCRYPT_FAIL = 48,
  PROTOCOL_DECRYPT_FAIL = 49,
  PROTOCOL_VERIFY_DATA_FAIL = 50,
  PROTOCOL_KEY_ALG_FAIL = 51,
  PROTOCOL_RESULT_ERROR = 52,
  KEK_NOT_EXIST = 53,
  DEK_NOT_EXIST = 54,
  TEMP_KEY_GEN_FAILED = 55,
  INPUT_PTR_NULL = 56,
};

const char* hc_error_name(HcError error); // 与上游枚举名一致（日志用）

// 认证进度（原库 set_service_result 的取值）。
struct HcResult {
  static constexpr int END_SUCCESS = 0;
  static constexpr int END_FAILED = 1;
  static constexpr int KEY_AGREEMENT_PROCESSING = 2;
  static constexpr int KEY_AGREEMENT_END = 3;
  static constexpr int OPERATION_PROCESSING = 4;
  static constexpr int OPERATION_END = 5;
};

// 消息里的操作码（operationCode）。
struct HcOperation {
  static constexpr int NO_OPERATION = 0;
  static constexpr int BIND = 1;
  static constexpr int AUTHENTICATE = 2;
  static constexpr int ADD_AUTHINFO = 3;
  static constexpr int REMOVE_AUTHINFO = 4;
  static constexpr int UNBIND = 5;
  static constexpr int AUTH_KEY_AGREEMENT = 6;
  static constexpr int SEC_CLONE_OP = 8;
};

// 消息类型号（message 字段）。低 4 位是本模块内的步骤号：1 = 开始，2 = 结束。
struct HiChainCode {
  static constexpr int PAKE_REQUEST = 0x0001;
  static constexpr int PAKE_CLIENT_CONFIRM = 0x0002;
  static constexpr int EXCHANGE_REQUEST = 0x0003;
  static constexpr int AUTH_START_REQUEST = 0x0011;
  static constexpr int AUTH_ACK_REQUEST = 0x0012;
  static constexpr int ADD_AUTHINFO_REQUEST = 0x0023;
  static constexpr int REMOVE_AUTHINFO_REQUEST = 0x0033;
  static constexpr int SEC_CLONE_START_REQUEST = 0x0041;
  static constexpr int SEC_CLONE_ACK_REQUEST = 0x0042;
  static constexpr int PAKE_RESPONSE = 0x8001;
  static constexpr int PAKE_SERVER_CONFIRM_RESPONSE = 0x8002;
  static constexpr int EXCHANGE_RESPONSE = 0x8003;
  static constexpr int AUTH_START_RESPONSE = 0x8011;
  static constexpr int AUTH_ACK_RESPONSE = 0x8012;
  static constexpr int ADD_AUTHINFO_RESPONSE = 0x8023;
  static constexpr int REMOVE_AUTHINFO_RESPONSE = 0x8033;
  static constexpr int SEC_CLONE_START_RESPONSE = 0x8041;
  static constexpr int SEC_CLONE_ACK_RESPONSE = 0x8042;
  static constexpr int INFORM_MESSAGE = 0x8080;
};

// 各字段长度上限（字节）。
struct HiChainLimits {
  static constexpr std::size_t CHALLENGE = 16;
  static constexpr std::size_t SALT = 16;
  static constexpr std::size_t HMAC = 32;
  static constexpr std::size_t PAKE_EPK = 384;
  static constexpr std::size_t STS_EPK = 32;
  static constexpr std::size_t AUTH_DATA = 256;
  static constexpr std::size_t AUTH_ID = 64;
  static constexpr std::size_t EXCHANGE_CIPHER = 350;
  static constexpr std::size_t EXCHANGE_PUBLIC_KEY = 64;
};

// 协议版本「主.次.修订」，各段按无符号 32 位处理。
struct KeyAgreementVersion {
  std::uint32_t first = 0;
  std::uint32_t second = 0;
  std::uint32_t third = 0;

  static KeyAgreementVersion current() { return KeyAgreementVersion{1, 0, 0}; }

  static KeyAgreementVersion parse(const std::string& text);
  int compare_to(const KeyAgreementVersion& other) const;
  std::string to_string() const;

  // 对端的当前版本不低于本端、且对端要求的最低版本不高于本端，才兼容。
  static bool is_peer_supported(const KeyAgreementVersion& peer_current,
                                const KeyAgreementVersion& peer_minimum);
};

// ── 解析结果
struct PakeStartRequest {
  KeyAgreementVersion current;
  KeyAgreementVersion minimum;
  int operation_code = 0;
};
struct PakeEndRequest {
  Bytes challenge;
  Bytes epk;
  Bytes kcf;
};
struct ExchangeMessage {
  Bytes cipher;
};
struct StsStartRequest {
  KeyAgreementVersion current;
  KeyAgreementVersion minimum;
  int operation_code = 0;
  Bytes challenge;
  Bytes epk;
};
struct StsEndRequest {
  Bytes auth_data;
};

// 消息解析：格式不对一律抛 common::MalformedMessage，由调用方映射成认证库错误码。
// 数值字段取到 -1 视同缺失（原库用 -1 表示「没取到」）。
struct HiChainParse {
  static PakeStartRequest pake_request(const JsonValue& payload);
  static PakeEndRequest pake_client_confirm(const JsonValue& payload);
  static ExchangeMessage exchange(const JsonValue& payload);
  static StsStartRequest auth_start_request(const JsonValue& payload);
  static StsEndRequest auth_ack_request(const JsonValue& payload);
  // 应答类消息（车机一侧不该收到）：只按格式校验，不取值。
  static void validate_response(int code, const JsonValue& payload);
  // 交换消息解密后的身份信息 {"authId":"…","authPk":"…"}。
  static std::pair<Bytes, Bytes> exchange_auth_info(const JsonValue& payload);
};

// 车机发出的消息（格式串逐字节对齐原库）。
struct HiChainBuild {
  static std::string pake_response(const Bytes& challenge, const Bytes& salt, const Bytes& epk);
  static std::string pake_server_confirm(const Bytes& kcf);
  static std::string exchange_response(const Bytes& cipher);
  // peer_user_type 是发送方自己的角色：车机为 0（配件），以字符串形式写出。
  static std::string auth_start_response(const Bytes& auth_data, const Bytes& challenge, const Bytes& epk,
                                         const Bytes& salt, const Bytes& self_auth_id, int peer_user_type);
  static std::string auth_ack_response(const Bytes& auth_return);
  // 交换消息里加密的身份信息（逗号后有一个空格）。
  static std::string exchange_auth_info(const Bytes& auth_id, const Bytes& public_key);
  // 0x8080 错误通知（逗号后有一个空格）。错误码按 16 位无符号写出。
  static std::string inform(int error_code);
};

} // namespace hicar7::auth
