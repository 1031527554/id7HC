// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/auth/hichain/KeyAgreement.kt。
#include "auth/key_agreement.h"

#include "auth/aes_gcm.h"
#include "auth/ed25519.h"
#include "auth/hkdf.h"
#include "auth/modp.h"
#include "auth/x25519.h"
#include "common/bytes.h"
#include "common/error.h"
#include "common/sha256.h"

#include <string>
#include <vector>

namespace hicar7::auth {
namespace {

Bytes ascii(const char* text) {
  const std::string s(text);
  return Bytes(s.begin(), s.end());
}

// 恒定时间比较（对应 MessageDigest.isEqual）。
bool constant_time_equal(const Bytes& a, const Bytes& b) {
  if (a.size() != b.size()) return false;
  std::uint8_t diff = 0;
  for (std::size_t i = 0; i < a.size(); ++i) diff = static_cast<std::uint8_t>(diff | (a[i] ^ b[i]));
  return diff == 0;
}

Bytes concat(std::initializer_list<Bytes> parts) {
  Bytes out;
  std::size_t total = 0;
  for (const Bytes& part : parts) total += part.size();
  out.reserve(total);
  for (const Bytes& part : parts) out.insert(out.end(), part.begin(), part.end());
  return out;
}

// 上游 hichain 的 decryptPayload：除标签校验外还要求明文非空、不超过 max_plain。
// （aes_gcm.h 里的 decrypt_payload 允许空明文，语义略宽，所以这里单独实现。）
std::optional<Bytes> decrypt_payload_strict(const Bytes& key, const Bytes& cipher, const Bytes& aad,
                                            std::size_t max_plain) {
  const std::size_t n = AesGcm::NONCE_BYTES;
  if (cipher.size() < n || cipher.size() - n <= AesGcm::TAG_BYTES) return std::nullopt;
  const Bytes nonce(cipher.begin(), cipher.begin() + static_cast<std::ptrdiff_t>(n));
  const Bytes body(cipher.begin() + static_cast<std::ptrdiff_t>(n), cipher.end());
  const std::optional<Bytes> plain = AesGcm::decrypt(key, nonce, aad, body);
  if (!plain) return std::nullopt;
  if (plain->size() > max_plain) return std::nullopt;
  return plain;
}

void wipe_bytes(Bytes& bytes) {
  for (std::uint8_t& b : bytes) b = 0;
}

std::optional<Bytes> x25519_agree(const Bytes& private_key, const Bytes& peer_public) {
  if (private_key.size() != X25519::KEY_BYTES || peer_public.size() != X25519::KEY_BYTES) {
    return std::nullopt;
  }
  Bytes shared = X25519::scalarmult(private_key, peer_public);
  // 全零共享秘密表示低阶点：按失败处理（上游 agree 返回 null）。
  for (std::uint8_t b : shared) {
    if (b != 0) return shared;
  }
  return std::nullopt;
}

// 交换消息解密后的身份信息：到第一个零字节为止，跳过开头 ≤0x20 的字符后取第一个 JSON 对象。
std::optional<std::pair<Bytes, Bytes>> parse_auth_info(const Bytes& auth_info) {
  std::size_t nul = auth_info.size();
  for (std::size_t i = 0; i < auth_info.size(); ++i) {
    if (auth_info[i] == 0) {
      nul = i;
      break;
    }
  }
  const std::string text(reinterpret_cast<const char*>(auth_info.data()), nul);
  std::size_t start = 0;
  while (start < text.size() && static_cast<unsigned char>(text[start]) <= 0x20) ++start;
  const int end = hichain::json_object_end(text, static_cast<int>(start));
  if (end < 0) return std::nullopt;
  try {
    const JsonValue payload =
        hichain::parse_json_object(text.substr(start, static_cast<std::size_t>(end) - start),
                                   "交换身份信息");
    return HiChainParse::exchange_auth_info(payload);
  } catch (const std::exception&) {
    return std::nullopt;
  }
}

} // namespace

// ── ProtocolBase

void ProtocolBase::set_state(ProtocolState next) {
  if (state_ == ProtocolState::TIMEOUT || state_ == ProtocolState::ERROR ||
      state_ == ProtocolState::FINISH) {
    return;
  }
  if (static_cast<int>(next) < static_cast<int>(state_)) return;
  if (state_ != next) {
    last_state_ = state_;
    state_ = next;
  }
}

// ── 常量

const Bytes& KeyAgreementConst::speke_base_info() {
  static const Bytes value = ascii("hichain_speke_base_info");
  return value;
}
const Bytes& KeyAgreementConst::speke_session_key_info() {
  static const Bytes value = ascii("hichain_speke_sessionkey_info");
  return value;
}
const Bytes& KeyAgreementConst::return_key_info() {
  static const Bytes value = ascii("hichain_return_key");
  return value;
}
const Bytes& KeyAgreementConst::sts_auth_info() {
  static const Bytes value = ascii("hichain_auth_info");
  return value;
}
const Bytes& KeyAgreementConst::exchange_request_aad() {
  static const Bytes value = ascii("hichain_exchange_request");
  return value;
}
const Bytes& KeyAgreementConst::exchange_response_aad() {
  static const Bytes value = ascii("hichain_exchange_response");
  return value;
}

// ── 通用

// ── PakeServer

PakeServer::PakeServer(Bytes pin, int key_length, Bytes self_id, RandomSource& random)
    : pin_(std::move(pin)),
      key_length_(key_length),
      self_id_(std::move(self_id)),
      random_(random) {}

std::string PakeServer::start_response(const PakeStartRequest& request) {
  if (!base_.can_send_start_response()) throw HcFailure(HcError::PROTOCOL_STATE_ERROR);
  if (!KeyAgreementVersion::is_peer_supported(request.current, request.minimum)) {
    base_.set_state(ProtocolState::ERROR);
    throw HcFailure(HcError::VERSION_UNSUPPORT);
  }
  // 只在首次生成 salt、挑战和私有指数；对端重发请求时沿用，回出同一条应答。
  if (base_.state() == ProtocolState::INIT) {
    salt_ = random_.next(KeyAgreementConst::SALT_LENGTH);
    self_challenge_ = random_.next(KeyAgreementConst::CHALLENGE_LENGTH);
    esk_ = random_.next(KeyAgreementConst::PAKE_ESK_LENGTH);
  }
  Bytes secret = Hkdf::sha256(pin_, salt_, KeyAgreementConst::speke_base_info(),
                              KeyAgreementConst::HKDF_SECRET_LENGTH);
  const Bytes generator = Modp::mod_pow(secret, Bytes{2}, KeyAgreementConst::PRIME_LENGTH);
  wipe_bytes(secret);
  const Bytes epk = Modp::mod_pow(generator, esk_, KeyAgreementConst::PRIME_LENGTH);
  const std::string text = HiChainBuild::pake_response(self_challenge_, salt_, epk);
  base_.set_state(ProtocolState::START_RESPONSE);
  return text;
}

std::string PakeServer::end_response(const PakeEndRequest& request) {
  if (!base_.can_send_end_response()) throw HcFailure(HcError::PROTOCOL_STATE_ERROR);
  peer_challenge_ = request.challenge;
  if (!Modp::is_valid_public_value(request.epk, KeyAgreementConst::PRIME_LENGTH)) {
    wipe_bytes(session_key_);
    wipe_bytes(hmac_key_);
    base_.set_state(ProtocolState::ERROR);
    throw HcFailure(HcError::GENERATE_SESSION_KEY_FAILED);
  }
  Bytes shared = Modp::mod_pow(request.epk, esk_, KeyAgreementConst::PRIME_LENGTH);
  Bytes okm = Hkdf::sha256(shared, salt_, KeyAgreementConst::speke_session_key_info(),
                           KeyAgreementConst::HKDF_SECRET_LENGTH);
  wipe_bytes(shared);
  session_key_.assign(okm.begin(), okm.begin() + KeyAgreementConst::PAKE_SESSION_KEY_LENGTH);
  hmac_key_.assign(okm.begin() + KeyAgreementConst::PAKE_SESSION_KEY_LENGTH, okm.end());
  hmac_key_.resize(KeyAgreementConst::PAKE_HMAC_KEY_LENGTH, 0); // 16 字节补零到 32
  wipe_bytes(okm);

  const Bytes expected =
      common::Sha256::hmac(hmac_key_, concat({padded16(peer_challenge_), padded16(self_challenge_)}));
  if (request.kcf.size() != common::Sha256::DIGEST_BYTES || !constant_time_equal(expected, request.kcf)) {
    base_.set_state(ProtocolState::ERROR);
    throw HcFailure(HcError::VERIFY_PROOF_FAILED);
  }
  service_key_ = Hkdf::sha256(session_key_, salt_, KeyAgreementConst::return_key_info(),
                              static_cast<std::size_t>(key_length_));
  const Bytes proof =
      common::Sha256::hmac(hmac_key_, concat({padded16(self_challenge_), padded16(peer_challenge_)}));
  base_.set_state(ProtocolState::FINISH);
  return HiChainBuild::pake_server_confirm(proof);
}

void PakeServer::wipe() {
  hicar7::auth::wipe_bytes(esk_);
  hicar7::auth::wipe_bytes(session_key_);
  hicar7::auth::wipe_bytes(hmac_key_);
  hicar7::auth::wipe_bytes(service_key_);
}

// ── ExchangeServer

ExchangeServer::Result ExchangeServer::respond(PakeServer& pake, const ExchangeMessage& request,
                                               const LocalIdentity& identity, RandomSource& random) {
  const Bytes key = pake.session_key();
  const std::optional<Bytes> plain =
      decrypt_payload_strict(key, request.cipher, KeyAgreementConst::exchange_request_aad(),
                             KeyAgreementConst::EXCHANGE_PLAIN_MAX);
  if (!plain) throw HcFailure(HcError::DECRYPT_FAILED);
  if (plain->size() <= Ed25519::SIGNATURE_BYTES) throw HcFailure(HcError::SIGN_TOO_SHORT);
  const std::size_t auth_info_size = plain->size() - Ed25519::SIGNATURE_BYTES;
  const Bytes auth_info(plain->begin(), plain->begin() + static_cast<std::ptrdiff_t>(auth_info_size));
  const Bytes signature(plain->begin() + static_cast<std::ptrdiff_t>(auth_info_size), plain->end());
  const std::optional<std::pair<Bytes, Bytes>> peer = parse_auth_info(auth_info);
  if (!peer) throw HcFailure(HcError::DECRYPT_FAILED);
  const Bytes& peer_auth_id = peer->first;
  const Bytes& peer_public_key = peer->second;

  const Bytes peer_sign_source =
      concat({padded16(pake.peer_challenge()), padded16(pake.self_challenge()), auth_info});
  const Bytes peer_digest = common::Sha256::hash(peer_sign_source);
  if (!Ed25519::verify(peer_public_key.data(), peer_digest.data(), peer_digest.size(), signature.data())) {
    throw HcFailure(HcError::VERIFY_EXCHANGE_FAILED);
  }

  const std::string self_info_text = HiChainBuild::exchange_auth_info(pake.self_id(), identity.public_key());
  const Bytes self_info(self_info_text.begin(), self_info_text.end());
  const Bytes self_sign_source =
      concat({padded16(pake.self_challenge()), padded16(pake.peer_challenge()), self_info});
  const Bytes self_digest = common::Sha256::hash(self_sign_source);
  const Bytes self_sign = identity.sign(self_digest);
  const Bytes cipher = encrypt_payload(key, concat({self_info, self_sign}),
                                       KeyAgreementConst::exchange_response_aad(), random);
  Result result;
  result.response = HiChainBuild::exchange_response(cipher);
  result.peer_auth_id = peer_auth_id;
  result.peer_public_key = peer_public_key;
  return result;
}

// ── StsServer

StsServer::StsServer(Bytes self_id, Bytes peer_id, int key_length, const LocalIdentity& identity,
                     RandomSource& random, PeerPublicKey peer_public_key)
    : self_id_(std::move(self_id)),
      peer_id_(std::move(peer_id)),
      key_length_(key_length),
      identity_(identity),
      random_(random),
      peer_public_key_(std::move(peer_public_key)) {}

std::string StsServer::start_response(const StsStartRequest& request) {
  if (cached_start_response_) return *cached_start_response_;
  if (!base_.can_send_start_response()) throw HcFailure(HcError::PROTOCOL_STATE_ERROR);
  if (!KeyAgreementVersion::is_peer_supported(request.current, request.minimum)) {
    base_.set_state(ProtocolState::ERROR);
    throw HcFailure(HcError::VERSION_UNSUPPORT);
  }
  peer_challenge_ = request.challenge;
  peer_ephemeral_public_ = request.epk;
  if (base_.state() == ProtocolState::INIT) {
    self_ephemeral_private_ = random_.next(X25519::KEY_BYTES);
    self_ephemeral_public_ = X25519::base(self_ephemeral_private_);
    salt_ = random_.next(KeyAgreementConst::SALT_LENGTH);
  }
  const std::optional<Bytes> shared = x25519_agree(self_ephemeral_private_, peer_ephemeral_public_);
  if (!shared) {
    base_.set_state(ProtocolState::ERROR);
    throw HcFailure(HcError::COMPUTE_STS_SHARED_SECRET_FAILED);
  }
  session_key_ = Hkdf::sha256(*shared, salt_, KeyAgreementConst::sts_auth_info(),
                              KeyAgreementConst::STS_SESSION_KEY_LENGTH);

  const Bytes sign_source =
      concat({self_ephemeral_public_, self_id_, peer_ephemeral_public_, peer_id_});
  const Bytes sign_digest = common::Sha256::hash(sign_source);
  const Bytes signature = identity_.sign(sign_digest);
  const Bytes auth_data = encrypt_payload(session_key_, signature, peer_challenge_, random_);
  if (base_.state() == ProtocolState::INIT) {
    my_challenge_ = random_.next(KeyAgreementConst::CHALLENGE_LENGTH);
  }
  const std::string text = HiChainBuild::auth_start_response(auth_data, my_challenge_,
                                                            self_ephemeral_public_, salt_, self_id_,
                                                            kPeerUserTypeAccessory);
  base_.set_state(ProtocolState::START_RESPONSE);
  cached_start_response_ = text;
  return text;
}

std::string StsServer::end_response(const StsEndRequest& request) {
  if (cached_end_response_) return *cached_end_response_;
  if (!base_.can_send_end_response()) throw HcFailure(HcError::PROTOCOL_STATE_ERROR);
  const std::optional<Bytes> signature =
      decrypt_payload_strict(session_key_, request.auth_data, my_challenge_, KeyAgreementConst::STS_PLAIN_MAX);
  if (!signature) {
    base_.set_state(ProtocolState::ERROR);
    throw HcFailure(HcError::DECRYPT_FAILED);
  }
  if (signature->size() > Ed25519::SIGNATURE_BYTES) {
    base_.set_state(ProtocolState::ERROR);
    throw HcFailure(HcError::MEMCPY_ERROR);
  }
  const Bytes message = concat({peer_ephemeral_public_, peer_id_, self_ephemeral_public_, self_id_});
  const Bytes message_digest = common::Sha256::hash(message);
  const std::optional<Bytes> peer_key = peer_public_key_();
  if (!peer_key ||
      !Ed25519::verify(peer_key->data(), message_digest.data(), message_digest.size(),
                       signature->data())) {
    base_.set_state(ProtocolState::ERROR);
    throw HcFailure(HcError::VERIFY_PROOF_FAILED);
  }
  const Bytes auth_return = encrypt_payload(session_key_, Bytes{0}, peer_challenge_, random_);
  service_key_ = Hkdf::sha256(session_key_, salt_, KeyAgreementConst::return_key_info(),
                              static_cast<std::size_t>(key_length_));
  const std::string text = HiChainBuild::auth_ack_response(auth_return);
  base_.set_state(ProtocolState::FINISH);
  cached_end_response_ = text;
  return text;
}

void StsServer::wipe() {
  hicar7::auth::wipe_bytes(self_ephemeral_private_);
  hicar7::auth::wipe_bytes(session_key_);
  hicar7::auth::wipe_bytes(service_key_);
}

} // namespace hicar7::auth
