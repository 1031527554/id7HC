// SPDX-License-Identifier: GPL-3.0-only
// 信任库落盘的行为测试。重点不是"能存能读"，而是三条会直接影响用户与排查的语义：
//   · 文件不存在 = 空库（首次运行），但**损坏/版本不认识必须报错**（静默清空会悄悄让用户重新配对）；
//   · 写盘失败时**旧文件必须仍然可用**（掉电/磁盘满不能出现半个文件）；
//   · 文件权限 0600（里面有本机私钥种子）。
#include "auth/trust_store_file.h"

#include "check.h"
#include "auth/trust_store.h"
#include "common/bytes.h"
#include "common/error.h"
#include "common/identity.h"

#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using hicar7::auth::FileTrustStore;
using hicar7::auth::InMemoryTrustStore;
using hicar7::auth::LocalIdentity;
using hicar7::auth::ServiceId;
using hicar7::auth::TrustedPeer;
using hicar7::auth::TrustStoreCodec;
using hicar7::auth::TrustStoreSnapshot;
using hicar7::auth::write_snapshot_atomically;
using hicar7::common::AuthServiceIdentity;
using hicar7::common::Bytes;
using hicar7::common::MalformedMessage;
using hicar7::common::RangeError;
using hicar7::common::to_hex;

namespace {

std::string temp_dir() {
  char templ[] = "/tmp/hicar7-trust-XXXXXX";
  const char* dir = ::mkdtemp(templ);
  if (dir == nullptr) throw std::runtime_error("mkdtemp failed");
  return std::string(dir);
}

ServiceId service_id() {
  return ServiceId::of(AuthServiceIdentity::make("org.example.auth", "EXAMPLE"));
}

Bytes auth_id_of(const std::string& text) { return Bytes(text.begin(), text.end()); }

LocalIdentity local_identity(std::uint8_t seed_byte = 0x11) {
  return LocalIdentity(service_id(), auth_id_of("car-01"), Bytes(32, seed_byte));
}

TrustedPeer peer_for(const LocalIdentity& local, const std::string& phone, std::uint8_t key_byte) {
  // 对端公钥用一条合法的 Ed25519 公钥；用不同种子造两台"手机"
  const LocalIdentity other = LocalIdentity(service_id(), auth_id_of("x"), Bytes(32, key_byte));
  (void)local;
  return TrustedPeer(service_id(), auth_id_of(phone), other.public_key());
}

Bytes read_file(const std::string& path) {
  const int fd = ::open(path.c_str(), O_RDONLY);
  if (fd < 0) return Bytes{};
  Bytes out;
  char buffer[512];
  ssize_t n;
  while ((n = ::read(fd, buffer, sizeof(buffer))) > 0) {
    out.insert(out.end(), buffer, buffer + n);
  }
  ::close(fd);
  return out;
}

void write_file(const std::string& path, const Bytes& bytes) {
  const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0) throw std::runtime_error("open failed");
  if (!bytes.empty()) {
    const ssize_t written = ::write(fd, bytes.data(), bytes.size());
    (void)written;
  }
  ::close(fd);
}

std::string temp_path_for(const std::string& path) {
  return path + ".tmp." + std::to_string(static_cast<long>(::getpid()));
}

} // namespace

HICAR7_TEST(trust_file_absent_path_starts_empty) {
  const std::string dir = temp_dir();
  const std::string path = dir + "/trust.bin"; // 不存在
  FileTrustStore store(FileTrustStore::Options{path, true, true});
  CHECK_EQ(store.snapshot().identities().size(), std::size_t{0});
  CHECK_EQ(store.snapshot().peers().size(), std::size_t{0});
  CHECK_TRUE(!store.find_peer(service_id(), auth_id_of("phone-01")).has_value());
  CHECK_EQ(store.writes(), 0u);
  ::rmdir(dir.c_str());
}

HICAR7_TEST(trust_file_round_trips_after_reload) {
  const std::string dir = temp_dir();
  const std::string path = dir + "/trust.bin";
  const LocalIdentity local = local_identity();
  const TrustedPeer peer = peer_for(local, "phone-01", 0x22);
  {
    FileTrustStore store(FileTrustStore::Options{path, true, true});
    store.commit_pairing(local, peer);
    CHECK_EQ(store.writes(), 1u);
    CHECK_TRUE(store.find_peer(service_id(), auth_id_of("phone-01")).has_value());
  }

  // 重新打开 = 模拟服务重启：免码回连就靠这一步
  FileTrustStore reloaded(FileTrustStore::Options{path, true, true});
  const auto identity = reloaded.find_local_identity(service_id(), auth_id_of("car-01"));
  const auto found = reloaded.find_peer(service_id(), auth_id_of("phone-01"));
  CHECK_TRUE(identity.has_value());
  CHECK_TRUE(found.has_value());
  if (identity.has_value()) {
    CHECK_EQ(to_hex(identity->private_key()), to_hex(local.private_key()));
    CHECK_EQ(to_hex(identity->public_key()), to_hex(local.public_key()));
  }
  if (found.has_value()) {
    CHECK_EQ(to_hex(found->public_key()), to_hex(peer.public_key()));
    CHECK_EQ(found->user_type(), TrustedPeer::USER_TYPE_CONTROLLER);
    CHECK_EQ(found->pair_type(), TrustedPeer::PAIR_TYPE_BIND);
  }
  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(trust_file_rejects_corrupt_content_without_erasing_it) {
  const std::string dir = temp_dir();
  const std::string path = dir + "/trust.bin";
  const Bytes garbage = {0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02};
  write_file(path, garbage);
  CHECK_THROWS(MalformedMessage, FileTrustStore(FileTrustStore::Options{path, true, true}));
  // 关键：报错不能顺手把文件清掉（否则用户再也回不到原状态）
  CHECK_EQ(to_hex(read_file(path)), to_hex(garbage));
  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(trust_file_rejects_an_unknown_version_without_erasing_it) {
  const std::string dir = temp_dir();
  const std::string path = dir + "/trust.bin";
  const LocalIdentity local = local_identity();
  // 先写一份合法内容，再把版本号改成 2
  {
    FileTrustStore store(FileTrustStore::Options{path, true, true});
    store.commit_pairing(local, peer_for(local, "phone-01", 0x22));
  }
  Bytes content = read_file(path);
  CHECK_TRUE(content.size() > 6);
  content[4] = 0x00;
  content[5] = 0x02; // 版本 2：不认识
  write_file(path, content);
  CHECK_THROWS(MalformedMessage, FileTrustStore(FileTrustStore::Options{path, true, true}));
  CHECK_EQ(to_hex(read_file(path)), to_hex(content)); // 原样保留，等用户/我们处理
  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(trust_file_keeps_only_the_latest_state) {
  const std::string dir = temp_dir();
  const std::string path = dir + "/trust.bin";
  const LocalIdentity local = local_identity();
  {
    FileTrustStore store(FileTrustStore::Options{path, true, true});
    store.commit_pairing(local, peer_for(local, "phone-01", 0x22));
    store.commit_pairing(local, peer_for(local, "phone-02", 0x33));
    // 同一台手机重新配对：应当只剩最新那条，不是追加历史
    store.commit_pairing(local, peer_for(local, "phone-01", 0x44));
    CHECK_EQ(store.writes(), 3u);
  }
  FileTrustStore reloaded(FileTrustStore::Options{path, true, true});
  CHECK_EQ(reloaded.snapshot().peers().size(), std::size_t{2});
  CHECK_EQ(reloaded.snapshot().identities().size(), std::size_t{1});
  const auto updated = reloaded.find_peer(service_id(), auth_id_of("phone-01"));
  CHECK_TRUE(updated.has_value());
  if (updated.has_value()) {
    const LocalIdentity expected = LocalIdentity(service_id(), auth_id_of("x"), Bytes(32, 0x44));
    CHECK_EQ(to_hex(updated->public_key()), to_hex(expected.public_key()));
  }
  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(trust_file_failed_write_leaves_the_old_file_usable) {
  const std::string dir = temp_dir();
  const std::string path = dir + "/trust.bin";
  const LocalIdentity local = local_identity();
  {
    FileTrustStore store(FileTrustStore::Options{path, true, true});
    store.commit_pairing(local, peer_for(local, "phone-01", 0x22));
  }
  const Bytes before = read_file(path);
  CHECK_TRUE(!before.empty());

  // 让"创建临时文件"这一步失败：在临时文件的位置放一个目录（open 会得到 EISDIR）
  const std::string temp = temp_path_for(path);
  CHECK_EQ(::mkdir(temp.c_str(), 0700), 0);
  {
    FileTrustStore store(FileTrustStore::Options{path, true, true});
    CHECK_THROWS(RangeError, store.commit_pairing(local, peer_for(local, "phone-02", 0x33)));
    // 内存里也要回滚：不能出现"内存记得、磁盘没有"的信任关系
    CHECK_TRUE(!store.find_peer(service_id(), auth_id_of("phone-02")).has_value());
    CHECK_EQ(store.writes(), 0u);
  }
  CHECK_EQ(to_hex(read_file(path)), to_hex(before)); // 旧文件一字未动，仍然可用
  FileTrustStore reloaded(FileTrustStore::Options{path, true, true});
  CHECK_TRUE(reloaded.find_peer(service_id(), auth_id_of("phone-01")).has_value());
  ::rmdir(temp.c_str());
  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(trust_file_is_private_to_the_owner) {
  const std::string dir = temp_dir();
  const std::string path = dir + "/trust.bin";
  const LocalIdentity local = local_identity();
  FileTrustStore store(FileTrustStore::Options{path, true, true});
  store.commit_pairing(local, peer_for(local, "phone-01", 0x22));
  struct stat status {};
  CHECK_EQ(::stat(path.c_str(), &status), 0);
  CHECK_EQ(static_cast<int>(status.st_mode & 0777), 0600); // 里面有私钥种子
  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(trust_file_matches_the_in_memory_codec) {
  const std::string dir = temp_dir();
  const std::string path = dir + "/trust.bin";
  const LocalIdentity local = local_identity();
  const TrustedPeer peer = peer_for(local, "phone-01", 0x22);

  FileTrustStore store(FileTrustStore::Options{path, true, true});
  store.commit_pairing(local, peer);

  InMemoryTrustStore memory;
  memory.commit_pairing(local, peer);
  // 两条路得到的快照编码必须完全一致（否则"落盘"与"内存"两个世界会慢慢分叉）
  CHECK_EQ(to_hex(TrustStoreCodec::encode(store.snapshot())),
           to_hex(TrustStoreCodec::encode(memory.snapshot())));
  CHECK_EQ(to_hex(read_file(path)), to_hex(TrustStoreCodec::encode(store.snapshot())));
  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(trust_file_remove_peer_persists) {
  const std::string dir = temp_dir();
  const std::string path = dir + "/trust.bin";
  const LocalIdentity local = local_identity();
  {
    FileTrustStore store(FileTrustStore::Options{path, true, true});
    store.commit_pairing(local, peer_for(local, "phone-01", 0x22));
    store.commit_pairing(local, peer_for(local, "phone-02", 0x33));
    CHECK_TRUE(store.remove_peer(service_id(), auth_id_of("phone-01")));
    CHECK_TRUE(!store.remove_peer(service_id(), auth_id_of("phone-01"))); // 第二次没有可删的
  }
  FileTrustStore reloaded(FileTrustStore::Options{path, true, true});
  CHECK_EQ(reloaded.snapshot().peers().size(), std::size_t{1});
  CHECK_TRUE(!reloaded.find_peer(service_id(), auth_id_of("phone-01")).has_value());
  CHECK_TRUE(reloaded.find_peer(service_id(), auth_id_of("phone-02")).has_value());
  ::unlink(path.c_str());
  ::rmdir(dir.c_str());
}

HICAR7_TEST(trust_file_write_helper_rejects_an_empty_path) {
  CHECK_THROWS(RangeError, write_snapshot_atomically("", TrustStoreSnapshot::empty(), false));
}
