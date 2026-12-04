// SPDX-License-Identifier: GPL-3.0-only
// 信任库落盘：把 `TrustStoreCodec` 的快照写到一个文件里，供免码回连使用。
//
// 为什么必须落盘：不落盘时每次服务重启都要用户重新配对手机——最影响日常体验的一环。
//
// 三条必须坚持的语义（都会在测试里锁住）：
//   1. **文件不存在 = 空库**（第一次运行，不是错误）；
//      **文件损坏或版本不认识 = 明确报错**，绝不能静默当成空库——静默清空会悄悄让用户重新配对，
//      这是最难排查的一类问题。
//   2. **原子替换**：写同目录临时文件 → `fsync` → `rename`。任何一步失败，**旧文件必须仍然可用**
//      （掉电/磁盘满时不能出现半个文件）。
//   3. **权限 0600**：文件里有本机 Ed25519 私钥种子，不能让同机其它用户读到。
//
// 路径由调用方注入（本模块不写死车机路径）；假定**单写者**（本服务一个进程）。
#pragma once

#include <cstdint>
#include <string>

#include "auth/trust_store.h"

namespace hicar7::auth {

// 写快照的原子替换。fsync=true 时先 fsync 文件再 rename，并对所在目录 fsync（尽力而为）。
// 失败抛 common::RangeError，且**不动**目标文件。临时文件名为 `<path>.tmp.<pid>`，失败时清理。
// 返回写入的字节数（调用方用于观测，不必再自己编码一遍）。
std::size_t write_snapshot_atomically(const std::string& path, const TrustStoreSnapshot& snapshot,
                                      bool fsync);

// 落地在文件上的信任库：读在构造时完成，之后每次变更立即原子写回。
class FileTrustStore : public TrustStore {
public:
  struct Options {
    std::string path;        // 由调用方注入
    bool fsync = true;       // "已确认的配对必须活过掉电" —— 默认 true
    bool sync_directory = true;
  };

  // 文件不存在 → 空库；损坏/版本不认识 → 抛 common::MalformedMessage；打不开/读不了 → RangeError。
  explicit FileTrustStore(Options options);

  std::optional<LocalIdentity> find_local_identity(const ServiceId& service_id,
                                                   const Bytes& auth_id) const override;
  std::optional<TrustedPeer> find_peer(const ServiceId& service_id,
                                       const Bytes& auth_id) const override;
  // 写盘失败时抛异常（本次配对按失败处理），**旧文件保持原样**。
  void commit_pairing(const LocalIdentity& identity, const TrustedPeer& peer) override;

  // 「忘记此设备」：删除并落盘；返回是否有删除。写盘失败抛异常（内存里的删除也回滚）。
  bool remove_peer(const ServiceId& service_id, const Bytes& auth_id);

  // 注意：按值返回。`InMemoryTrustStore::snapshot()` 本身按值返回，返回引用会悬垂
  //（-Wreturn-stack-address 抓到过这一类）。
  TrustStoreSnapshot snapshot() const { return inner_.snapshot(); }
  const std::string& path() const { return options_.path; }
  std::uint64_t writes() const { return writes_; }
  std::uint64_t bytes_written() const { return bytes_written_; }

private:
  Options options_;
  InMemoryTrustStore inner_;
  std::uint64_t writes_ = 0;
  std::uint64_t bytes_written_ = 0;
};

} // namespace hicar7::auth
