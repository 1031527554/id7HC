// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/auth/TrustStore.kt、TrustStoreCodec.kt。
#include "auth/trust_store.h"

#include "auth/ed25519.h"
#include "common/byte_reader.h"
#include "common/byte_writer.h"
#include "common/error.h"
#include "common/sha256.h"

#include <algorithm>
#include <string>

namespace hicar7::auth {
namespace {

Bytes ed25519_public_key(const Bytes& seed) {
  Bytes out(Ed25519::PUBLIC_KEY_BYTES);
  Ed25519::public_key(out.data(), seed.data());
  return out;
}

void require_auth_id(const Bytes& id, const char* what) {
  if (id.empty() || id.size() > kMaxAuthIdBytes) {
    throw common::RangeError(std::string(what) + " 长度必须是 1～64 字节");
  }
}

} // namespace

// ── ServiceId

ServiceId ServiceId::of(const common::AuthServiceIdentity& service) {
  // SHA-256(packageName ‖ serviceType)
  Bytes input;
  const std::string& package_name = service.package_name;
  const std::string& service_type = service.service_type;
  input.insert(input.end(), package_name.begin(), package_name.end());
  input.insert(input.end(), service_type.begin(), service_type.end());
  return ServiceId(common::Sha256::hash(input));
}

ServiceId ServiceId::from_bytes(const Bytes& bytes) {
  if (bytes.size() != SIZE) throw common::RangeError("ServiceId 必须是 32 字节");
  return ServiceId(bytes);
}

// ── LocalIdentity

LocalIdentity::LocalIdentity(ServiceId service_id, Bytes auth_id, Bytes private_key)
    : service_id_(std::move(service_id)), auth_id_(std::move(auth_id)), private_key_(std::move(private_key)) {
  require_auth_id(auth_id_, "authId");
  if (private_key_.size() != Ed25519::SEED_BYTES) {
    throw common::RangeError("私钥必须是 32 字节");
  }
  public_key_ = ed25519_public_key(private_key_);
}

Bytes LocalIdentity::sign(const Bytes& message) const {
  Bytes out(Ed25519::SIGNATURE_BYTES);
  Ed25519::sign(out.data(), private_key_.data(), message.data(), message.size());
  return out;
}

// ── TrustedPeer

TrustedPeer::TrustedPeer(ServiceId service_id, Bytes auth_id, Bytes public_key, int user_type, int pair_type)
    : service_id_(std::move(service_id)),
      auth_id_(std::move(auth_id)),
      public_key_(std::move(public_key)),
      user_type_(user_type),
      pair_type_(pair_type) {
  require_auth_id(auth_id_, "authId");
  if (public_key_.size() != Ed25519::PUBLIC_KEY_BYTES) {
    throw common::RangeError("公钥必须是 32 字节");
  }
  if (user_type_ < 0 || user_type_ > 255 || pair_type_ < 0 || pair_type_ > 255) {
    throw common::RangeError("userType/pairType 越界");
  }
}

// ── TrustStoreSnapshot

TrustStoreSnapshot::TrustStoreSnapshot(std::vector<LocalIdentity> identities, std::vector<TrustedPeer> peers)
    : identities_(std::move(identities)), peers_(std::move(peers)) {
  for (std::size_t i = 0; i < identities_.size(); ++i) {
    for (std::size_t j = 0; j < i; ++j) {
      if (identities_[j].matches(identities_[i].service_id(), identities_[i].auth_id())) {
        throw common::RangeError("本机身份重复");
      }
    }
  }
  for (std::size_t i = 0; i < peers_.size(); ++i) {
    for (std::size_t j = 0; j < i; ++j) {
      if (peers_[j].matches(peers_[i].service_id(), peers_[i].auth_id())) {
        throw common::RangeError("对端记录重复");
      }
    }
  }
}

const TrustStoreSnapshot& TrustStoreSnapshot::empty() {
  static const TrustStoreSnapshot instance({}, {});
  return instance;
}

// ── InMemoryTrustStore

InMemoryTrustStore::InMemoryTrustStore(TrustStoreSnapshot initial)
    : identities_(initial.identities()), peers_(initial.peers()) {}

std::optional<LocalIdentity> InMemoryTrustStore::find_local_identity(const ServiceId& service_id,
                                                                    const Bytes& auth_id) const {
  for (const LocalIdentity& identity : identities_) {
    if (identity.matches(service_id, auth_id)) return identity;
  }
  return std::nullopt;
}

std::optional<TrustedPeer> InMemoryTrustStore::find_peer(const ServiceId& service_id,
                                                         const Bytes& auth_id) const {
  for (const TrustedPeer& peer : peers_) {
    if (peer.matches(service_id, auth_id)) return peer;
  }
  return std::nullopt;
}

void InMemoryTrustStore::commit_pairing(const LocalIdentity& identity, const TrustedPeer& peer) {
  identities_.erase(std::remove_if(identities_.begin(), identities_.end(),
                                   [&](const LocalIdentity& existing) {
                                     return existing.matches(identity.service_id(), identity.auth_id());
                                   }),
                    identities_.end());
  identities_.push_back(identity);
  peers_.erase(std::remove_if(peers_.begin(), peers_.end(),
                              [&](const TrustedPeer& existing) {
                                return existing.matches(peer.service_id(), peer.auth_id());
                              }),
               peers_.end());
  peers_.push_back(peer);
}

bool InMemoryTrustStore::remove_peer(const ServiceId& service_id, const Bytes& auth_id) {
  const std::size_t before = peers_.size();
  peers_.erase(std::remove_if(peers_.begin(), peers_.end(),
                              [&](const TrustedPeer& existing) {
                                return existing.matches(service_id, auth_id);
                              }),
               peers_.end());
  return peers_.size() != before;
}

TrustStoreSnapshot InMemoryTrustStore::snapshot() const {
  return TrustStoreSnapshot(identities_, peers_);
}

// ── TrustStoreCodec

Bytes TrustStoreCodec::encode(const TrustStoreSnapshot& snapshot) {
  if (snapshot.identities().size() > 0xFFFF || snapshot.peers().size() > 0xFFFF) {
    throw common::RangeError("记录过多");
  }
  common::ByteWriter w(256);
  const std::uint8_t magic[4] = {'O', 'H', 'T', 'S'};
  w.bytes(magic, 4).u16_be(FORMAT_VERSION);
  w.u16_be(static_cast<std::uint32_t>(snapshot.identities().size()));
  for (const LocalIdentity& identity : snapshot.identities()) {
    w.bytes(identity.service_id().bytes())
        .u8(static_cast<std::uint32_t>(identity.auth_id().size()))
        .bytes(identity.auth_id())
        .bytes(identity.private_key())
        .bytes(identity.public_key());
  }
  w.u16_be(static_cast<std::uint32_t>(snapshot.peers().size()));
  for (const TrustedPeer& peer : snapshot.peers()) {
    w.bytes(peer.service_id().bytes())
        .u8(static_cast<std::uint32_t>(peer.auth_id().size()))
        .bytes(peer.auth_id())
        .bytes(peer.public_key())
        .u8(static_cast<std::uint32_t>(peer.user_type()))
        .u8(static_cast<std::uint32_t>(peer.pair_type()));
  }
  return w.to_bytes();
}

TrustStoreSnapshot TrustStoreCodec::decode(const Bytes& data) {
  common::ByteReader r(data);
  bool magic_ok = true;
  for (int i = 0; i < 4; ++i) {
    const std::uint8_t expected = static_cast<std::uint8_t>("OHTS"[i]);
    if (r.u8() != expected) magic_ok = false;
  }
  if (!magic_ok) throw common::MalformedMessage("信任库魔数不对");
  const std::uint32_t version = r.u16_be();
  if (version != FORMAT_VERSION) {
    throw common::MalformedMessage("不认识的信任库版本: " + std::to_string(version));
  }
  const auto read_auth_id = [&r]() -> Bytes {
    const std::uint32_t length = r.u8();
    if (length < 1 || length > kMaxAuthIdBytes) {
      throw common::MalformedMessage("authId 长度非法: " + std::to_string(length));
    }
    return r.bytes(length);
  };

  std::vector<LocalIdentity> identities;
  const std::uint32_t identity_count = r.u16_be();
  for (std::uint32_t i = 0; i < identity_count; ++i) {
    const ServiceId service_id = ServiceId::from_bytes(r.bytes(ServiceId::SIZE));
    const Bytes auth_id = read_auth_id();
    const Bytes private_key = r.bytes(32);
    const Bytes public_key = r.bytes(32);
    LocalIdentity identity(service_id, auth_id, private_key);
    if (identity.public_key() != public_key) {
      throw common::MalformedMessage("信任库里的本机公钥与私钥不匹配");
    }
    identities.push_back(std::move(identity));
  }

  std::vector<TrustedPeer> peers;
  const std::uint32_t peer_count = r.u16_be();
  for (std::uint32_t i = 0; i < peer_count; ++i) {
    const ServiceId service_id = ServiceId::from_bytes(r.bytes(ServiceId::SIZE));
    const Bytes auth_id = read_auth_id();
    const Bytes public_key = r.bytes(32);
    const std::uint32_t user_type = r.u8();
    const std::uint32_t pair_type = r.u8();
    peers.push_back(TrustedPeer(service_id, auth_id, public_key, static_cast<int>(user_type),
                                static_cast<int>(pair_type)));
  }
  if (r.remaining() != 0) {
    throw common::MalformedMessage("信任库结尾有多余数据: " + std::to_string(r.remaining()) + " 字节");
  }
  try {
    return TrustStoreSnapshot(std::move(identities), std::move(peers));
  } catch (const std::exception& e) {
    throw common::MalformedMessage(std::string("信任库内容非法: ") + e.what());
  }
}

} // namespace hicar7::auth
