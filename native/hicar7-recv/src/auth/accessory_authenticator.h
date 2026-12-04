// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/auth/KotlinAccessoryAuthenticator.kt。
// 上游含 OpenHarmony security_device_auth（Apache-2.0）的移植内容，见上游文件头。
//
// [AccessoryAuthenticator] 的纯 C++ 实现（车机角色）：首次连接走 6 位连接码（PAKE + 长期身份交换），
// 再次连接走 STS 免码认证。注入同一随机序列时，发出的每条消息逐字节相同。
//
// 放行规则：手机发起 PIN 绑定（BIND）时本次必须配了连接码；发起免码认证（AUTHENTICATE）时必须已信任该手机；
// 其余操作一律拒绝。取随机数的顺序也与上游一致：创建时若本机还没有长期身份，先取 32 字节生成 Ed25519 种子；
// PAKE 开始：salt 16 → 挑战 16 → 私有指数 32；身份交换：nonce 12；STS 开始：X25519 私钥 32 → salt 16 →
// nonce 12 → 挑战 16；STS 结束：nonce 12。
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "auth/hicar_auth_session.h"
#include "auth/key_agreement.h"
#include "auth/random.h"
#include "auth/trust_store.h"

namespace hicar7::auth {

class KotlinAccessoryAuthenticator : public AccessoryAuthenticator {
public:
  static constexpr int SESSION_KEY_LENGTH = 16;

  KotlinAccessoryAuthenticator(AccessoryAuthConfig config, TrustStore& trust_store, RandomSource& random);

  bool peer_trusted() const override { return peer_trusted_; }
  bool is_finished() const override { return finished_; }
  std::vector<AccessoryAction> on_message(const std::string& message) override;

  // 用同一个信任库和随机源创建认证器的工厂。
  static AccessoryAuthenticatorFactory factory(TrustStore& trust_store, RandomSource& random);

private:
  enum class State { INIT, KEY_AGREEMENT, OPERATION, OVER };
  enum class Modular { PAKE, STS, EXCHANGE, OTHER };
  struct Nav {
    Modular modular = Modular::OTHER;
    int step = 0;
    bool is_request = false;
  };
  struct Parsed {
    enum class Kind { PAKE_START, PAKE_END, EXCHANGE, STS_START, STS_END, RESPONSE } kind = Kind::RESPONSE;
    PakeStartRequest pake_start;
    PakeEndRequest pake_end;
    ExchangeMessage exchange;
    StsStartRequest sts_start;
    StsEndRequest sts_end;
    int response_code = 0;
  };

  // 原库在这种情形下不回包（会崩溃）；这里同样不回包，按失败结束。
  class SilentFailure : public std::exception {
  public:
    explicit SilentFailure(HcError error) : error_(error) {}
    HcError error() const { return error_; }
    const char* what() const noexcept override { return "SilentFailure"; }

  private:
    HcError error_;
  };

  std::vector<AccessoryAction> receive(const common::JsonValue& root);
  Parsed deserialize(int code, const common::JsonValue& root);
  Nav navigate(int code) const;
  void check_message_support(const Nav& nav, const Parsed& parsed);
  bool confirm(int op) const;
  bool is_legal(int op, Modular modular) const;
  void build_object(const Nav& nav);
  std::string process(const Parsed& parsed);
  std::string exchange(const ExchangeMessage& request);
  void set_result(int received_code, std::vector<AccessoryAction>& actions);
  void finish();

  static constexpr int kInvalidOperation = -1;

  // 注意成员顺序：identity_ 的初始化要用到 trust_store_ 与 random_，所以它们必须声明在它前面。
  ServiceId service_id_;
  Bytes self_id_;
  Bytes peer_id_;
  std::optional<Bytes> pin_;
  TrustStore& trust_store_;
  RandomSource& random_;
  LocalIdentity identity_;
  bool peer_trusted_ = false;

  State state_ = State::INIT;
  State last_state_ = State::INIT;
  int operation_code_ = HcOperation::NO_OPERATION;
  std::unique_ptr<PakeServer> pake_;
  std::unique_ptr<StsServer> sts_;
  bool pake_client_built_ = false;
  std::optional<Bytes> session_key_;
  bool finished_ = false;
};

} // namespace hicar7::auth
