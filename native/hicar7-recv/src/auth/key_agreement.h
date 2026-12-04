// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/auth/hichain/KeyAgreement.kt。
// 上游含 OpenHarmony security_device_auth（Apache-2.0）的移植内容，见上游文件头。
//
// 认证库的子协议：PAKE（3072 位有限域 SPEKE）、长期身份交换（Ed25519 + AES-GCM）、
// STS（X25519 临时密钥 + 双方长期密钥互签）。车机一侧只做服务端。
#pragma once

#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <optional>
#include <string>

#include "auth/hichain_messages.h"
#include "auth/random.h"
#include "auth/trust_store.h"
#include "common/bytes.h"

namespace hicar7::auth {

using common::Bytes;

// 认证库内部的失败，带要写进 0x8080 通知的错误码。**不带消息文本**，避免把认证材料带进日志。
class HcFailure : public std::exception {
public:
  explicit HcFailure(HcError error) : error_(error) {}
  HcError error() const { return error_; }
  const char* what() const noexcept override { return "HcFailure"; }

private:
  HcError error_;
};

// 子协议（PAKE / STS）的进度。终态（超时、出错、完成）不能再改，也不能回退。
enum class ProtocolState {
  UNINIT = 0,
  INIT = 1,
  START_REQUEST = 2,
  START_RESPONSE = 3,
  END_REQUEST = 4,
  TIMEOUT = 5,
  ERROR = 6,
  FINISH = 7,
};

class ProtocolBase {
public:
  ProtocolState state() const { return state_; }
  ProtocolState last_state() const { return last_state_; }

  void set_state(ProtocolState next);

  // 服务端能否处理「开始」请求：首次，或已应答过一次（对端重发）。
  bool can_send_start_response() const {
    return state_ == ProtocolState::INIT || last_state_ == ProtocolState::INIT;
  }
  // 服务端能否处理「结束」请求：已应答过开始请求。
  bool can_send_end_response() const {
    return state_ == ProtocolState::START_RESPONSE || last_state_ == ProtocolState::START_RESPONSE;
  }

private:
  ProtocolState state_ = ProtocolState::INIT;
  ProtocolState last_state_ = ProtocolState::INIT;
};

struct KeyAgreementConst {
  static constexpr std::size_t CHALLENGE_LENGTH = 16;
  static constexpr std::size_t SALT_LENGTH = 16;
  static constexpr std::size_t HKDF_SECRET_LENGTH = 32;
  static constexpr std::size_t PAKE_SESSION_KEY_LENGTH = 16;
  static constexpr std::size_t PAKE_HMAC_KEY_LENGTH = 32;
  static constexpr std::size_t PAKE_ESK_LENGTH = 32;
  static constexpr std::size_t STS_SESSION_KEY_LENGTH = 16;
  static constexpr std::size_t GCM_NONCE_LENGTH = 12;
  static constexpr std::size_t EXCHANGE_PLAIN_MAX = 300;
  static constexpr std::size_t STS_PLAIN_MAX = 256;

  static const Bytes& speke_base_info();
  static const Bytes& speke_session_key_info();
  static const Bytes& return_key_info();
  static const Bytes& sts_auth_info();
  static const Bytes& exchange_request_aad();
  static const Bytes& exchange_response_aad();

  // 3072 位素数。对端请求里的 support256mod 不改变它（与原库一致）。
  static constexpr std::size_t PRIME_LENGTH = 384;
};

// 挑战值的补零与 AES-GCM 载荷封装复用 src/auth/aes_gcm.h 里的 padded16 / encrypt_payload /
// decrypt_payload（同一切片已移植并有公开向量）。本模块内部另有一个"明文不得为空"的严格解密，见 .cpp。

// PAKE 服务端（基于口令的 SPEKE，有限域 3072 位）。语义见上游注释。
class PakeServer {
public:
  PakeServer(Bytes pin, int key_length, Bytes self_id, RandomSource& random);

  std::string start_response(const PakeStartRequest& request);
  std::string end_response(const PakeEndRequest& request);

  const Bytes& self_challenge() const { return self_challenge_; }
  const Bytes& peer_challenge() const { return peer_challenge_; }
  const Bytes& session_key() const { return session_key_; }
  const Bytes& service_key() const { return service_key_; }
  // 交换消息里的身份信息用的是 PAKE 对象自己的 selfId（上游如此）。
  const Bytes& self_id() const { return self_id_; }

  void wipe();

private:
  Bytes pin_;
  int key_length_;
  Bytes self_id_;
  RandomSource& random_;
  ProtocolBase base_;
  Bytes salt_;
  Bytes self_challenge_;
  Bytes peer_challenge_;
  Bytes esk_;
  Bytes session_key_;
  Bytes hmac_key_;
  Bytes service_key_;
};

// PAKE 之后的长期身份交换（服务端）。
struct ExchangeServer {
  struct Result {
    std::string response;
    Bytes peer_auth_id;
    Bytes peer_public_key;
  };

  static Result respond(PakeServer& pake, const ExchangeMessage& request, const LocalIdentity& identity,
                        RandomSource& random);
};

// STS 服务端（已配对设备免码认证）。
class StsServer {
public:
  using PeerPublicKey = std::function<std::optional<Bytes>()>;

  StsServer(Bytes self_id, Bytes peer_id, int key_length, const LocalIdentity& identity,
            RandomSource& random, PeerPublicKey peer_public_key);

  std::string start_response(const StsStartRequest& request);
  std::string end_response(const StsEndRequest& request);

  const Bytes& service_key() const { return service_key_; }
  void wipe();

private:
  static constexpr int kPeerUserTypeAccessory = 0;

  Bytes self_id_;
  Bytes peer_id_;
  int key_length_;
  const LocalIdentity& identity_;
  RandomSource& random_;
  PeerPublicKey peer_public_key_;
  ProtocolBase base_;
  Bytes self_ephemeral_private_;
  Bytes self_ephemeral_public_;
  Bytes peer_ephemeral_public_;
  Bytes peer_challenge_;
  Bytes my_challenge_;
  Bytes salt_;
  Bytes session_key_;
  Bytes service_key_;
  std::optional<std::string> cached_start_response_;
  std::optional<std::string> cached_end_response_;
};

} // namespace hicar7::auth
