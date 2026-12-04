// SPDX-License-Identifier: GPL-3.0-only
// 切片 auth 会话与 PAKE 的测试：与认证库车机角色（上游参考向量 auth-accessory-vectors.json，由
// OpenHarmony deviceauth_lite 的车机角色在注入确定性随机数后产出）逐字节对照。
//
// 覆盖：① 外层会话（分帧、设备握手、oper_type=3 封装）② 首次配对（PAKE + 长期身份交换）
// ③ 重启后的 STS 免码认证 ④ 错误连接码 ⑤ 38 个探针（错误路径与字段大小写规则）
// ⑥ 信任库版本化编解码 ⑦ 消息层与版本解析。
#include "auth/accessory_authenticator.h"
#include "auth/hicar_auth_session.h"
#include "auth/hichain_messages.h"
#include "auth/key_agreement.h"
#include "auth/modp.h"
#include "auth/trust_store.h"

#include "common/error.h"
#include "common/json.h"
#include "common/sha256.h"
#include "common/utf8.h"

#include "check.h"

#include <cstdint>
#include <cstdio>
#include <chrono>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

using hicar7::auth::AccessoryAction;
using hicar7::auth::AccessoryAuthConfig;
using hicar7::auth::AccessoryFailed;
using hicar7::auth::AccessoryProgress;
using hicar7::auth::AccessorySend;
using hicar7::auth::AccessorySucceeded;
using hicar7::auth::AuthFailure;
using hicar7::auth::AuthFailureKind;
using hicar7::auth::AuthMode;
using hicar7::auth::HiCarAuthAction;
using hicar7::auth::HiCarAuthConfig;
using hicar7::auth::HiCarAuthFailed;
using hicar7::auth::HiCarAuthHandshakeAnswered;
using hicar7::auth::HiCarAuthSend;
using hicar7::auth::HiCarAuthSession;
using hicar7::auth::HcError;
using hicar7::auth::InMemoryTrustStore;
using hicar7::auth::KotlinAccessoryAuthenticator;
using hicar7::auth::PinCodes;
using hicar7::auth::RandomSource;
using hicar7::auth::ServiceId;
using hicar7::auth::TrustStoreCodec;
using hicar7::common::Bytes;
using hicar7::common::JsonValue;
using hicar7::common::to_hex;

namespace {

// ── 确定性随机源：SHA-256(seed ‖ BE32(i)) 依次拼接，按取用顺序消耗（与向量文件的 random 字段一致）
class SequenceRandom : public RandomSource {
public:
  explicit SequenceRandom(std::string seed) : seed_(std::move(seed)) {}

  void next_bytes(std::uint8_t* out, std::size_t count) override {
    for (std::size_t i = 0; i < count; ++i) {
      if (position_ == block_.size()) refill();
      out[i] = block_[position_++];
    }
    drawn_ += count;
  }

  std::size_t drawn() const { return drawn_; }

private:
  void refill() {
    Bytes input(seed_.begin(), seed_.end());
    input.push_back(static_cast<std::uint8_t>((counter_ >> 24) & 0xFF));
    input.push_back(static_cast<std::uint8_t>((counter_ >> 16) & 0xFF));
    input.push_back(static_cast<std::uint8_t>((counter_ >> 8) & 0xFF));
    input.push_back(static_cast<std::uint8_t>(counter_ & 0xFF));
    block_ = hicar7::common::Sha256::hash(input);
    ++counter_;
    position_ = 0;
  }

  std::string seed_;
  Bytes block_;
  std::size_t position_ = 0;
  std::uint32_t counter_ = 0;
  std::size_t drawn_ = 0;
};

// ── 参考向量加载

const JsonValue& vectors() {
  static const JsonValue loaded = [] {
    /* 参考向量的候选路径：**不写死任何机器上的绝对路径** ✓（公开仓库里那种路径既泄隐私又是死链 ✗）。
       顺序：环境变量 → 相对当前工作目录的几层 → 由**编译期源文件路径**回溯仓库根（下面算）。 */
    std::vector<std::string> candidates;
    if (const char* from_env = std::getenv("HICAR7_AUTH_VECTORS")) candidates.push_back(from_env);
    candidates.push_back("oracle/vectors/reference/auth-accessory-vectors.json");
    candidates.push_back("../../../oracle/vectors/reference/auth-accessory-vectors.json");
    candidates.push_back("../../../../oracle/vectors/reference/auth-accessory-vectors.json");
    {
      // build-zig.sh 用绝对路径编译 ⇒ __FILE__ 是绝对路径；万一给的是相对路径，rfind 找不到就自然跳过 ✓
      const std::string file = __FILE__;
      const std::string tail = "native/hicar7-recv/tests/test_auth_session.cpp";
      const std::size_t at = file.rfind(tail);
      if (at != std::string::npos) {
        candidates.push_back(file.substr(0, at) + "oracle/vectors/reference/auth-accessory-vectors.json");
      }
    }
    for (const std::string& path : candidates) {
      if (path.empty()) continue;
      std::ifstream in(path);
      if (!in) continue;
      std::stringstream buffer;
      buffer << in.rdbuf();
      std::printf("auth vectors: %s\n", path.c_str());
      return hicar7::common::JsonCodec::parse(buffer.str(), "参考向量");
    }
    throw hicar7::common::RangeError(
        "找不到 auth-accessory-vectors.json（设 HICAR7_AUTH_VECTORS 或从仓库根运行测试）");
  }();
  return loaded;
}

const JsonValue& member(const JsonValue& object, const std::string& name) {
  const JsonValue* found = object.find(name);
  if (found == nullptr) throw hicar7::common::RangeError("向量缺少字段: " + name);
  return *found;
}

std::string vstring(const JsonValue& object, const std::string& name) {
  const JsonValue& value = member(object, name);
  if (!value.is_string()) throw hicar7::common::RangeError("向量字段不是字符串: " + name);
  return value.text();
}

std::vector<std::string> vstrings(const JsonValue& array) {
  std::vector<std::string> out;
  for (const JsonValue& item : array.items()) out.push_back(item.text());
  return out;
}

std::vector<int> vints(const JsonValue& array) {
  std::vector<int> out;
  for (const JsonValue& item : array.items()) out.push_back(std::stoi(item.text()));
  return out;
}

const JsonValue& scenario(const std::string& name) { return member(vectors(), name); }

const char* kCarId =
    "00112233445566778899AABBCCDDEEFF00112233445566778899AABBCCDDEEFF";
const char* kPhoneId =
    "FFEEDDCCBBAA99887766554433221100FFEEDDCCBBAA99887766554433221100";
const char* kPin = "024680";

hicar7::common::AuthServiceIdentity service_identity() {
  const JsonValue& service = member(vectors(), "service");
  return hicar7::common::AuthServiceIdentity::make(vstring(service, "packageName"),
                                                   vstring(service, "serviceType"));
}

AccessoryAuthConfig car_config(std::optional<std::string> pin) {
  return AccessoryAuthConfig::make(service_identity(), kCarId, kPhoneId, std::move(pin));
}

// 会话记录（messages）是双向流水：按 from 过滤出手机或车机发出的原始认证库消息。
std::vector<std::string> messages_from(const std::string& name, const std::string& from) {
  std::vector<std::string> out;
  for (const JsonValue& item : member(scenario(name), "messages").items()) {
    if (vstring(item, "from") == from) out.push_back(vstring(item, "message"));
  }
  return out;
}

std::vector<std::string> phone_messages(const std::string& name) {
  return messages_from(name, "phone");
}

// 车机发出的原始认证库消息（逐字节对照用）。
std::vector<std::string> car_messages(const std::string& name) {
  return messages_from(name, "car");
}

// 车机发出的**外层**消息（oper_type=3 包起来的那种）在 envelope.wrapped.<scenario> 里。
std::vector<std::string> wrapped_car_messages(const std::string& name) {
  return vstrings(member(member(member(vectors(), "envelope"), "wrapped"), name));
}

// ── 结果收集（与上游 results()/sent() 同构）

struct Run {
  std::vector<std::string> outputs;
  std::vector<int> results;
  std::vector<AccessoryAction> actions;
};

void collect(Run& run, const std::vector<AccessoryAction>& actions) {
  for (const AccessoryAction& action : actions) {
    run.actions.push_back(action);
    if (const auto* send = std::get_if<AccessorySend>(&action)) {
      run.outputs.push_back(send->message);
    } else if (const auto* progress = std::get_if<AccessoryProgress>(&action)) {
      run.results.push_back(progress->result);
    } else if (std::get_if<AccessorySucceeded>(&action)) {
      run.results.push_back(0);
    } else if (std::get_if<AccessoryFailed>(&action)) {
      run.results.push_back(1);
    }
  }
}

Run replay(KotlinAccessoryAuthenticator& auth, const std::vector<std::string>& inputs) {
  Run run;
  for (const std::string& input : inputs) collect(run, auth.on_message(input));
  return run;
}

// 首次配对的信任库快照（重启后的 STS 场景与 paired 探针共用；算一次就够）。
const hicar7::auth::TrustStoreSnapshot& paired_snapshot() {
  static const hicar7::auth::TrustStoreSnapshot snapshot = [] {
    InMemoryTrustStore store;
    SequenceRandom random(vstring(scenario("pair"), "carSeed"));
    KotlinAccessoryAuthenticator auth(car_config(std::string(kPin)), store, random);
    replay(auth, phone_messages("pair"));
    return store.snapshot();
  }();
  return snapshot;
}

std::vector<std::string> sent_texts(const std::vector<HiCarAuthAction>& actions) {
  std::vector<std::string> out;
  for (const HiCarAuthAction& action : actions) {
    if (const auto* send = std::get_if<HiCarAuthSend>(&action)) {
      out.push_back(std::string(send->bytes.begin(), send->bytes.end()));
    }
  }
  return out;
}

std::string phone_envelope(int oper_type, const std::string& data,
                           const std::string& version = "P_0@00000000000000") {
  const std::string quoted_version =
      hicar7::auth::hichain::CompactJson::quote(version);
  const std::string quoted_data = hicar7::auth::hichain::CompactJson::quote(data);
  return "{\"version\":" + quoted_version + ",\"oper_type\":" + std::to_string(oper_type) +
         ",\"data\":" + quoted_data + "}";
}

std::string phone_handshake(bool has_pin, bool usb = true, const std::string& device_id = kPhoneId,
                            const std::string& extra = "") {
  const std::string body = "{\"deviceId\":\"" + device_id + "\",\"has_pin\":" +
                           (has_pin ? "true" : "false") + ",\"usb_connection\":" +
                           (usb ? "true" : "false") + ",\"next\":\"1\"" + extra + "}";
  return phone_envelope(1, body);
}

std::vector<std::pair<std::string, std::string>> car_info() {  std::vector<std::pair<std::string, std::string>> out;
  for (const auto& kv : member(member(vectors(), "envelope"), "carInfo").members()) {
    out.emplace_back(kv.first, kv.second.text());
  }
  return out;
}

} // namespace

namespace {

// 打印两条文本列表的第一个差异（比 CHECK_EQ 的表达式名有用得多）。
void check_texts(const std::vector<std::string>& got, const std::vector<std::string>& expected,
                 const char* what) {
  ++::check::checks();
  if (got == expected) return;
  ++::check::failures();
  std::fprintf(stderr, "FAIL %s: %zu vs %zu 条\n", what, got.size(), expected.size());
  const std::size_t n = std::min(got.size(), expected.size());
  for (std::size_t i = 0; i < n; ++i) {
    if (got[i] != expected[i]) {
      std::fprintf(stderr, "  [%zu] got      %s\n  [%zu] expected %s\n", i, got[i].c_str(), i,
                   expected[i].c_str());
      return;
    }
  }
  if (got.size() != expected.size()) {
    const std::vector<std::string>& longer = got.size() > expected.size() ? got : expected;
    std::fprintf(stderr, "  extra [%zu]: %s\n", n, longer[n].c_str());
  }
}

void check_ints(const std::vector<int>& got, const std::vector<int>& expected, const char* what) {
  ++::check::checks();
  if (got == expected) return;
  ++::check::failures();
  std::fprintf(stderr, "FAIL %s: got", what);
  for (int v : got) std::fprintf(stderr, " %d", v);
  std::fprintf(stderr, " expected");
  for (int v : expected) std::fprintf(stderr, " %d", v);
  std::fprintf(stderr, "\n");
}

} // namespace

// ════════════════════════════════════════════════════ 信任库

HICAR7_TEST(trust_store_codec_round_trip_and_header) {
  const ServiceId service = ServiceId::of(service_identity());
  const ServiceId other = ServiceId::from_bytes(Bytes(32, 1));
  Bytes seed_a(32);
  for (int i = 0; i < 32; ++i) seed_a[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i);
  const std::vector<hicar7::auth::LocalIdentity> identities = {
      hicar7::auth::LocalIdentity(service, Bytes(kCarId, kCarId + 64), seed_a),
      hicar7::auth::LocalIdentity(other, Bytes{'A'}, Bytes(32, 9)),
  };
  const std::vector<hicar7::auth::TrustedPeer> peers = {
      hicar7::auth::TrustedPeer(service, Bytes(kPhoneId, kPhoneId + 64), Bytes(32, 3)),
      hicar7::auth::TrustedPeer(other, Bytes{'B'}, Bytes(32, 4),
                                hicar7::auth::TrustedPeer::USER_TYPE_ACCESSORY,
                                hicar7::auth::TrustedPeer::PAIR_TYPE_AUTH),
  };
  const hicar7::auth::TrustStoreSnapshot snapshot(identities, peers);
  const Bytes encoded = TrustStoreCodec::encode(snapshot);
  CHECK_EQ(to_hex(Bytes(encoded.begin(), encoded.begin() + 8)), std::string("4f48545300010002"));
  const hicar7::auth::TrustStoreSnapshot decoded = TrustStoreCodec::decode(encoded);
  CHECK_EQ(decoded.identities().size(), std::size_t{2});
  CHECK_EQ(decoded.peers().size(), std::size_t{2});
  CHECK_EQ(to_hex(decoded.identities()[0].private_key()), to_hex(seed_a));
  CHECK_EQ(decoded.identities()[0].service_id().bytes() == service.bytes(), true);
  CHECK_EQ(decoded.peers()[1].user_type(), hicar7::auth::TrustedPeer::USER_TYPE_ACCESSORY);
  CHECK_EQ(decoded.peers()[1].pair_type(), hicar7::auth::TrustedPeer::PAIR_TYPE_AUTH);
  CHECK_EQ(to_hex(TrustStoreCodec::encode(decoded)), to_hex(encoded));
  CHECK_EQ(to_hex(TrustStoreCodec::encode(hicar7::auth::TrustStoreSnapshot::empty())),
           std::string("4f485453000100000000"));
}

HICAR7_TEST(trust_store_codec_rejects_damaged_data) {
  InMemoryTrustStore store(paired_snapshot());
  const Bytes good = TrustStoreCodec::encode(store.snapshot());
  const std::size_t public_key_offset = 8 + 32 + 1 + 64 + 32;

  Bytes bad_magic = good;
  bad_magic[0] = 'X';
  CHECK_THROWS(hicar7::common::MalformedMessage, TrustStoreCodec::decode(bad_magic));

  Bytes bad_version = good;
  bad_version[5] = 2;
  CHECK_THROWS(hicar7::common::MalformedMessage, TrustStoreCodec::decode(bad_version));

  Bytes truncated(good.begin(), good.end() - 1);
  CHECK_THROWS(hicar7::common::MalformedMessage, TrustStoreCodec::decode(truncated));

  Bytes extra = good;
  extra.push_back(0);
  CHECK_THROWS(hicar7::common::MalformedMessage, TrustStoreCodec::decode(extra));

  Bytes bad_key = good;
  bad_key[public_key_offset] = static_cast<std::uint8_t>(bad_key[public_key_offset] ^ 1);
  CHECK_THROWS(hicar7::common::MalformedMessage, TrustStoreCodec::decode(bad_key));

  Bytes zero_length = good;
  zero_length[8 + 32] = 0;
  CHECK_THROWS(hicar7::common::MalformedMessage, TrustStoreCodec::decode(zero_length));

  const Bytes empty;
  CHECK_THROWS(hicar7::common::MalformedMessage, TrustStoreCodec::decode(empty));
}

// ════════════════════════════════════════════════════ 消息层

HICAR7_TEST(hichain_version_parse_and_compatibility) {
  using hicar7::auth::KeyAgreementVersion;
  const KeyAgreementVersion current = KeyAgreementVersion::current();
  CHECK_EQ(current.to_string(), std::string("1.0.0"));
  CHECK_EQ(KeyAgreementVersion::parse("1.0.0").to_string(), std::string("1.0.0"));
  CHECK_EQ(KeyAgreementVersion::parse("").to_string(), std::string("0.0.0"));
  CHECK_EQ(KeyAgreementVersion::parse("1").to_string(), std::string("1.0.0"));
  CHECK_EQ(KeyAgreementVersion::parse("1..2").to_string(), std::string("1.2.0"));
  CHECK_EQ(KeyAgreementVersion::parse(" 2. 3. 4 ").to_string(), std::string("2.3.4"));
  // 无数字的段算 0
  CHECK_EQ(KeyAgreementVersion::parse("x.y.z").to_string(), std::string("0.0.0"));
  CHECK_EQ(KeyAgreementVersion::parse("1.2.3.4").to_string(), std::string("1.2.3"));
  // 负数按 2^64-value 取低 32 位（原库语义）
  CHECK_EQ(KeyAgreementVersion::parse("-1.0.0").first, static_cast<std::uint32_t>(0xFFFFFFFFu));
  // 兼容性：对端当前不低于本端、且最低不高于本端
  CHECK_TRUE(KeyAgreementVersion::is_peer_supported(KeyAgreementVersion::parse("1.0.0"),
                                                    KeyAgreementVersion::parse("1.0.0")));
  CHECK_TRUE(!KeyAgreementVersion::is_peer_supported(KeyAgreementVersion::parse("0.9.0"),
                                                     KeyAgreementVersion::parse("0.9.0")));
  CHECK_TRUE(!KeyAgreementVersion::is_peer_supported(KeyAgreementVersion::parse("1.0.0"),
                                                     KeyAgreementVersion::parse("2.0.0")));
}

HICAR7_TEST(hichain_build_matches_library_exact_text) {
  using hicar7::auth::HiChainBuild;
  using hicar7::auth::HiChainCode;
  CHECK_EQ(HiChainBuild::inform(static_cast<int>(HcError::BUILD_OBJECT_FAILED)),
           std::string("{\"message\":32896, \"payload\":{\"errorCode\":9}}"));
  CHECK_EQ(HiChainBuild::pake_server_confirm(Bytes{0xAB, 0xCD}),
           std::string("{\"message\":32770,\"payload\":{\"kcfData\":\"ABCD\"}}"));
  CHECK_EQ(HiChainBuild::exchange_auth_info(Bytes{0x01}, Bytes{0x02}),
           std::string("{\"authId\":\"01\", \"authPk\":\"02\"}"));
  CHECK_EQ(HiChainBuild::auth_ack_response(Bytes{0x00}),
           std::string("{\"authForm\":0,\"message\":32786,\"payload\":{\"authReturn\":\"00\"}}"));
  CHECK_EQ(HiChainCode::INFORM_MESSAGE, 0x8080);
}

HICAR7_TEST(json_compact_matches_python_dumps_style) {
  using hicar7::auth::hichain::CompactJson;
  CHECK_EQ(CompactJson::quote("a\"b\\c"), std::string("\"a\\\"b\\\\c\""));
  CHECK_EQ(CompactJson::quote(std::string("x\ny\tz\r\b\f")), std::string("\"x\\ny\\tz\\r\\b\\f\""));
  CHECK_EQ(CompactJson::quote(std::string("\x01")), std::string("\"\\u0001\""));
  CHECK_EQ(CompactJson::quote("测试"), std::string("\"测试\""));
  std::vector<std::pair<std::string, std::string>> map = {{"A", "1"}, {"B", "二"}};
  CHECK_EQ(CompactJson::write_string_map(map), std::string("{\"A\":\"1\",\"B\":\"二\"}"));
}

// ════════════════════════════════════════════════════ 车机侧：与参考向量逐字节对照

HICAR7_TEST(auth_pairing_matches_reference_vectors) {
  InMemoryTrustStore store;
  SequenceRandom random(vstring(scenario("pair"), "carSeed"));
  KotlinAccessoryAuthenticator auth(car_config(std::string(kPin)), store, random);
  CHECK_EQ(auth.peer_trusted(), false);

  const Run run = replay(auth, phone_messages("pair"));
  check_texts(run.outputs, car_messages("pair"), "pair outputs");
  check_ints(run.results, vints(member(scenario("pair"), "carResults")), "pair results");
  CHECK_TRUE(auth.is_finished());
  const auto* success = std::get_if<AccessorySucceeded>(&run.actions.back());
  CHECK_TRUE(success != nullptr);
  if (success != nullptr) {
    CHECK_EQ(to_hex(success->session_key), vstring(scenario("pair"), "sessionKey"));
  }
  // 长期身份 32 + salt 16 + 挑战 16 + 私有指数 32 + nonce 12 = 108
  CHECK_EQ(random.drawn(), std::size_t{108});

  const hicar7::auth::TrustStoreSnapshot snapshot = store.snapshot();
  CHECK_EQ(snapshot.identities().size(), std::size_t{1});
  CHECK_EQ(snapshot.peers().size(), std::size_t{1});
  CHECK_EQ(std::string(snapshot.peers()[0].auth_id().begin(), snapshot.peers()[0].auth_id().end()),
           std::string(kPhoneId));
}

HICAR7_TEST(auth_sts_reconnect_matches_reference_vectors) {
  // 模拟进程重启：信任库编码再解码
  InMemoryTrustStore paired(paired_snapshot());
  InMemoryTrustStore restored(TrustStoreCodec::decode(TrustStoreCodec::encode(paired.snapshot())));
  SequenceRandom random(vstring(scenario("sts"), "carSeed"));
  KotlinAccessoryAuthenticator auth(car_config(std::nullopt), restored, random);
  CHECK_EQ(auth.peer_trusted(), true);

  const Run run = replay(auth, phone_messages("sts"));
  check_texts(run.outputs, car_messages("sts"), "sts outputs");
  check_ints(run.results, vints(member(scenario("sts"), "carResults")), "sts results");
  const auto* success = std::get_if<AccessorySucceeded>(&run.actions.back());
  CHECK_TRUE(success != nullptr);
  if (success != nullptr) {
    CHECK_EQ(to_hex(success->session_key), vstring(scenario("sts"), "sessionKey"));
  }
  CHECK_TRUE(auth.is_finished());
}

HICAR7_TEST(auth_wrong_pin_fails_like_reference_vectors) {
  InMemoryTrustStore store;
  SequenceRandom random(vstring(scenario("wrongPin"), "carSeed"));
  KotlinAccessoryAuthenticator auth(car_config(std::string(kPin)), store, random);
  const Run run = replay(auth, phone_messages("wrongPin"));
  check_texts(run.outputs, car_messages("wrongPin"), "wrongPin outputs");
  check_ints(run.results, vints(member(scenario("wrongPin"), "carResults")), "wrongPin results");
  const auto* failed = std::get_if<AccessoryFailed>(&run.actions.back());
  CHECK_TRUE(failed != nullptr);
  if (failed != nullptr) {
    CHECK_EQ(failed->failure.kind, AuthFailureKind::LOCAL);
    CHECK_EQ(static_cast<int>(failed->failure.local_error), static_cast<int>(HcError::VERIFY_PROOF_FAILED));
  }
  CHECK_TRUE(auth.is_finished());
  // 配对失败不改动存储
  CHECK_EQ(store.snapshot().peers().size(), std::size_t{0});
}

HICAR7_TEST(auth_probes_match_reference_vectors) {
  const JsonValue& probes = member(vectors(), "probes");
  int index = 0;
  int checked = 0;
  for (const JsonValue& probe : probes.items()) {
    ++index;
    const std::string name = vstring(probe, "name");
    const std::string seed = vstring(probe, "carSeed");
    const JsonValue& pin_value = member(probe, "carPin");
    std::optional<std::string> pin;
    if (pin_value.is_string()) pin = pin_value.text();
    const std::string store_kind = vstring(probe, "store");

    InMemoryTrustStore fresh;
    InMemoryTrustStore paired_holder(paired_snapshot());
    InMemoryTrustStore& store = (store_kind == "fresh") ? fresh : paired_holder;

    SequenceRandom random(seed);
    KotlinAccessoryAuthenticator auth(car_config(pin), store, random);

    Run run;
    int input_errors = 0;
    for (const std::string& input : vstrings(member(probe, "inputs"))) {
      try {
        collect(run, auth.on_message(input));
      } catch (const hicar7::common::MalformedMessage&) {
        ++input_errors;
        break;
      }
    }
    const std::vector<std::string> expected_outputs = vstrings(member(probe, "outputs"));
    const std::vector<int> expected_results = vints(member(probe, "results"));
    if (run.outputs != expected_outputs) {
      ++::check::failures();
      std::fprintf(stderr, "FAIL probe %d (%s): outputs differ（%zu vs %zu 条）\n", index, name.c_str(),
                   run.outputs.size(), expected_outputs.size());
      for (std::size_t i = 0; i < run.outputs.size() && i < expected_outputs.size(); ++i) {
        if (run.outputs[i] != expected_outputs[i]) {
          std::fprintf(stderr, "  [%zu] got      %s\n  [%zu] expected %s\n", i,
                       run.outputs[i].c_str(), i, expected_outputs[i].c_str());
        }
      }
    }
    ++::check::checks();
    if (run.results != expected_results) {
      ++::check::failures();
      std::fprintf(stderr, "FAIL probe %d (%s): results differ\n", index, name.c_str());
    }
    ++::check::checks();

    // errors：input（抛 MalformedMessage）或 peer_inform（对端错误通知）。code 在 JSON 里是数字。
    for (const JsonValue& error : member(probe, "errors").items()) {
      const std::string source = vstring(error, "source");
      const JsonValue& code_value = member(error, "code");
      const int code = std::stoi(code_value.text());
      ++::check::checks();
      if (source == "input") {
        if (input_errors != 1) {
          ++::check::failures();
          std::fprintf(stderr, "FAIL probe %d (%s): expected 1 input error\n", index, name.c_str());
        }
      } else if (source == "peer_inform") {
        const auto* failed = run.actions.empty() ? nullptr : std::get_if<AccessoryFailed>(&run.actions.back());
        if (failed == nullptr || failed->failure.kind != AuthFailureKind::PEER ||
            failed->failure.peer_error_code != code) {
          ++::check::failures();
          std::fprintf(stderr, "FAIL probe %d (%s): expected peer inform %d\n", index, name.c_str(), code);
        }
      }
    }
    ++checked;
  }
  CHECK_EQ(checked, 38);
}

// ════════════════════════════════════════════════════ 外层会话

HICAR7_TEST(session_framing_and_handshake_envelope) {
  const JsonValue& envelope = member(vectors(), "envelope");
  InMemoryTrustStore store;
  SequenceRandom random(vstring(scenario("pair"), "carSeed"));
  HiCarAuthConfig config =
      HiCarAuthConfig::make(service_identity(), kCarId, vstring(envelope, "version"), std::string(kPin));
  const std::vector<std::pair<std::string, std::string>> info = car_info();
  HiCarAuthSession session(std::move(config),
                           KotlinAccessoryAuthenticator::factory(store, random), random,
                           [info](const hicar7::auth::PhoneHandshake&) { return info; });

  const std::string handshake = phone_handshake(true, true, kPhoneId,
                                                ",\"deviceParams\":{\"supportDesktops\":[1,2,3]}");
  const std::vector<std::uint8_t> bytes(handshake.begin(), handshake.end());
  const std::vector<HiCarAuthAction> actions = session.feed(bytes.data(), 0, bytes.size());

  const std::vector<std::string> sent = sent_texts(actions);
  CHECK_EQ(sent.size(), std::size_t{1});
  if (!sent.empty()) CHECK_EQ(sent[0], vstring(envelope, "handshakeWithPin"));
  const auto* answered = std::get_if<HiCarAuthHandshakeAnswered>(&actions.back());
  CHECK_TRUE(answered != nullptr);
  if (answered != nullptr) {
    CHECK_EQ(static_cast<int>(answered->mode), static_cast<int>(AuthMode::PIN_PAIRING));
    CHECK_EQ(answered->pin_code.value_or(""), std::string(kPin));
    CHECK_EQ(std::string(answered->peer_auth_id.begin(), answered->peer_auth_id.end()),
             std::string(kPhoneId));
  }
  // 握手应答里必须有连接码（有线），且与配置一致
  CHECK_TRUE(sent[0].find("\"pin_code\":\"" + std::string(kPin) + "\"") != std::string::npos);

  // 之后逐条喂认证库消息（oper_type=3），车机回包与向量一致
  std::vector<std::string> replies;
  for (const std::string& message : phone_messages("pair")) {
    const std::string wrapped = phone_envelope(3, message);
    const std::vector<std::uint8_t> chunk(wrapped.begin(), wrapped.end());
    for (const std::string& text : sent_texts(session.feed(chunk.data(), 0, chunk.size()))) {
      replies.push_back(text);
    }
  }
  CHECK_EQ(replies, wrapped_car_messages("pair"));
  CHECK_TRUE(session.is_finished());
}

HICAR7_TEST(session_framing_splits_and_rejects) {
  // 一次喂半条、再喂剩下的：只在凑齐时产出
  InMemoryTrustStore store;
  SequenceRandom random(vstring(scenario("pair"), "carSeed"));
  HiCarAuthConfig config =
      HiCarAuthConfig::make(service_identity(), kCarId, vstring(member(vectors(), "envelope"), "version"),
                            std::string(kPin));
  const std::vector<std::pair<std::string, std::string>> info = car_info();
  HiCarAuthSession session(std::move(config),
                           KotlinAccessoryAuthenticator::factory(store, random), random,
                           [info](const hicar7::auth::PhoneHandshake&) { return info; });
  const std::string handshake = phone_handshake(true, false, kPhoneId);
  const std::vector<std::uint8_t> bytes(handshake.begin(), handshake.end());
  const std::size_t half = bytes.size() / 2;
  CHECK_EQ(session.feed(bytes.data(), 0, half).size(), std::size_t{0});
  // usb_connection 与配置不符（配置是有线）：应答前就按 UnsupportedConnection 失败
  const std::vector<HiCarAuthAction> rest = session.feed(bytes.data(), half, bytes.size() - half);
  CHECK_TRUE(std::get_if<HiCarAuthFailed>(&rest.back()) != nullptr);
  CHECK_TRUE(session.is_finished());

  // 不是 JSON 对象开头：抛（并且会话结束）
  InMemoryTrustStore store2;
  SequenceRandom random2("seed-2");
  HiCarAuthConfig config2 =
      HiCarAuthConfig::make(service_identity(), kCarId, "v", std::string(kPin), false);
  HiCarAuthSession session2(std::move(config2),
                            KotlinAccessoryAuthenticator::factory(store2, random2), random2,
                            [](const hicar7::auth::PhoneHandshake&) {
                              return std::vector<std::pair<std::string, std::string>>{};
                            });
  const std::string not_object = "hello";
  const std::vector<std::uint8_t> bad(not_object.begin(), not_object.end());
  CHECK_THROWS(hicar7::common::MalformedMessage, session2.feed(bad.data(), 0, bad.size()));
  CHECK_TRUE(session2.is_finished());
  CHECK_TRUE(session2.on_connection_closed().empty());
}

HICAR7_TEST(session_handshake_error_paths) {
  // 免码回连但没有信任记录：NotTrusted
  {
    InMemoryTrustStore store;
    SequenceRandom random("seed-a");
    HiCarAuthConfig config = HiCarAuthConfig::make(service_identity(), kCarId, "v", std::string(kPin));
    const std::vector<std::pair<std::string, std::string>> info = car_info();
    HiCarAuthSession session(std::move(config),
                             KotlinAccessoryAuthenticator::factory(store, random), random,
                             [info](const hicar7::auth::PhoneHandshake&) { return info; });
    const std::string handshake = phone_handshake(false);
    const std::vector<std::uint8_t> bytes(handshake.begin(), handshake.end());
    const std::vector<HiCarAuthAction> actions = session.feed(bytes.data(), 0, bytes.size());
    CHECK_EQ(sent_texts(actions).size(), std::size_t{0});
    const auto* failed = std::get_if<HiCarAuthFailed>(&actions.back());
    CHECK_TRUE(failed != nullptr);
    if (failed != nullptr) CHECK_EQ(failed->failure.kind, AuthFailureKind::NOT_TRUSTED);
  }
  // 认证数据早于设备握手：抛
  {
    InMemoryTrustStore store;
    SequenceRandom random("seed-b");
    HiCarAuthConfig config = HiCarAuthConfig::make(service_identity(), kCarId, "v", std::string(kPin));
    HiCarAuthSession session(std::move(config),
                             KotlinAccessoryAuthenticator::factory(store, random), random,
                             [](const hicar7::auth::PhoneHandshake&) {
                               return std::vector<std::pair<std::string, std::string>>{};
                             });
    const std::string wrapped = phone_envelope(3, "{\"message\":1}");
    const std::vector<std::uint8_t> bytes(wrapped.begin(), wrapped.end());
    CHECK_THROWS(hicar7::common::MalformedMessage, session.feed(bytes.data(), 0, bytes.size()));
  }
  // 没有 oper_type / 不支持的 oper_type
  {
    InMemoryTrustStore store;
    SequenceRandom random("seed-c");
    HiCarAuthConfig config = HiCarAuthConfig::make(service_identity(), kCarId, "v", std::string(kPin));
    HiCarAuthSession session(std::move(config),
                             KotlinAccessoryAuthenticator::factory(store, random), random,
                             [](const hicar7::auth::PhoneHandshake&) {
                               return std::vector<std::pair<std::string, std::string>>{};
                             });
    const std::string no_oper = "{\"version\":\"v\"}";
    CHECK_THROWS(hicar7::common::MalformedMessage, session.on_json_message(no_oper));
    CHECK_THROWS(hicar7::common::MalformedMessage, session.on_json_message("{\"oper_type\":1}"));
    CHECK_THROWS(hicar7::common::MalformedMessage, session.on_json_message("{\"oper_type\":9,\"data\":\"x\"}"));
  }
}

HICAR7_TEST(session_config_and_pin_validation) {
  CHECK_TRUE(PinCodes::is_valid("024680"));
  CHECK_TRUE(!PinCodes::is_valid("24680"));
  CHECK_TRUE(!PinCodes::is_valid("02468a"));
  CHECK_THROWS(hicar7::common::RangeError,
               HiCarAuthConfig::make(service_identity(), kCarId, "v", std::string("12345")));
  CHECK_THROWS(hicar7::common::RangeError,
               HiCarAuthConfig::make(service_identity(), kCarId, "v", std::string("12345a")));
  CHECK_THROWS(hicar7::common::RangeError,
               HiCarAuthConfig::make(service_identity(), kCarId, "", std::nullopt));
  // 无线时不给连接码：拒绝
  CHECK_THROWS(hicar7::common::RangeError,
               HiCarAuthConfig::make(service_identity(), kCarId, "v", std::nullopt, false));
  // 身份必须是可打印 ASCII
  CHECK_THROWS(hicar7::common::RangeError,
               AccessoryAuthConfig::make(service_identity(), "中文", kPhoneId, std::nullopt));
  SequenceRandom random("pin-seed");
  const std::string pin = PinCodes::random(random);
  CHECK_EQ(pin.size(), std::size_t{6});
  CHECK_TRUE(PinCodes::is_valid(pin));
}

HICAR7_TEST(modp_timing_note) {
  // 记录实测耗时（性能不是本切片的验收项，但 M2 的握手时延要看这个数）。
  using hicar7::auth::Modp;
  const Bytes base(48, 0x37);
  const Bytes short_exp(32, 0x11);
  Bytes long_exp(384, 0x22);
  const auto time_it = [&](const Bytes& exp, const char* what) -> double {
    const auto start = std::chrono::steady_clock::now();
    const Bytes out = Modp::mod_pow(base, exp);
    const auto stop = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(stop - start).count();
    std::printf("modPow(%s 指数) = %.1f ms（输出 %zu 字节）\n", what, ms, out.size());
    return ms;
  };
  const double short_ms = time_it(short_exp, "32 字节");
  const double long_ms = time_it(long_exp, "384 字节");
  ++::check::checks();
  if (short_ms <= 0.0 || long_ms <= 0.0) {
    ++::check::failures();
    std::fprintf(stderr, "FAIL modPow 未产生耗时（说明没真跑）\n");
  }
  std::printf("配对里的 3 次 modPow（32 字节指数）约 %.0f ms；STS 里 2 次 X25519 可忽略\n", short_ms * 3);
  (void)long_ms;
}

HICAR7_TEST(failure_and_action_text_never_leaks_secrets) {
  const AuthFailure failed = AuthFailure::local(HcError::VERIFY_PROOF_FAILED);
  CHECK_EQ(failed.to_string(), std::string("Local(VERIFY_PROOF_FAILED=17)"));
  CHECK_EQ(AuthFailure::peer(17).to_string(), std::string("Peer(17)"));
  CHECK_EQ(AuthFailure::not_trusted().to_string(), std::string("NotTrusted"));
  CHECK_EQ(AuthFailure::unsupported_connection().to_string(), std::string("UnsupportedConnection"));
  CHECK_EQ(AuthFailure::connection_closed(true).to_string(),
           std::string("ConnectionClosed(incompleteMessage=true)"));
  CHECK_EQ(hc_error_name(HcError::SAVE_LTPK_FAILED), std::string("SAVE_LTPK_FAILED"));

  // 动作文案里不含连接码
  const std::string pin(kPin);
  AccessorySend send;
  send.message = "{\"a\":1}";
  const std::string text = hicar7::auth::to_string(AccessoryAction{send});
  CHECK_TRUE(text.find(pin) == std::string::npos);
  CHECK_EQ(text, std::string("Send(7 字符)"));
}
