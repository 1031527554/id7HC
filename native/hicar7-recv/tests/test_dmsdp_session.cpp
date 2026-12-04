// SPDX-License-Identifier: GPL-3.0-only
// dmsdp 会话状态机（最小切片）的测试：镜像上游
//   core/dmsdp/src/test/.../ControlSessionTest.kt 与 KeepAliveTest.kt 中**不依赖设备消息分派/音频/文件分享**的用例，
// 以及与另一份实现逐字节对照的交叉向量（tests/dmsdp_cross_vectors.h，由脚本从上游 CrossVectors.kt 生成）。
//
// 未镜像的用例（需要 DeviceMessageHandler / 音频 / 文件分享，本切片没做）在 docs/dmsdp.md 里逐条列出。
#include "dmsdp/dmsdp_config.h"
#include "dmsdp/dmsdp_output.h"
#include "dmsdp/dmsdp_session.h"

#include "check.h"
#include "common/aes_ctr.h"
#include "common/bytes.h"
#include "common/error.h"
#include "common/identity.h"

#include "dmsdp_cross_vectors.h"

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

using hicar7::common::AesCtr;
using hicar7::common::Bytes;
using hicar7::common::MalformedMessage;
using hicar7::common::RangeError;
using hicar7::common::RandomSource;
using hicar7::common::StateError;
using hicar7::common::from_hex;
using hicar7::common::to_hex;
using namespace hicar7::dmsdp;

namespace {

// ── 测试用合成值（与上游 TestSupport.kt 的 Synthetic 一致；全是假值）
constexpr const char* kSelfId =
    "0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF";
constexpr const char* kMac = "0A:1B:2C:3D:4E:5F";
constexpr const char* kLocalIp = "192.0.2.10";
constexpr const char* kPhoneIp = "192.0.2.20";

// 上游 TestSupport.kt:96-98
constexpr const char* kCryptoSelect =
    "SET_PARAMETER * DMSDP/1.0\r\nCSeq: 1\r\nCryptoVer: 1\r\nCryptoSwitch: 222\r\nCryptoAlg: aes128-ctr\r\n";

Bytes hex(const std::string& text) { return from_hex(text); }

Bytes text_bytes(const std::string& text) {
  return Bytes(text.begin(), text.end());
}

// Bytes → std::string（仅用于测试里比对文本载荷）
std::string to_text(const Bytes& bytes) {
  return std::string(bytes.begin(), bytes.end());
}

// 拼接（Bytes 没有 operator+，这是本项目已记录的坑）
Bytes cat(const Bytes& first, const Bytes& second) {
  Bytes out = first;
  out.insert(out.end(), second.begin(), second.end());
  return out;
}

Bytes synthetic_key() {
  Bytes key(16);
  for (int i = 0; i < 16; ++i) key[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i);
  return key;
}

hicar7::common::HostIdentity synthetic_host() {
  // 与上游 Synthetic.host 同名（含非 ASCII，用来看严格 UTF-8 与长度处理）
  return hicar7::common::HostIdentity::make("ABCDEF", "01", "OpenHC", "测试车机 Ünï");
}

DmsdpConfig synthetic_config(bool advertise_udp = true, int retry = 160, int platform = 0) {
  return DmsdpConfig(synthetic_host(), kSelfId, kMac, kLocalIp, kPhoneIp, advertise_udp, retry,
                     platform);
}

// 上游 TestSupport.kt:11-19：第 i 个字节 = (index + k) * 37 + 11
class SequenceRandom : public RandomSource {
public:
  void next_bytes(std::uint8_t* out, std::size_t count) override {
    for (std::size_t k = 0; k < count; ++k) {
      out[k] = static_cast<std::uint8_t>(((index_ + k) * 37 + 11) & 0xFF);
    }
    index_ += count;
  }
  std::size_t index() const { return index_; }

private:
  std::size_t index_ = 0;
};

// 上游 TestSupport.kt:57-94：模拟手机，用自己的 IV 加密，不消耗会话的随机序列。
class Phone {
public:
  // IV(16) ‖ AES-CTR 密文（对应上游 TestSupport.kt:66-71）
  Bytes encrypt(const Bytes& plain, const Bytes& iv) {
    Bytes out(AesCtr::IV_BYTES + plain.size());
    for (std::size_t i = 0; i < AesCtr::IV_BYTES; ++i) out[i] = iv[i];
    cipher_.transform(iv.data(), iv.size(), 0, plain.data(), plain.size(), 0, plain.size(),
                      out.data(), out.size(), AesCtr::IV_BYTES);
    return out;
  }

  Bytes encrypted_frame(const Bytes& plain) {
    const Bytes iv = next_iv();
    return ControlFrames::encode(ControlFrames::FLAG_ENCRYPTED, encrypt(plain, iv));
  }

  Bytes encrypted_text(const std::string& text) { return encrypted_frame(text_bytes(text)); }

  Bytes plain_frame(const std::string& text) {
    return ControlFrames::encode(ControlFrames::FLAG_PLAIN, text_bytes(text));
  }

  Bytes encrypted_record(std::uint32_t module, std::int32_t type, const Bytes& data) {
    return encrypted_frame(DeviceRecords::encode(module, type, data));
  }

  Bytes datagram(const Bytes& plain) {
    const Bytes iv = next_iv();
    return ControlFrames::encode(ControlFrames::FLAG_ENCRYPTED, encrypt(plain, iv));
  }

  // 解开车机发来的一个控制帧，返回明文载荷（上游 TestSupport.kt:88-93）。
  Bytes open_control_frame(const Bytes& frame) {
    const std::size_t length = (static_cast<std::size_t>(frame[1]) << 8) | frame[2];
    if (frame.size() != length + 3) throw std::runtime_error("控制帧长度字段不符");
    Bytes payload(frame.begin() + 3, frame.end());
    if (frame[0] == ControlFrames::FLAG_ENCRYPTED) return cipher_.open(payload);
    return payload;
  }

  // 解开一个 UDP 保活数据报的密文部分（跳过 3 字节外壳）。
  Bytes open_datagram(const Bytes& datagram) {
    return cipher_.open(Bytes(datagram.begin() + 3, datagram.end()));
  }

private:
  // 每次调用给一个新的 IV：0xC0 + 计数 + 偏移（与上游同构，值本身不影响断言）。
  Bytes next_iv() {
    iv_counter_ += 1;
    Bytes iv(16);
    for (int i = 0; i < 16; ++i) {
      iv[static_cast<std::size_t>(i)] =
          static_cast<std::uint8_t>(0xC0 + iv_counter_ + i);
    }
    return iv;
  }

  AesCtr cipher_{synthetic_key()};
  int iv_counter_ = 0;
};

// 走完业务 20 协商、OPTIONS 与加密选择的会话（对应上游 encryptedSession 辅助）。
struct Harness {
  SequenceRandom random;
  Phone phone;
  DmsdpSession session;

  explicit Harness(std::int64_t now_millis, const std::string& select = "",
                   DmsdpConfig config = synthetic_config())
      : session(std::move(config), synthetic_key(), random) {
    session.feed(DmsdpChannel::SESSION, hex(dmsdp_cross::kSessionNegRequest), 0);
    session.control_listener_ready(40001);
    session.on_connected(DmsdpChannel::CONTROL, now_millis);
    const std::string message = std::string(kCryptoSelect) + select + "\r\n";
    session.feed(DmsdpChannel::CONTROL, phone.plain_frame(message), now_millis);
  }

  bool encrypted() const { return session.is_encrypted(); }
};

std::string select_udp(int port) {
  return "UdpKA: 1\r\nUdpKAport: " + std::to_string(port) + "\r\n";
}

std::vector<Bytes> sends(const DmsdpOutputs& outputs, DmsdpChannel channel) {
  std::vector<Bytes> out;
  for (const DmsdpOutput& output : outputs) {
    const SendAction* send = std::get_if<SendAction>(&output);
    if (send != nullptr && send->channel == channel) out.push_back(send->bytes);
  }
  return out;
}

std::vector<DmsdpOutput> events(const DmsdpOutputs& outputs) {
  std::vector<DmsdpOutput> out;
  for (const DmsdpOutput& output : outputs) {
    if (is_event(output)) out.push_back(output);
  }
  return out;
}

std::size_t action_count(const DmsdpOutputs& outputs) {
  std::size_t count = 0;
  for (const DmsdpOutput& output : outputs) {
    if (is_action(output)) count += 1;
  }
  return count;
}

// 期望 outputs 里正好有一个动作，返回它的线上字节。
Bytes only_send_bytes(const DmsdpOutputs& outputs, DmsdpChannel channel) {
  const std::vector<Bytes> all = sends(outputs, channel);
  if (all.size() != 1) throw std::runtime_error("期望只有一个 Send");
  return all.front();
}

} // namespace

// ───────────────────────────── 交叉向量（整段逐字节）

HICAR7_TEST(dmsdp_negotiation_and_options_match_cross_vectors) {
  SequenceRandom random;
  Phone phone;
  DmsdpSession session(synthetic_config(), synthetic_key(), random);

  const DmsdpOutputs negotiation =
      session.feed(DmsdpChannel::SESSION, hex(dmsdp_cross::kSessionNegRequest), 0);
  CHECK_EQ(negotiation.size(), std::size_t{1});
  CHECK_TRUE(std::holds_alternative<OpenControlListenerAction>(negotiation[0]));

  const DmsdpOutputs reply = session.control_listener_ready(40001);
  CHECK_EQ(to_hex(only_send_bytes(reply, DmsdpChannel::SESSION)),
           std::string(dmsdp_cross::kTcpSessionReply));

  const DmsdpOutputs options = session.on_connected(DmsdpChannel::CONTROL, 0);
  CHECK_EQ(to_hex(only_send_bytes(options, DmsdpChannel::CONTROL)),
           std::string(dmsdp_cross::kTcpOptions));
  // OPTIONS 是明文帧（0x00 开头），内容是 RTSP 风格文本
  const Bytes options_bytes = sends(options, DmsdpChannel::CONTROL).front();
  CHECK_EQ(options_bytes[0], static_cast<std::uint8_t>(ControlFrames::FLAG_PLAIN));
  CHECK_EQ(to_text(phone.open_control_frame(options_bytes)),
           std::string("OPTIONS * DMSDP/1.0\r\nCryptoVer: 1\r\nCryptoAbility: 222\r\n"
                       "CryptoAlg: aes128-ctr\r\nUdpKA: 1\r\nKaRetry: 160\r\nLowDelay: 1\r\n"
                       "CSeq: 1\r\n\r\n"));
}

HICAR7_TEST(dmsdp_crypto_switch_and_time_sync_match_cross_vectors) {
  SequenceRandom random;
  Phone phone;
  DmsdpSession session(synthetic_config(), synthetic_key(), random);
  session.feed(DmsdpChannel::SESSION, hex(dmsdp_cross::kSessionNegRequest), 0);
  session.control_listener_ready(40001);
  session.on_connected(DmsdpChannel::CONTROL, 0);

  const DmsdpOutputs select =
      session.feed(DmsdpChannel::CONTROL,
                   phone.plain_frame(std::string(kCryptoSelect) + "\r\n"), 1'000'000);
  CHECK_EQ(select.size(), std::size_t{2});
  CHECK_EQ(to_hex(only_send_bytes(select, DmsdpChannel::CONTROL)),
           std::string(dmsdp_cross::kTcpCrypto200));
  CHECK_TRUE(std::holds_alternative<EncryptionEnabledEvent>(select[1]));
  CHECK_EQ(std::get<EncryptionEnabledEvent>(select[1]).mode, KeepAliveMode::TCP);
  CHECK_TRUE(session.is_encrypted());
  const std::optional<std::int64_t> next = session.next_tick_at_millis();
  CHECK_TRUE(next.has_value());
  if (next.has_value()) CHECK_EQ(*next, 1'001'000);

  const DmsdpOutputs time = session.feed(
      DmsdpChannel::CONTROL,
      phone.encrypted_text("SET_PARAMETER * DMSDP/1.0\r\nCSeq: 007\r\nTimeServerPort: 40002\r\n"
                           "TimeUsHigh: 1\r\nTimeUsLow: 4294967295\r\n\r\n"),
      1'000'100);
  CHECK_EQ(to_hex(only_send_bytes(time, DmsdpChannel::CONTROL)),
           std::string(dmsdp_cross::kTcpTime200));
  const std::vector<DmsdpOutput> time_events = events(time);
  CHECK_EQ(time_events.size(), std::size_t{1});
  const TimeSyncRequestedEvent* sync = std::get_if<TimeSyncRequestedEvent>(&time_events[0]);
  CHECK_TRUE(sync != nullptr);
  if (sync != nullptr) {
    CHECK_EQ(sync->time_server_port, std::string("40002"));
    CHECK_EQ(sync->time_us_high, std::string("1"));
    CHECK_EQ(sync->time_us_low, std::string("4294967295"));
  }
}

HICAR7_TEST(dmsdp_tcp_keepalive_gets_match_cross_vectors) {
  SequenceRandom random;
  Phone phone;
  DmsdpSession session(synthetic_config(), synthetic_key(), random);
  session.feed(DmsdpChannel::SESSION, hex(dmsdp_cross::kSessionNegRequest), 0);
  session.control_listener_ready(40001);
  session.on_connected(DmsdpChannel::CONTROL, 0);
  session.feed(DmsdpChannel::CONTROL, phone.plain_frame(std::string(kCryptoSelect) + "\r\n"),
               1'000'000);
  session.feed(
      DmsdpChannel::CONTROL,
      phone.encrypted_text("SET_PARAMETER * DMSDP/1.0\r\nCSeq: 007\r\nTimeServerPort: 40002\r\n"
                           "TimeUsHigh: 1\r\nTimeUsLow: 4294967295\r\n\r\n"),
      1'000'100);
  // 上游的 GET_2/GET_3 向量是在"时间同步 200 + 三条设备应答"共消耗 64 字节随机数之后取的。
  // 本切片没有设备消息应答，改用三次 send_device_data（同样是每条 16 字节 IV）对齐随机序列。
  session.send_device_data(1, 17, text_bytes("{\"cmdId\":\"9\"}"));
  session.send_device_data(1, 17, text_bytes("{\"cmdId\":\"9\"}"));
  const DmsdpOutputs management =
      session.send_device_data(1, 17, text_bytes("{\"cmdId\":\"9\"}"));
  CHECK_EQ(random.index(), std::size_t{64});
  CHECK_EQ(to_hex(only_send_bytes(management, DmsdpChannel::CONTROL)),
           std::string(dmsdp_cross::kTcpManagement9));

  CHECK_TRUE(session.feed(DmsdpChannel::CONTROL, phone.encrypted_text(
                                                     "GET_PARAMETER * DMSDP/1.0\r\nCSeq: 3\r\n\r\n"),
                          1'000'400)
                 .empty());
  const DmsdpOutputs first = session.on_tick(1'001'000);
  CHECK_EQ(to_hex(only_send_bytes(first, DmsdpChannel::CONTROL)),
           std::string(dmsdp_cross::kTcpKeepaliveGet2));
  const DmsdpOutputs second = session.on_tick(1'002'000);
  CHECK_EQ(to_hex(only_send_bytes(second, DmsdpChannel::CONTROL)),
           std::string(dmsdp_cross::kTcpKeepaliveGet3));
}

HICAR7_TEST(dmsdp_udp_keepalive_matches_cross_vectors) {
  SequenceRandom random;
  Phone phone;
  DmsdpSession session(synthetic_config(), synthetic_key(), random);
  session.feed(DmsdpChannel::SESSION, hex(dmsdp_cross::kSessionNegRequest), 0);
  session.control_listener_ready(40001);
  session.on_connected(DmsdpChannel::CONTROL, 0);
  const DmsdpOutputs select = session.feed(
      DmsdpChannel::CONTROL,
      phone.plain_frame(std::string(kCryptoSelect) + "UdpKA: 1\r\nUdpKAport: 52000\r\n\r\n"),
      1'000'000);
  CHECK_EQ(select.size(), std::size_t{3});
  CHECK_EQ(to_hex(only_send_bytes(select, DmsdpChannel::CONTROL)),
           std::string(dmsdp_cross::kTcpCrypto200));
  const OpenKeepAliveSocketAction* open = std::get_if<OpenKeepAliveSocketAction>(&select[1]);
  CHECK_TRUE(open != nullptr);
  if (open != nullptr) CHECK_EQ(open->remote_port, 52000);
  CHECK_TRUE(std::holds_alternative<EncryptionEnabledEvent>(select[2]));
  CHECK_EQ(std::get<EncryptionEnabledEvent>(select[2]).mode, KeepAliveMode::UDP);

  // 同样把随机序列对齐到 64 字节
  session.feed(DmsdpChannel::CONTROL,
               phone.encrypted_text("SET_PARAMETER * DMSDP/1.0\r\nCSeq: 007\r\n"
                                    "TimeServerPort: 40002\r\nTimeUsHigh: 1\r\nTimeUsLow: 4294967295\r\n\r\n"),
               1'000'100);
  session.send_device_data(1, 17, text_bytes("{\"cmdId\":\"9\"}"));
  session.send_device_data(1, 17, text_bytes("{\"cmdId\":\"9\"}"));
  session.send_device_data(1, 17, text_bytes("{\"cmdId\":\"9\"}"));
  CHECK_EQ(random.index(), std::size_t{64});

  CHECK_TRUE(session.on_tick(1'001'000).empty()); // 第 1 轮是奇数轮，不发
  const DmsdpOutputs pair_outputs = session.on_tick(1'002'000);
  CHECK_EQ(pair_outputs.size(), std::size_t{2});
  const SendDatagramAction* first = std::get_if<SendDatagramAction>(&pair_outputs[0]);
  const SendDatagramAction* second = std::get_if<SendDatagramAction>(&pair_outputs[1]);
  CHECK_TRUE(first != nullptr && second != nullptr);
  if (first != nullptr) {
    CHECK_EQ(to_hex(first->bytes), std::string(dmsdp_cross::kUdpUdpLegacy1));
    CHECK_EQ(to_hex(phone.open_datagram(first->bytes)), to_hex(hex("00000000000a00000000000000000000")));
  }
  if (second != nullptr) CHECK_EQ(to_hex(second->bytes), std::string(dmsdp_cross::kUdpUdpLegacy2));

  const Bytes extended = hex("00000000000a0ade0000001e00000000");
  const DmsdpOutputs changed = session.on_datagram(phone.datagram(extended), 1'002'500);
  CHECK_EQ(changed.size(), std::size_t{1});
  const KeepAlivePeriodChangedEvent* period = std::get_if<KeepAlivePeriodChangedEvent>(&changed[0]);
  CHECK_TRUE(period != nullptr);
  if (period != nullptr) CHECK_TRUE(period->extended);
  CHECK_TRUE(session.on_tick(1'003'000).empty());
  const std::optional<std::int64_t> next = session.next_tick_at_millis();
  CHECK_TRUE(next.has_value());
  if (next.has_value()) CHECK_EQ(*next, 1'018'000);

  const DmsdpOutputs next_round = session.on_tick(1'018'000);
  CHECK_EQ(next_round.size(), std::size_t{2});
  const SendDatagramAction* ext_first = std::get_if<SendDatagramAction>(&next_round[0]);
  const SendDatagramAction* ext_second = std::get_if<SendDatagramAction>(&next_round[1]);
  if (ext_first != nullptr) {
    CHECK_EQ(to_hex(ext_first->bytes), std::string(dmsdp_cross::kUdpUdpExtended));
  }
  if (ext_second != nullptr) CHECK_EQ(to_hex(phone.open_datagram(ext_second->bytes)), to_hex(extended));
}

// ───────────────────────────── 控制连接的状态与容错

HICAR7_TEST(dmsdp_crypto_selection_is_validated) {
  // 各种不合法的加密选择都必须抛 MalformedMessage，且不会切到加密
  const std::vector<std::string> invalid = {
      "SET_PARAMETER * DMSDP/1.0\r\nCSeq: 1\r\nCryptoVer: 2\r\nCryptoSwitch: 222\r\nCryptoAlg: aes128-ctr\r\n",
      "SET_PARAMETER * DMSDP/1.0\r\nCSeq: 1\r\nCryptoVer: 1\r\nCryptoSwitch: 111\r\nCryptoAlg: aes128-ctr\r\n",
      "SET_PARAMETER * DMSDP/1.0\r\nCSeq: 1\r\nCryptoVer: 1\r\nCryptoSwitch: 222\r\nCryptoAlg: aes256-ctr\r\n",
      "SET_PARAMETER * DMSDP/1.0\r\nCSeq: abc\r\nCryptoVer: 1\r\nCryptoSwitch: 222\r\nCryptoAlg: aes128-ctr\r\n",
      "SET_PARAMETER * DMSDP/1.0\r\nCryptoVer: 1\r\nCryptoSwitch: 222\r\nCryptoAlg: aes128-ctr\r\n",
      "SET_PARAMETER * DMSDP/1.0\r\nCSeq: 1\r\nCSeq: 2\r\nCryptoVer: 1\r\nCryptoSwitch: 222\r\nCryptoAlg: aes128-ctr\r\n",
      "SET_PARAMETER * DMSDP/1.0\r\nCSeq: 1\r\nCryptoVer: 1\r\nCryptoSwitch: 222\r\nCryptoAlg: aes128-ctr\r\nUdpKA: 2\r\n",
      "SET_PARAMETER * DMSDP/1.0\r\nCSeq: 1\r\nCryptoVer: 1\r\nCryptoSwitch: 222\r\nCryptoAlg: aes128-ctr\r\nContent-Length: 2\r\n\r\nx",
  };
  for (const std::string& body : invalid) {
    SequenceRandom random;
    Phone phone;
    DmsdpSession session(synthetic_config(), synthetic_key(), random);
    session.control_listener_ready(40001);
    session.on_connected(DmsdpChannel::CONTROL, 0);
    CHECK_THROWS(MalformedMessage, session.feed(DmsdpChannel::CONTROL, phone.plain_frame(body), 0));
    CHECK_TRUE(!session.is_encrypted());
  }
  // UDP 选择但没给有效端口
  const std::vector<std::string> bad_ports = {"", "0", "65536", "abc", "123456"};
  for (const std::string& port : bad_ports) {
    SequenceRandom random;
    Phone phone;
    DmsdpSession session(synthetic_config(), synthetic_key(), random);
    session.control_listener_ready(40001);
    session.on_connected(DmsdpChannel::CONTROL, 0);
    const std::string body = std::string(kCryptoSelect) + "UdpKA: 1\r\nUdpKAport: " + port +
                             "\r\n\r\n";
    CHECK_THROWS(MalformedMessage, session.feed(DmsdpChannel::CONTROL, phone.plain_frame(body), 0));
  }
  // UdpKA 选 0 时即使给了端口也走 TCP；手机对 OPTIONS 的 200 不算选择
  {
    SequenceRandom random;
    Phone phone;
    DmsdpSession session(synthetic_config(), synthetic_key(), random);
    session.on_connected(DmsdpChannel::CONTROL, 0);
    const DmsdpOutputs response = session.feed(
        DmsdpChannel::CONTROL, phone.plain_frame("DMSDP/1.0 200 OK\r\nCSeq: 1\r\n\r\n"), 0);
    CHECK_EQ(response.size(), std::size_t{1});
    CHECK_TRUE(std::holds_alternative<UnhandledControlMessageEvent>(response[0]));
    CHECK_TRUE(!session.is_encrypted());
    const DmsdpOutputs tcp = session.feed(
        DmsdpChannel::CONTROL,
        phone.plain_frame(std::string(kCryptoSelect) + "UdpKA: 0\r\nUdpKAport: 12345\r\n\r\n"), 0);
    CHECK_EQ(tcp.size(), std::size_t{2});
    CHECK_TRUE(std::holds_alternative<EncryptionEnabledEvent>(tcp[1]));
    CHECK_EQ(std::get<EncryptionEnabledEvent>(tcp[1]).mode, KeepAliveMode::TCP);
    CHECK_EQ(action_count(tcp), std::size_t{1}); // 只有那个 200，没有 OpenKeepAliveSocket
  }
}

HICAR7_TEST(dmsdp_custom_options_and_platform_are_exact) {
  SequenceRandom random;
  Phone phone;
  // advertiseUdpKeepAlive=false、KaRetry=42、platform=3
  DmsdpSession session(synthetic_config(false, 42, 3), synthetic_key(), random);
  const DmsdpOutputs options = session.on_connected(DmsdpChannel::CONTROL, 0);
  const Bytes options_bytes = only_send_bytes(options, DmsdpChannel::CONTROL);
  CHECK_EQ(to_text(phone.open_control_frame(options_bytes)),
           std::string("OPTIONS * DMSDP/1.0\r\nCryptoVer: 1\r\nCryptoAbility: 222\r\n"
                       "CryptoAlg: aes128-ctr\r\nUdpKA: 0\r\nKaRetry: 42\r\nLowDelay: 1\r\n"
                       "CSeq: 1\r\n\r\n"));
  const DmsdpOutputs select = session.feed(
      DmsdpChannel::CONTROL, phone.plain_frame(std::string(kCryptoSelect) + "\r\n"), 0);
  CHECK_EQ(to_text(phone.open_control_frame(only_send_bytes(select, DmsdpChannel::CONTROL))),
           std::string("DMSDP/1.0 200 OK\r\nCSeq: 1\r\nCryptoVer: 1\r\nCryptoSwitch: 222\r\n"
                       "CryptoAlg: aes128-ctr\r\nPlatform: 3\r\n\r\n"));
}

HICAR7_TEST(dmsdp_encryption_state_is_enforced_per_frame) {
  // 加密之前：坏标志、零长度、**格式完整**的密文帧都抛 MalformedMessage，并且会话因此作废
  // （长度字段不完整的帧不算错误：那是半包，解码器会继续等剩下的字节。）
  const std::vector<Bytes> before = {
      hex("010003414243"), // 未知标志
      hex("000000"),       // 长度为 0
      ControlFrames::encode(ControlFrames::FLAG_ENCRYPTED, Bytes(16, 0x41)), // 协商完成前的密文帧
  };
  for (const Bytes& frame : before) {
    SequenceRandom random;
    DmsdpSession session(synthetic_config(), synthetic_key(), random);
    session.control_listener_ready(40001);
    session.on_connected(DmsdpChannel::CONTROL, 0);
    CHECK_THROWS(MalformedMessage, session.feed(DmsdpChannel::CONTROL, frame, 0));
    CHECK_TRUE(session.failed());
    CHECK_THROWS(StateError, session.feed(DmsdpChannel::CONTROL, hex("00"), 0));
    CHECK_TRUE(!session.next_tick_at_millis().has_value());
    CHECK_TRUE(session.on_tick(9'999'999).empty());
  }
  // 加密之后：明文帧抛错、密文不足一个 IV 抛错
  {
    Harness harness(100'000);
    CHECK_THROWS(MalformedMessage, harness.session.feed(DmsdpChannel::CONTROL,
                                                        harness.phone.plain_frame("GET_PARAMETER * DMSDP/1.0\r\nCSeq: 1\r\n\r\n"),
                                                        0));
  }
  {
    Harness harness(100'000);
    // 15 字节的密文（不足一个 IV）
    Bytes short_frame = ControlFrames::encode(ControlFrames::FLAG_ENCRYPTED,
                                             Bytes(15, 0x5A));
    CHECK_THROWS(MalformedMessage, harness.session.feed(DmsdpChannel::CONTROL, short_frame, 0));
  }
}

HICAR7_TEST(dmsdp_malformed_text_is_skipped_not_fatal) {
  Harness harness(100'000);
  const DmsdpOutputs bad = harness.session.feed(
      DmsdpChannel::CONTROL,
      harness.phone.encrypted_text("SET_PARAMETER * DMSDP/1.0\r\nno colon here\r\n\r\n"), 0);
  const std::vector<DmsdpOutput> bad_events = events(bad);
  CHECK_EQ(bad_events.size(), std::size_t{1});
  CHECK_TRUE(std::holds_alternative<UnrecognizedControlPayloadEvent>(bad_events[0]));
  CHECK_TRUE(!harness.session.failed());
  const DmsdpOutputs ok = harness.session.feed(
      DmsdpChannel::CONTROL,
      harness.phone.encrypted_text("SET_PARAMETER * DMSDP/1.0\r\nCSeq: 7\r\nTimeServerPort: 0\r\n"
                                   "TimeUsHigh: 1\r\nTimeUsLow: 2\r\n\r\n"),
      0);
  const std::vector<DmsdpOutput> ok_events = events(ok);
  CHECK_EQ(ok_events.size(), std::size_t{1});
  CHECK_TRUE(std::holds_alternative<TimeSyncRequestedEvent>(ok_events[0]));
}

HICAR7_TEST(dmsdp_unrecognized_binary_payload_reports_first_three_then_every_100) {
  Harness harness(100'000);
  Bytes binary(1400);
  for (std::size_t i = 0; i < binary.size(); ++i) {
    binary[i] = static_cast<std::uint8_t>((i * 7 + 3) & 0xFF);
  }
  std::vector<int> counts;
  for (int i = 1; i <= 101; ++i) {
    const DmsdpOutputs out =
        harness.session.feed(DmsdpChannel::CONTROL, harness.phone.encrypted_frame(binary), 0);
    for (const DmsdpOutput& event : events(out)) {
      const UnrecognizedControlPayloadEvent* payload =
          std::get_if<UnrecognizedControlPayloadEvent>(&event);
      CHECK_TRUE(payload != nullptr);
      if (payload != nullptr) {
        counts.push_back(payload->count);
        if (payload->count == 1) {
          CHECK_EQ(payload->size, std::size_t{1400});
          CHECK_EQ(payload->head.size(), UnrecognizedControlPayloadEvent::HEAD_BYTES);
          CHECK_EQ(to_hex(payload->head),
                   to_hex(Bytes(binary.begin(),
                                binary.begin() + static_cast<std::ptrdiff_t>(
                                                     UnrecognizedControlPayloadEvent::HEAD_BYTES))));
        }
      }
    }
  }
  const std::vector<int> expected = {1, 2, 3, 100};
  CHECK_EQ(counts, expected);
  // 碰巧带空行、却不以大写字母开头的二进制也跳过（新会话里是第 1 个）
  Harness other(100'000);
  const Bytes crlf = {0x01, 0x0D, 0x0A, 0x0D, 0x0A};
  const DmsdpOutputs out =
      other.session.feed(DmsdpChannel::CONTROL, other.phone.encrypted_frame(crlf), 0);
  const std::vector<DmsdpOutput> out_events = events(out);
  CHECK_EQ(out_events.size(), std::size_t{1});
  CHECK_TRUE(std::holds_alternative<UnrecognizedControlPayloadEvent>(out_events[0]));
}

HICAR7_TEST(dmsdp_time_sync_answers_only_cseq_and_keeps_raw_values) {
  Harness harness(100'000);
  const DmsdpOutputs out = harness.session.feed(
      DmsdpChannel::CONTROL,
      harness.phone.encrypted_text("SET_PARAMETER * DMSDP/1.0\r\nCSeq: 5\r\nTimeServerPort: 0\r\n"
                                   "TimeUsHigh: -1\r\nTimeUsLow: abc\r\n\r\n"),
      0);
  CHECK_EQ(to_text(harness.phone.open_control_frame(only_send_bytes(out, DmsdpChannel::CONTROL))),
           std::string("DMSDP/1.0 200 OK\r\nCSeq: 5\r\n\r\n"));
  const std::vector<DmsdpOutput> out_events = events(out);
  CHECK_EQ(out_events.size(), std::size_t{1});
  const TimeSyncRequestedEvent* sync = std::get_if<TimeSyncRequestedEvent>(&out_events[0]);
  CHECK_TRUE(sync != nullptr);
  if (sync != nullptr) {
    CHECK_EQ(sync->time_server_port, std::string("0"));
    CHECK_EQ(sync->time_us_high, std::string("-1"));
    CHECK_EQ(sync->time_us_low, std::string("abc"));
  }
  // CSeq 无效的时间同步不应答，作为未处理消息交出
  const DmsdpOutputs bad = harness.session.feed(
      DmsdpChannel::CONTROL,
      harness.phone.encrypted_text("SET_PARAMETER * DMSDP/1.0\r\nTimeServerPort: 1\r\n"
                                   "TimeUsHigh: 2\r\nTimeUsLow: 3\r\n\r\n"),
      0);
  CHECK_EQ(bad.size(), std::size_t{1});
  CHECK_TRUE(std::holds_alternative<UnhandledControlMessageEvent>(bad[0]));
  CHECK_EQ(sends(bad, DmsdpChannel::CONTROL).size(), std::size_t{0});
}

HICAR7_TEST(dmsdp_unknown_encrypted_requests_keep_headers_and_body) {
  Harness harness(100'000);
  const std::string body = "msdp_trigger_method: OPTIONS\r\n";
  const std::string text = "SET_PARAMETER * DMSDP/1.0\r\nServiceID: other1\r\nDataSessionID: 7\r\n"
                           "CSeq: 9\r\nSimple: 1\r\nParaAudio: x\r\nContent-Length: " +
                           std::to_string(body.size()) + "\r\n\r\n" + body;
  const DmsdpOutputs out =
      harness.session.feed(DmsdpChannel::CONTROL, harness.phone.encrypted_text(text), 0);
  CHECK_EQ(out.size(), std::size_t{1});
  const UnhandledControlMessageEvent* unhandled =
      std::get_if<UnhandledControlMessageEvent>(&out[0]);
  CHECK_TRUE(unhandled != nullptr);
  if (unhandled != nullptr) {
    const DmsdpMessage& message = unhandled->message;
    CHECK_EQ(message.start_line(), std::string("SET_PARAMETER * DMSDP/1.0"));
    const std::optional<std::string> method = message.method();
    CHECK_TRUE(method.has_value());
    if (method.has_value()) CHECK_EQ(*method, std::string("SET_PARAMETER"));
    CHECK_EQ(message.headers().size(), std::size_t{6});
    CHECK_EQ(message.headers()[0].first, std::string("ServiceID"));
    CHECK_EQ(message.headers()[5].first, std::string("Content-Length"));
    CHECK_EQ(to_hex(message.body()), to_hex(text_bytes(body)));
    const std::optional<std::string> cseq = message.header("cseq"); // 大小写不敏感
    CHECK_TRUE(cseq.has_value());
    if (cseq.has_value()) CHECK_EQ(*cseq, std::string("9"));
  }
}

HICAR7_TEST(dmsdp_send_device_data_requires_encryption_and_limits) {
  // 加密前：StateError
  {
    SequenceRandom random;
    DmsdpSession session(synthetic_config(), synthetic_key(), random);
    session.control_listener_ready(40001);
    session.on_connected(DmsdpChannel::CONTROL, 0);
    CHECK_THROWS(StateError, session.send_device_data(1, 17, text_bytes("{}")));
  }
  Harness harness(100'000);
  // 上限：MAX_SEND_DATA → 整帧 3 + 0xFFFF；再多一个字节、或空数据都抛 RangeError
  const Bytes max_data(DeviceRecords::MAX_SEND_DATA, 0x5A);
  const DmsdpOutputs ok = harness.session.send_device_data(1, 17, max_data);
  const Bytes frame = only_send_bytes(ok, DmsdpChannel::CONTROL);
  CHECK_EQ(frame.size(), std::size_t{3} + 0xFFFF);
  CHECK_EQ(static_cast<std::size_t>((static_cast<std::size_t>(frame[1]) << 8) | frame[2]),
           std::size_t{0xFFFF});
  CHECK_THROWS(RangeError, harness.session.send_device_data(1, 17, Bytes(DeviceRecords::MAX_SEND_DATA + 1, 0x5A)));
  CHECK_THROWS(RangeError, harness.session.send_device_data(1, 17, Bytes()));
  // 边界值：module 0xFFFFFFFF、type INT32_MIN、1 字节数据
  const DmsdpOutputs edge = harness.session.send_device_data(
      0xFFFFFFFFu, std::numeric_limits<std::int32_t>::min(), Bytes{0x01});
  const Bytes edge_frame = only_send_bytes(edge, DmsdpChannel::CONTROL);
  const Bytes edge_payload = harness.phone.open_control_frame(edge_frame);
  CHECK_EQ(to_hex(Bytes(edge_payload.begin(),
                        edge_payload.begin() + DeviceRecords::HEADER_BYTES)),
           std::string("24ffffffff800000000001")); // 上游比的是记录头 11 字节
  CHECK_EQ(edge_payload.size(), static_cast<std::size_t>(DeviceRecords::HEADER_BYTES) + 1);
  CHECK_EQ(edge_payload[DeviceRecords::HEADER_BYTES], std::uint8_t{0x01});
}

HICAR7_TEST(dmsdp_closing_control_stops_keepalive_and_rejects_partial_frames) {
  // 半帧 + onClosed → MalformedMessage，会话作废
  {
    Harness harness(100'000);
    Bytes partial = harness.phone.encrypted_text("GET_PARAMETER * DMSDP/1.0\r\nCSeq: 1\r\n\r\n");
    partial.resize(5);
    harness.session.feed(DmsdpChannel::CONTROL, partial, 0);
    CHECK_THROWS(MalformedMessage, harness.session.on_closed(DmsdpChannel::CONTROL, 0));
    CHECK_TRUE(harness.session.failed());
  }
  // 干净的关闭：不再有定时任务、onTick 空、再喂数据 StateError
  {
    Harness harness(100'000);
    CHECK_TRUE(harness.session.on_closed(DmsdpChannel::CONTROL, 0).empty());
    CHECK_TRUE(!harness.session.next_tick_at_millis().has_value());
    CHECK_TRUE(harness.session.on_tick(std::numeric_limits<std::int64_t>::max()).empty());
    CHECK_THROWS(StateError, harness.session.feed(DmsdpChannel::CONTROL, hex("00"), 0));
  }
  // close() 之后同样
  {
    Harness harness(100'000);
    CHECK_TRUE(harness.session.close().empty());
    CHECK_TRUE(harness.session.on_tick(std::numeric_limits<std::int64_t>::max()).empty());
    CHECK_THROWS(StateError, harness.session.feed(DmsdpChannel::CONTROL, hex("00"), 0));
  }
}

// ───────────────────────────── TCP / UDP 保活规则（KeepAliveTest 的会话用例）

HICAR7_TEST(dmsdp_tcp_keepalive_runs_every_second_and_answers_nothing) {
  Harness harness(100'000);
  const std::optional<std::int64_t> next = harness.session.next_tick_at_millis();
  CHECK_TRUE(next.has_value());
  if (next.has_value()) CHECK_EQ(*next, 101'000);
  CHECK_TRUE(harness.session.on_tick(100'900).empty());
  for (int i = 0; i < 180; ++i) {
    const Bytes get = harness.phone.encrypted_text(
        "GET_PARAMETER * DMSDP/1.0\r\nCSeq: " + std::to_string(i + 1) + "\r\n\r\n");
    CHECK_TRUE(harness.session.feed(DmsdpChannel::CONTROL, get, 0).empty());
    const DmsdpOutputs out = harness.session.on_tick(101'000 + static_cast<std::int64_t>(i) * 1000);
    const Bytes sent = only_send_bytes(out, DmsdpChannel::CONTROL);
    CHECK_EQ(to_text(harness.phone.open_control_frame(sent)),
             std::string("GET_PARAMETER * DMSDP/1.0\r\nCSeq: " + std::to_string(i + 2) + "\r\n\r\n"));
  }
  // 主循环停了很久：只补一轮，不追补；这一轮没收到 GET，计一次失败但不超时。
  const DmsdpOutputs late = harness.session.on_tick(500'000);
  const Bytes late_sent = only_send_bytes(late, DmsdpChannel::CONTROL);
  CHECK_EQ(to_text(harness.phone.open_control_frame(late_sent)),
           std::string("GET_PARAMETER * DMSDP/1.0\r\nCSeq: 182\r\n\r\n"));
  const std::optional<std::int64_t> after = harness.session.next_tick_at_millis();
  CHECK_TRUE(after.has_value());
  if (after.has_value()) CHECK_EQ(*after, 501'000);
}

HICAR7_TEST(dmsdp_tcp_keepalive_counts_misses_and_times_out_at_ten) {
  Harness harness(100'000);
  for (std::int64_t now = 101'000; now <= 109'000; now += 1000) {
    CHECK_TRUE(harness.session.on_tick(now).empty()); // 首个 GET 前不发
  }
  // 半个 GET 帧不能续命
  Bytes half = harness.phone.encrypted_text("GET_PARAMETER * DMSDP/1.0\r\nCSeq: 9\r\n\r\n");
  half.resize(10);
  harness.session.feed(DmsdpChannel::CONTROL, half, 0);
  const DmsdpOutputs timeout = harness.session.on_tick(110'000);
  CHECK_EQ(timeout.size(), std::size_t{1});
  const KeepAliveTimeoutEvent* event = std::get_if<KeepAliveTimeoutEvent>(&timeout[0]);
  CHECK_TRUE(event != nullptr);
  if (event != nullptr) CHECK_EQ(event->mode, KeepAliveMode::TCP);
  CHECK_TRUE(!harness.session.next_tick_at_millis().has_value());
  CHECK_TRUE(harness.session.on_tick(200'000).empty());
}

HICAR7_TEST(dmsdp_tcp_keepalive_resumes_when_complete_get_arrives) {
  Harness harness(100'000);
  const Bytes frame = harness.phone.encrypted_text("GET_PARAMETER * DMSDP/1.0\r\nCSeq: 2\r\n\r\n");
  Bytes head(frame.begin(), frame.end() - 1);
  harness.session.feed(DmsdpChannel::CONTROL, head, 0);
  CHECK_TRUE(harness.session.on_tick(101'000).empty());
  Bytes tail(frame.end() - 1, frame.end());
  harness.session.feed(DmsdpChannel::CONTROL, tail, 0);
  const DmsdpOutputs out = harness.session.on_tick(102'000);
  const Bytes sent = only_send_bytes(out, DmsdpChannel::CONTROL);
  CHECK_EQ(to_text(harness.phone.open_control_frame(sent)),
           std::string("GET_PARAMETER * DMSDP/1.0\r\nCSeq: 2\r\n\r\n"));
}

HICAR7_TEST(dmsdp_business_traffic_does_not_count_as_keepalive) {
  Harness harness(100'000);
  for (std::int64_t now = 101'000; now <= 110'000; now += 1000) {
    const Bytes traffic = (now % 2000 == 0)
                              ? harness.phone.encrypted_text("DMSDP/1.0 200 OK\r\nCSeq: 7\r\n\r\n")
                              : harness.phone.encrypted_record(3, 110, Bytes{0x58});
    harness.session.feed(DmsdpChannel::CONTROL, traffic, 0);
    const DmsdpOutputs out = harness.session.on_tick(now);
    if (now < 110'000) {
      CHECK_TRUE(out.empty());
    } else {
      CHECK_EQ(out.size(), std::size_t{1});
      CHECK_TRUE(std::holds_alternative<KeepAliveTimeoutEvent>(out[0]));
    }
  }
}

HICAR7_TEST(dmsdp_malformed_get_is_not_counted_but_does_not_break_the_session) {
  const std::vector<std::string> invalid = {
      "GET_PARAMETER * DMSDP/2.0\r\nCSeq: 1\r\n\r\n",
      "GET_PARAMETER rtsp://example.test DMSDP/1.0\r\nCSeq: 1\r\n\r\n",
      "GET_PARAMETER * DMSDP/1.0\r\n\r\n",
      "GET_PARAMETER * DMSDP/1.0\r\nCSeq: 0\r\n\r\n",
      "GET_PARAMETER * DMSDP/1.0\r\nCSeq: -1\r\n\r\n",
      "GET_PARAMETER * DMSDP/1.0\r\nCSeq: +1\r\n\r\n",
      "GET_PARAMETER * DMSDP/1.0\r\nCSeq: 1\r\nContent-Length: 1\r\n\r\nx",
      "GET_PARAMETER * DMSDP/1.0\r\nCSeq: 1\r\nCSeq: 2\r\n\r\n",
  };
  for (const std::string& body : invalid) {
    Harness harness(100'000);
    const DmsdpOutputs out =
        harness.session.feed(DmsdpChannel::CONTROL, harness.phone.encrypted_text(body), 0);
    CHECK_EQ(out.size(), std::size_t{1});
    CHECK_TRUE(std::holds_alternative<UnhandledControlMessageEvent>(out[0]));
    CHECK_TRUE(harness.session.on_tick(101'000).empty()); // 不算存活，也不开始主动发 GET
  }
}

HICAR7_TEST(dmsdp_udp_keepalive_double_sends_every_other_second) {
  const Bytes legacy = hex("00000000000a00000000000000000000");
  Harness harness(100'000, select_udp(52000));
  CHECK_TRUE(harness.encrypted());
  harness.session.feed(DmsdpChannel::CONTROL,
                       harness.phone.encrypted_text("GET_PARAMETER * DMSDP/1.0\r\nCSeq: 2\r\n\r\n"), 0);
  int sent = 0;
  int received = 0;
  for (int i = 0; i < 180; ++i) {
    const DmsdpOutputs out = harness.session.on_tick(101'000 + static_cast<std::int64_t>(i) * 1000);
    if (out.empty()) continue;
    CHECK_EQ(out.size(), std::size_t{2});
    std::vector<Bytes> pair;
    for (const DmsdpOutput& output : out) {
      const SendDatagramAction* datagram = std::get_if<SendDatagramAction>(&output);
      CHECK_TRUE(datagram != nullptr);
      if (datagram != nullptr) pair.push_back(datagram->bytes);
    }
    CHECK_EQ(pair.size(), std::size_t{2});
    if (pair.size() == 2) {
      for (const Bytes& datagram : pair) {
        CHECK_EQ(datagram.size(), static_cast<std::size_t>(UdpKeepAlive::DATAGRAM_BYTES));
        CHECK_EQ(to_hex(Bytes(datagram.begin(), datagram.begin() + 3)), std::string("ab0020"));
        CHECK_EQ(to_hex(harness.phone.open_datagram(datagram)), to_hex(legacy));
      }
      CHECK_TRUE(to_hex(Bytes(pair[0].begin() + 3, pair[0].begin() + 19)) !=
                 to_hex(Bytes(pair[1].begin() + 3, pair[1].begin() + 19))); // 两个包各用各的 IV
    }
    sent += 2;
    CHECK_TRUE(harness.session.on_datagram(harness.phone.datagram(legacy), 0).empty());
    received += 1;
  }
  CHECK_EQ(sent, 178);
  CHECK_EQ(received, 89);
}

HICAR7_TEST(dmsdp_udp_keepalive_times_out_on_round_162_without_peer_packets) {
  Harness harness(100'000, select_udp(52000));
  for (int i = 0; i < 161; ++i) {
    const DmsdpOutputs out = harness.session.on_tick(101'000 + static_cast<std::int64_t>(i) * 1000);
    CHECK_EQ(events(out).size(), std::size_t{0});
  }
  // TCP 上的 GET 不能冒充 UDP 存活
  harness.session.feed(DmsdpChannel::CONTROL,
                       harness.phone.encrypted_text("GET_PARAMETER * DMSDP/1.0\r\nCSeq: 2\r\n\r\n"), 0);
  const DmsdpOutputs timeout = harness.session.on_tick(262'000);
  CHECK_EQ(timeout.size(), std::size_t{1});
  const KeepAliveTimeoutEvent* event = std::get_if<KeepAliveTimeoutEvent>(&timeout[0]);
  CHECK_TRUE(event != nullptr);
  if (event != nullptr) CHECK_EQ(event->mode, KeepAliveMode::UDP);
  CHECK_TRUE(!harness.session.next_tick_at_millis().has_value());
}

HICAR7_TEST(dmsdp_udp_extended_period_is_a_parameter_not_a_sequence) {
  const Bytes extended = hex("00000000000a0ade0000001e00000000");
  Harness harness(100'000, select_udp(52000));
  const DmsdpOutputs changed = harness.session.on_datagram(harness.phone.datagram(extended), 0);
  CHECK_EQ(changed.size(), std::size_t{1});
  const KeepAlivePeriodChangedEvent* period = std::get_if<KeepAlivePeriodChangedEvent>(&changed[0]);
  CHECK_TRUE(period != nullptr);
  if (period != nullptr) CHECK_TRUE(period->extended);
  CHECK_TRUE(harness.session.on_tick(101'000).empty());
  const std::optional<std::int64_t> next = harness.session.next_tick_at_millis();
  CHECK_TRUE(next.has_value());
  if (next.has_value()) CHECK_EQ(*next, 116'000);
  CHECK_TRUE(harness.session.on_tick(115'900).empty());
  const DmsdpOutputs round = harness.session.on_tick(116'000);
  CHECK_EQ(round.size(), std::size_t{2});
  for (const DmsdpOutput& output : round) {
    const SendDatagramAction* datagram = std::get_if<SendDatagramAction>(&output);
    CHECK_TRUE(datagram != nullptr);
    if (datagram != nullptr) {
      CHECK_EQ(to_hex(harness.phone.open_datagram(datagram->bytes)), to_hex(extended));
    }
  }
  // 周期参数不是 30 的扩展标记：仍算存活，但回到兼容周期
  const Bytes other = hex("00000000000a0ade0000001f00000000");
  const DmsdpOutputs back = harness.session.on_datagram(harness.phone.datagram(other), 0);
  CHECK_EQ(back.size(), std::size_t{1});
  const KeepAlivePeriodChangedEvent* back_period = std::get_if<KeepAlivePeriodChangedEvent>(&back[0]);
  CHECK_TRUE(back_period != nullptr);
  if (back_period != nullptr) CHECK_TRUE(!back_period->extended);
  harness.session.on_tick(131'000);
  const std::optional<std::int64_t> after = harness.session.next_tick_at_millis();
  CHECK_TRUE(after.has_value());
  if (after.has_value()) CHECK_EQ(*after, 132'000);
}

HICAR7_TEST(dmsdp_udp_extended_window_uses_period_times_retry_over_two) {
  const Bytes extended = hex("00000000000a0ade0000001e00000000");
  Harness harness(100'000, select_udp(52000));
  harness.session.on_datagram(harness.phone.datagram(extended), 0);
  int sent = 0;
  for (int i = 0; i < 2402; ++i) {
    const DmsdpOutputs out =
        harness.session.on_tick(101'000 + static_cast<std::int64_t>(i) * 15'000);
    CHECK_EQ(events(out).size(), std::size_t{0}); // 窗口内收到过一次，不失活
    sent += static_cast<int>(out.size());
  }
  CHECK_EQ(sent, 2400);
  bool timed_out = false;
  for (int i = 2402; i < 2402 + 2401; ++i) {
    const DmsdpOutputs out =
        harness.session.on_tick(101'000 + static_cast<std::int64_t>(i) * 15'000);
    for (const DmsdpOutput& output : out) {
      if (std::holds_alternative<KeepAliveTimeoutEvent>(output)) timed_out = true;
    }
  }
  CHECK_TRUE(timed_out);
}

HICAR7_TEST(dmsdp_udp_rejects_anything_but_the_known_datagram) {
  const Bytes legacy = hex("00000000000a00000000000000000000");
  Harness harness(100'000, select_udp(52000));
  const Bytes good = harness.phone.datagram(legacy);
  std::vector<Bytes> invalid;
  invalid.emplace_back();
  invalid.push_back(cat(hex("000010"), legacy));
  invalid.push_back(Bytes(good.begin(), good.end() - 1));
  Bytes longer = good;
  longer.push_back(0x78);
  invalid.push_back(longer);
  invalid.push_back(harness.phone.datagram(Bytes(legacy.begin(), legacy.begin() + 15)));
  invalid.push_back(harness.phone.datagram(
      cat(hex("00000001"), Bytes(legacy.begin() + 4, legacy.end()))));
  for (const Bytes& datagram : invalid) {
    CHECK_THROWS(MalformedMessage, harness.session.on_datagram(datagram, 0));
  }
  // 出错不作废会话，之后合法包照常处理
  CHECK_TRUE(harness.session.on_datagram(good, 0).empty());
  CHECK_TRUE(harness.session.on_tick(101'000).empty());
}

HICAR7_TEST(dmsdp_udp_stops_after_control_closes) {
  const Bytes legacy = hex("00000000000a00000000000000000000");
  Harness harness(100'000, select_udp(52000));
  harness.session.on_tick(101'000);
  harness.session.on_closed(DmsdpChannel::CONTROL, 0);
  CHECK_TRUE(harness.session.on_tick(102'000).empty());
  CHECK_TRUE(harness.session.on_datagram(harness.phone.datagram(legacy), 0).empty());
}

HICAR7_TEST(dmsdp_config_validates_its_fields) {
  const hicar7::common::HostIdentity host = synthetic_host();
  // 正常配置
  DmsdpConfig ok(host, kSelfId, kMac, kLocalIp, kPhoneIp);
  CHECK_EQ(ok.bluetooth_mac(), std::string("0A:1B:2C:3D:4E:5F"));
  // 小写 MAC 会被统一成大写
  DmsdpConfig lower(host, kSelfId, "0a:1b:2c:3d:4e:5f", kLocalIp, kPhoneIp);
  CHECK_EQ(lower.bluetooth_mac(), std::string("0A:1B:2C:3D:4E:5F"));
  CHECK_TRUE(is_bluetooth_mac("AA:BB:CC:DD:EE:FF"));
  CHECK_TRUE(!is_bluetooth_mac("AA-BB-CC-DD-EE-FF"));
  CHECK_TRUE(!is_bluetooth_mac("AABBCCDDEEFF"));
  // 非法字段
  CHECK_THROWS(RangeError, DmsdpConfig(host, "", kMac, kLocalIp, kPhoneIp));
  CHECK_THROWS(RangeError, DmsdpConfig(host, std::string(65, 'A'), kMac, kLocalIp, kPhoneIp));
  CHECK_THROWS(RangeError, DmsdpConfig(host, kSelfId, "nope", kLocalIp, kPhoneIp));
  CHECK_THROWS(RangeError, DmsdpConfig(host, kSelfId, kMac, "192.0.2", kPhoneIp));
  CHECK_THROWS(RangeError, DmsdpConfig(host, kSelfId, kMac, kLocalIp, "192.0.2.20 "));
  CHECK_THROWS(RangeError, DmsdpConfig(host, kSelfId, kMac, kLocalIp, kPhoneIp, true, 0));
  CHECK_THROWS(RangeError, DmsdpConfig(host, kSelfId, kMac, kLocalIp, kPhoneIp, true, 10001));
  CHECK_THROWS(RangeError, DmsdpConfig(host, kSelfId, kMac, kLocalIp, kPhoneIp, true, 160, 10));
}

// ───────────────────────────── 音频数据会话（M6b）接线
//
// 手机发来的 speaker1 消息不再是"未处理"：它被路由给 DmsdpSession 内部的 AudioSession，
// 决定以 AudioActionOutput 带出（SendText=200/SETUP、StartListener、DataPlaneReady、Note）。
HICAR7_TEST(dmsdp_speaker_trigger_starts_audio_session) {
  Harness harness(100'000);
  const std::string text =
      "SET_PARAMETER * DMSDP/1.0\r\nServiceID: speaker1\r\nServiceType: 3\r\nDataSessionID: 7\r\n"
      "CSeq: 9\r\nParaAudio: SampleRate=44100;Format=16;ChannelNum=2;Codec=0\r\n\r\n";
  const DmsdpOutputs out =
      harness.session.feed(DmsdpChannel::CONTROL, harness.phone.encrypted_text(text), 0);

  /* 回 200 + 开数据端口 + 一条说明 */
  CHECK_EQ(out.size(), std::size_t{3});
  const AudioActionOutput* reply = std::get_if<AudioActionOutput>(&out[0]);
  CHECK_TRUE(reply != nullptr);
  if (reply != nullptr) {
    CHECK_TRUE(reply->action.kind == hicar7::dmsdp::audio::AudioSessionAction::Kind::SendText);
    const std::string body(reply->action.text.begin(), reply->action.text.end());
    CHECK_TRUE(body.find("DMSDP/1.0 200 OK") != std::string::npos);
    CHECK_TRUE(body.find("DataSessionID: 7") != std::string::npos);
    CHECK_TRUE(body.find("CSeq: 9") != std::string::npos);
  }
  const AudioActionOutput* listener = std::get_if<AudioActionOutput>(&out[1]);
  CHECK_TRUE(listener != nullptr);
  if (listener != nullptr) {
    CHECK_TRUE(listener->action.kind == hicar7::dmsdp::audio::AudioSessionAction::Kind::StartListener);
  }
  CHECK_TRUE(harness.session.audio().active());
  CHECK_TRUE(harness.session.audio().negotiated().has_value());
  if (harness.session.audio().negotiated().has_value()) {
    CHECK_EQ(harness.session.audio().negotiated()->sample_rate, 44100);
    CHECK_EQ(harness.session.audio().negotiated()->channels, 2);
  }

  /* 数据端口就绪 → 发 SETUP（走控制连接） */
  const DmsdpOutputs setup = harness.session.audio_listener_ready(5000, 10);
  CHECK_EQ(setup.size(), std::size_t{2});
  const AudioActionOutput* sent = std::get_if<AudioActionOutput>(&setup[0]);
  CHECK_TRUE(sent != nullptr);
  if (sent != nullptr) {
    const std::string body(sent->action.text.begin(), sent->action.text.end());
    CHECK_TRUE(body.find("SETUP * DMSDP/1.0") != std::string::npos);
    CHECK_TRUE(body.find("client_port=5000--1") != std::string::npos);
  }

  /* 手机 200 应答 → 建立；随后连接到来 → 数据面就绪 */
  const DmsdpOutputs answered = harness.session.feed(
      DmsdpChannel::CONTROL, harness.phone.encrypted_text("DMSDP/1.0 200 OK\r\nCSeq: 1\r\n\r\n"), 20);
  CHECK_EQ(answered.size(), std::size_t{1});
  CHECK_TRUE(harness.session.audio().established());

  const DmsdpOutputs connected = harness.session.audio_connected(30);
  CHECK_EQ(connected.size(), std::size_t{2});
  const AudioActionOutput* plane = std::get_if<AudioActionOutput>(&connected[0]);
  CHECK_TRUE(plane != nullptr);
  if (plane != nullptr) {
    CHECK_TRUE(plane->action.kind == hicar7::dmsdp::audio::AudioSessionAction::Kind::DataPlaneReady);
  }
  CHECK_TRUE(harness.session.audio().connected());

  /* 拆除：手机发 TEARDOWN → 回 200 + 关监听 + 收尾 */
  const std::string teardown =
      "SET_PARAMETER * DMSDP/1.0\r\nServiceID: speaker1\r\nServiceType: 3\r\nDataSessionID: 7\r\n"
      "CSeq: 11\r\n\r\nmsdp_trigger_method: TEARDOWN\r\n";
  const DmsdpOutputs ending =
      harness.session.feed(DmsdpChannel::CONTROL, harness.phone.encrypted_text(teardown), 40);
  CHECK_EQ(ending.size(), std::size_t{3});
  CHECK_TRUE(!harness.session.audio().active());
}

HICAR7_TEST(dmsdp_close_without_audio_produces_no_output) {
  Harness harness(100'000);
  /* 没开过音频数据会话：close() 不该冒出音频动作（否则调用方会收到无意义输出） */
  CHECK_TRUE(harness.session.close().empty());
}
// ───────────────────────────── 音频焦点（module 4）
//
// 手机焦点消息是设备消息 module 4，载荷是**十进制用途文本**（type 1..4 = 要焦点）。
// 会话把它交给音频会话解析，带出一个 Focus 动作（平台据此调每路增益/静音）。
HICAR7_TEST(dmsdp_focus_record_becomes_a_focus_action) {
  Harness harness(100'000);
  /* 用途 2 = 通话 → 通道 CALL */
  const DmsdpOutputs out = harness.session.feed(
      DmsdpChannel::CONTROL, harness.phone.encrypted_record(4, 1, text_bytes("2")), 0);
  CHECK_EQ(out.size(), std::size_t{1});
  const AudioActionOutput* audio = std::get_if<AudioActionOutput>(&out[0]);
  CHECK_TRUE(audio != nullptr);
  if (audio != nullptr) {
    CHECK_TRUE(audio->action.kind == hicar7::dmsdp::audio::AudioSessionAction::Kind::Focus);
    CHECK_TRUE(audio->action.focus.action() == hicar7::dmsdp::audio::PhoneAudioFocus::Action::REQUEST);
    const std::optional<hicar7::dmsdp::audio::AudioRoute> route = audio->action.focus.route();
    CHECK_TRUE(route.has_value());
    if (route.has_value()) CHECK_TRUE(*route == hicar7::dmsdp::audio::AudioRoute::CALL);
  }
  CHECK_EQ(harness.session.audio().focus_messages(), std::int64_t{1});
  CHECK_EQ(harness.session.audio().summary().focus_messages, std::int64_t{1});
}

HICAR7_TEST(dmsdp_focus_abandon_all_is_recognised) {
  Harness harness(100'000);
  /* type 57 = 放弃全部焦点；记录体至少 1 字节（空记录会被帧层拒绝，这是对的） */
  const DmsdpOutputs out = harness.session.feed(
      DmsdpChannel::CONTROL, harness.phone.encrypted_record(4, 57, Bytes{0x00}), 0);
  CHECK_EQ(out.size(), std::size_t{1});
  const AudioActionOutput* audio = std::get_if<AudioActionOutput>(&out[0]);
  CHECK_TRUE(audio != nullptr);
  if (audio != nullptr) {
    CHECK_TRUE(audio->action.kind == hicar7::dmsdp::audio::AudioSessionAction::Kind::Focus);
    CHECK_TRUE(audio->action.focus.action() ==
               hicar7::dmsdp::audio::PhoneAudioFocus::Action::ABANDON_ALL);
  }
}
// ── 麦克风路由（第 159 轮）：服务消息与"我们自己发出的 OPTIONS 的响应"都要被状态机认领 ✓
HICAR7_TEST(dmsdp_routes_mic_trigger_and_exposes_actions) {
  SequenceRandom random;
  Phone phone;
  DmsdpSession session(synthetic_config(), synthetic_key(), random);
  session.feed(DmsdpChannel::SESSION, hex(dmsdp_cross::kSessionNegRequest), 0);
  session.control_listener_ready(40001);
  session.on_connected(DmsdpChannel::CONTROL, 0);
  session.feed(DmsdpChannel::CONTROL, phone.plain_frame(std::string(kCryptoSelect) + "\r\n"), 1'000'000);
  CHECK_TRUE(session.is_encrypted());

  const std::string trigger =
      "SET_PARAMETER * DMSDP/1.0\r\n"
      "ServiceID: mic1\r\n"
      "ServiceType: 2\r\n"
      "DataSessionID: 7\r\n"
      "Simple: 1\r\n"
      "CSeq: 3\r\n"
      "ParaAudio: SampleRate=16000;ChannelNum=1;Format=16\r\n\r\n"
      "msdp_trigger_method: OPTIONS\r\n";
  const DmsdpOutputs out =
      session.feed(DmsdpChannel::CONTROL, phone.encrypted_text(trigger), 1'001'000);

  const MicActionOutput* mic_action = nullptr;
  for (const DmsdpOutput& item : out) {
    if (std::holds_alternative<MicActionOutput>(item)) mic_action = &std::get<MicActionOutput>(item);
  }
  CHECK_TRUE(mic_action != nullptr);
  if (mic_action != nullptr) {
    CHECK_EQ(mic_action->actions.texts.size(), std::size_t{2});   // 200 + 能力协商 ✓
    const DmsdpMessage options = DmsdpMessage::parse(mic_action->actions.texts[1]);
    CHECK_EQ(options.start_line(), std::string("OPTIONS * DMSDP/1.0"));
    CHECK_EQ(options.header("ServiceID").value_or(""), std::string("mic1"));
    CHECK_EQ(options.header("Codec").value_or(""), std::string("0"));   // 16k 单声道 ⇒ PCM ✓
  }
  CHECK_TRUE(session.mic().state() == hicar7::dmsdp::audio::MicSessionState::State::kNegotiating);
  CHECK_TRUE(session.mic().parameters().has_value());
  if (session.mic().parameters().has_value()) {
    CHECK_EQ(session.mic().parameters()->data_session_id, std::string("7"));
  }
}

HICAR7_TEST(dmsdp_claims_its_own_mic_options_response) {
  SequenceRandom random;
  Phone phone;
  DmsdpSession session(synthetic_config(), synthetic_key(), random);
  session.feed(DmsdpChannel::SESSION, hex(dmsdp_cross::kSessionNegRequest), 0);
  session.control_listener_ready(40001);
  session.on_connected(DmsdpChannel::CONTROL, 0);
  session.feed(DmsdpChannel::CONTROL, phone.plain_frame(std::string(kCryptoSelect) + "\r\n"), 1'000'000);
  const std::string trigger =
      "SET_PARAMETER * DMSDP/1.0\r\nServiceID: mic1\r\nServiceType: 2\r\nDataSessionID: 7\r\n"
      "Simple: 1\r\nCSeq: 3\r\nParaAudio: SampleRate=16000;ChannelNum=1;Format=16\r\n\r\n"
      "msdp_trigger_method: OPTIONS\r\n";
  session.feed(DmsdpChannel::CONTROL, phone.encrypted_text(trigger), 1'001'000);

  const int cseq = session.mic().issued_cseq();          // 本机发出的能力协商 CSeq ✓
  CHECK_TRUE(cseq > 0);
  const std::string response =
      "DMSDP/1.0 200 OK\r\nCSeq: " + std::to_string(cseq) + "\r\n\r\n";
  const DmsdpOutputs out =
      session.feed(DmsdpChannel::CONTROL, phone.encrypted_text(response), 1'002'000);

  bool unhandled = false;
  for (const DmsdpOutput& item : out) {
    if (std::holds_alternative<UnhandledControlMessageEvent>(item)) unhandled = true;
  }
  CHECK_TRUE(!unhandled);                                 // 被麦克风认领，不该落到"未处理" ✓
  bool noted = false;
  for (const hicar7::dmsdp::audio::MicEvent& event : session.mic().events()) {
    if (event.kind == hicar7::dmsdp::audio::MicEvent::Kind::kNote &&
        event.message.find("能力协商") != std::string::npos) {
      noted = true;
    }
  }
  CHECK_TRUE(noted);                                      // 状态机确实处理了它 ✓
}

HICAR7_TEST(dmsdp_leaves_non_mic_messages_unhandled) {
  SequenceRandom random;
  Phone phone;
  DmsdpSession session(synthetic_config(), synthetic_key(), random);
  session.feed(DmsdpChannel::SESSION, hex(dmsdp_cross::kSessionNegRequest), 0);
  session.control_listener_ready(40001);
  session.on_connected(DmsdpChannel::CONTROL, 0);
  session.feed(DmsdpChannel::CONTROL, phone.plain_frame(std::string(kCryptoSelect) + "\r\n"), 1'000'000);

  /* 既不是 mic1、也不是我们发出的 CSeq ⇒ 仍走"未处理"（麦克风没把它吞掉 ✓） */
  const std::string other = "SET_PARAMETER * DMSDP/1.0\r\nCSeq: 99\r\n\r\n";
  const DmsdpOutputs out =
      session.feed(DmsdpChannel::CONTROL, phone.encrypted_text(other), 1'003'000);
  bool unhandled = false;
  for (const DmsdpOutput& item : out) {
    if (std::holds_alternative<UnhandledControlMessageEvent>(item)) unhandled = true;
  }
  CHECK_TRUE(unhandled);
  CHECK_TRUE(session.mic().state() == hicar7::dmsdp::audio::MicSessionState::State::kIdle);   // 麦克风没被牵扯进来 ✓
}
// ── 麦克风：会话层 API（第 164 轮）。重点是守住"帧必须从返回值带出来"✓ —— 上一轮我写的
//    第一版把它产出到局部变量里、函数是 void ✗，编译过、零告警，但**声音会被丢掉** ✗。
//     驱动方式：直接驱动公开的麦克风状态机（不必跑完整 DMSDP 握手 ✓），再调会话层接口 ✓。
HICAR7_TEST(dmsdp_mic_send_audio_returns_frames_only_when_streaming) {
  SequenceRandom random;
  Phone phone;
  DmsdpSession session(synthetic_config(), synthetic_key(), random);
  auto& mic = session.mic();

  std::vector<std::uint8_t> pcm(640, 0x11);   // 20ms @16k 单声道 = 640 字节 ✓

  /* ① 还没推流：送声音**不该出帧** ✓（状态机自己计数丢弃 ✓） */
  CHECK_TRUE(mic.state() == hicar7::dmsdp::audio::MicSessionState::State::kIdle);
  const DmsdpOutputs idle_out = session.mic_send_audio(1000, pcm.data(), pcm.size(), 0, pcm.size());
  bool idle_frames = false;
  for (const DmsdpOutput& item : idle_out) {
    if (std::holds_alternative<MicActionOutput>(item)) idle_frames = true;
  }
  CHECK_TRUE(!idle_frames);

  /* ② 驱动状态机到推流态：触发（16k 单声道 ⇒ PCM ✓）⇒ 端口开好 ⇒ 手机连入 ✓ */
  const std::string trigger =
      "SET_PARAMETER * DMSDP/1.0\r\nServiceID: mic1\r\nServiceType: 2\r\nDataSessionID: 7\r\n"
      "Simple: 1\r\nCSeq: 3\r\nParaAudio: SampleRate=16000;ChannelNum=1;Format=16\r\n\r\n"
      "msdp_trigger_method: OPTIONS\r\n";
  hicar7::dmsdp::audio::MicActions actions;
  mic.on_message(DmsdpMessage::parse(text_bytes(trigger)), 2000, &actions);
  mic.listener_ready(40002, &actions);
  mic.on_connected(3000, &actions);
  CHECK_TRUE(mic.state() == hicar7::dmsdp::audio::MicSessionState::State::kStreaming);

  /* ③ 推流态：送声音**必须**从返回值里带出**一个** RTP 帧 ✓（丢帧 bug 的回归） */
  const DmsdpOutputs streaming = session.mic_send_audio(4000, pcm.data(), pcm.size(), 0, pcm.size());
  const MicActionOutput* mic_action = nullptr;
  for (const DmsdpOutput& item : streaming) {
    if (std::holds_alternative<MicActionOutput>(item)) mic_action = &std::get<MicActionOutput>(item);
  }
  CHECK_TRUE(mic_action != nullptr);
  if (mic_action != nullptr) {
    CHECK_EQ(mic_action->actions.frames.size(), std::size_t{1});     // 640 字节 ⇒ 恰好一帧 ✓
    CHECK_TRUE(!mic_action->actions.close_transport);
    /* 帧内容按打包器规格：0xAB 帧头、PT=0、录音流 SSRC ✓ */
    const Bytes& frame = mic_action->actions.frames[0];
    CHECK_EQ(frame[0], static_cast<std::uint8_t>(0xAB));
    const Bytes plain = phone.open_control_frame(frame);   // 用手机侧的解密（与下行同一套壳 ✓）
    bool pt_and_ssrc_ok = false;
    if (plain.size() >= 12) {
      const std::uint8_t payload_type = plain[1] & 0x7F;
      const std::uint32_t ssrc = (static_cast<std::uint32_t>(plain[8]) << 24) |
                                 (static_cast<std::uint32_t>(plain[9]) << 16) |
                                 (static_cast<std::uint32_t>(plain[10]) << 8) |
                                 static_cast<std::uint32_t>(plain[11]);
      pt_and_ssrc_ok = payload_type == 0 && ssrc == 0x0000044Cu;
    }
    CHECK_TRUE(pt_and_ssrc_ok);
  }
}
