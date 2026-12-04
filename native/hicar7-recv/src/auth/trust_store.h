// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/auth/TrustStore.kt、TrustStoreCodec.kt。
//
// 长期身份与信任关系：本机（车机）Ed25519 身份 + 已配对手机的公钥。
// 分区键是 ServiceId = SHA-256(packageName ‖ serviceType)——换了身份资产里的认证服务身份，
// 旧记录自然不再匹配。
//
// 落盘格式（TrustStoreCodec，版本 1，多字节整数一律大端）：
//   "OHTS" | u16 版本=1 | u16 本机条数 n | n×{serviceId32|u8 authId 长度|authId|私钥 32|公钥 32}
//          | u16 对端条数 m | m×{serviceId32|u8 authId 长度|authId|公钥 32|u8 userType|u8 pairType}
// 文件路径由调用方注入（本模块不写死车机路径）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "common/bytes.h"
#include "common/identity.h"

namespace hicar7::auth {

using common::Bytes;

// 认证身份（ASCII 原文）长度上限，与上游 AccessoryAuthConfig.MAX_AUTH_ID_BYTES 一致。
inline constexpr std::size_t kMaxAuthIdBytes = 64;

// 认证服务身份的摘要：SHA-256(packageName ‖ serviceType)，32 字节。
class ServiceId {
public:
  static constexpr std::size_t SIZE = 32;

  static ServiceId of(const common::AuthServiceIdentity& service);
  static ServiceId from_bytes(const Bytes& bytes);

  const Bytes& bytes() const { return bytes_; }
  bool operator==(const ServiceId& other) const { return bytes_ == other.bytes_; }

private:
  explicit ServiceId(Bytes bytes) : bytes_(std::move(bytes)) {}
  Bytes bytes_;
};

// 本机长期身份：Ed25519 密钥对，用 32 字节私钥种子表示。
class LocalIdentity {
public:
  LocalIdentity(ServiceId service_id, Bytes auth_id, Bytes private_key);

  const ServiceId& service_id() const { return service_id_; }
  const Bytes& auth_id() const { return auth_id_; }
  const Bytes& private_key() const { return private_key_; }
  const Bytes& public_key() const { return public_key_; }

  Bytes sign(const Bytes& message) const;

  bool matches(const ServiceId& service_id, const Bytes& auth_id) const {
    return service_id_ == service_id && auth_id_ == auth_id;
  }

private:
  ServiceId service_id_;
  Bytes auth_id_;
  Bytes private_key_;
  Bytes public_key_;
};

// 已信任的对端：配对时交换得到的 Ed25519 长期公钥。
// userType/pairType 沿用认证库取值：车机记下的手机都是控制端（1），经 PIN 绑定（0）。
class TrustedPeer {
public:
  static constexpr int USER_TYPE_ACCESSORY = 0;
  static constexpr int USER_TYPE_CONTROLLER = 1;
  static constexpr int PAIR_TYPE_BIND = 0;
  static constexpr int PAIR_TYPE_AUTH = 1;

  TrustedPeer(ServiceId service_id, Bytes auth_id, Bytes public_key,
              int user_type = USER_TYPE_CONTROLLER, int pair_type = PAIR_TYPE_BIND);

  const ServiceId& service_id() const { return service_id_; }
  const Bytes& auth_id() const { return auth_id_; }
  const Bytes& public_key() const { return public_key_; }
  int user_type() const { return user_type_; }
  int pair_type() const { return pair_type_; }

  bool matches(const ServiceId& service_id, const Bytes& auth_id) const {
    return service_id_ == service_id && auth_id_ == auth_id;
  }

private:
  ServiceId service_id_;
  Bytes auth_id_;
  Bytes public_key_;
  int user_type_ = USER_TYPE_CONTROLLER;
  int pair_type_ = PAIR_TYPE_BIND;
};

// 存储内容的快照（持久化用）。构造时检查同身份重复。
class TrustStoreSnapshot {
public:
  TrustStoreSnapshot(std::vector<LocalIdentity> identities, std::vector<TrustedPeer> peers);

  const std::vector<LocalIdentity>& identities() const { return identities_; }
  const std::vector<TrustedPeer>& peers() const { return peers_; }

  static const TrustStoreSnapshot& empty();

private:
  std::vector<LocalIdentity> identities_;
  std::vector<TrustedPeer> peers_;
};

// 长期身份与信任关系的存储接口。落盘（以及加密保护私钥）由平台层实现。
// commit_pairing 失败时抛异常（对应上游 IOException），本次配对按失败处理。
class TrustStore {
public:
  virtual ~TrustStore() = default;
  virtual std::optional<LocalIdentity> find_local_identity(const ServiceId& service_id,
                                                           const Bytes& auth_id) const = 0;
  virtual std::optional<TrustedPeer> find_peer(const ServiceId& service_id,
                                               const Bytes& auth_id) const = 0;
  virtual void commit_pairing(const LocalIdentity& identity, const TrustedPeer& peer) = 0;
};

// 内存实现：测试用，也可由平台层包一层做落盘。
class InMemoryTrustStore : public TrustStore {
public:
  explicit InMemoryTrustStore(TrustStoreSnapshot initial = TrustStoreSnapshot::empty());

  std::optional<LocalIdentity> find_local_identity(const ServiceId& service_id,
                                                   const Bytes& auth_id) const override;
  std::optional<TrustedPeer> find_peer(const ServiceId& service_id,
                                       const Bytes& auth_id) const override;
  void commit_pairing(const LocalIdentity& identity, const TrustedPeer& peer) override;

  // 删除一台手机的信任记录（例如用户在车机上「忘记此设备」）。
  bool remove_peer(const ServiceId& service_id, const Bytes& auth_id);
  TrustStoreSnapshot snapshot() const;

private:
  std::vector<LocalIdentity> identities_;
  std::vector<TrustedPeer> peers_;
};

// 版本化的字节串编解码。解码校验魔数、版本、长度、重复记录、公钥可由私钥推出、结尾无多余字节；
// 不认识的版本直接拒绝（不当成空库）。
struct TrustStoreCodec {
  static constexpr std::uint16_t FORMAT_VERSION = 1;

  static Bytes encode(const TrustStoreSnapshot& snapshot);
  // 格式不对抛 common::MalformedMessage（错误信息不含密钥内容）。
  static TrustStoreSnapshot decode(const Bytes& data);
};

} // namespace hicar7::auth
