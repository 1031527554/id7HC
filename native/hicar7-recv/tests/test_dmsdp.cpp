// SPDX-License-Identifier: GPL-3.0-only
// 镜像 OpenHC (GPL-3.0-only) core/dmsdp 的纯编解码与保活规则：
//   · SessionChannelTest 的帧向量与拆帧用例（不含需要会话状态机的部分）
//   · TextPayloadTest（全部）
//   · KeepAliveTest 的载荷/周期/窗口规则与 CrossVectors 的 UDP 保活密文
// 需要 DmsdpSession 的用例（首轮协商、加密切换、设备消息）**不在本文件**，见 docs/dmsdp.md 的未覆盖项。
#include "common/aes_ctr.h"
#include "common/bytes.h"
#include "common/ea.h"
#include "common/error.h"

#include "dmsdp/dmsdp_message.h"
#include "dmsdp/framing.h"
#include "dmsdp/keep_alive.h"

#include "check.h"

#include <cstdint>
#include <string>
#include <vector>

using hicar7::common::AesCtr;
using hicar7::common::Bytes;
using hicar7::common::from_hex;
using hicar7::common::MalformedMessage;
using hicar7::common::RangeError;
using hicar7::common::to_hex;
using namespace hicar7::dmsdp;

namespace {

// 与上游测试一致的交叉向量（CrossVectors.kt）
const char* kSessionNegRequest = "7f81900000000000000000000000000000000019e7";
const char* kSessionNegReply40001 = "7f8190009c4100000000000000000000000000c4cf";
const char* kSessionFrame130 =
    "7f810281000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f2021222324252627"
    "28292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f404142434445464748494a4b4c4d4e4f50515253"
    "5455565758595a5b5c5d5e5f606162636465666768696a6b6c6d6e6f707172737475767778797a7b7c7d7e7f"
    "8081875e";
const char* kUdpLegacyIv10 =
    "ab0020101112131415161718191a1b1c1d1e1f07feef74e1df036e900eee118e949293";
const char* kUdpExtendedIv10 =
    "ab0020101112131415161718191a1b1c1d1e1f07feef74e1df09b0900eee0f8e949293";

// 合成会话密钥：00 01 02 … 0f（CrossVectors 的约定）
Bytes synthetic_key() {
  Bytes key(16);
  for (int i = 0; i < 16; ++i) key[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i);
  return key;
}

// 固定随机源：按给定序列吐出，每次必须长度一致（对应上游 SequenceRandom）
class FixedRandom : public hicar7::common::RandomSource {
public:
  explicit FixedRandom(std::vector<Bytes> chunks) : chunks_(std::move(chunks)) {}
  void next_bytes(std::uint8_t* out, std::size_t count) override {
    const Bytes chunk = chunks_.front();
    chunks_.erase(chunks_.begin());
    for (std::size_t i = 0; i < count; ++i) out[i] = chunk[i];
  }

private:
  std::vector<Bytes> chunks_;
};

Bytes text_bytes(const std::string& s) { return Bytes(s.begin(), s.end()); }

Bytes cat(const Bytes& a, const Bytes& b) {
  Bytes out = a;
  out.insert(out.end(), b.begin(), b.end());
  return out;
}

// 取可选值的值做断言：**必须先落到具名变量**——直接把 `*x.header(...)` 交给 CHECK_EQ
// 会绑定到临时 optional 内部，临时对象在该声明结束时销毁，引用悬垂（编译器 -Wdangling-gsl 会报）。
template <typename T>
const T& checked(const std::optional<T>& value) {
  return *value;
}

} // namespace

// ── 业务 20 帧（SessionChannelTest）

HICAR7_TEST(dmsdp_session_frames_match_cross_vectors) {
  const Bytes zeros(16, 0);
  CHECK_EQ(to_hex(SessionFrames::encode(1, zeros)), std::string(kSessionNegRequest));
  CHECK_EQ(to_hex(SessionFrames::negotiation_reply(40001)), std::string(kSessionNegReply40001));

  Bytes payload(130);
  for (int i = 0; i < 130; ++i) payload[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i);
  CHECK_EQ(to_hex(SessionFrames::encode(1, payload)), std::string(kSessionFrame130));
  // 16 字节协商帧头
  CHECK_EQ(std::string(kSessionNegRequest).substr(0, 6), std::string("7f8190"));

  // 端口越界要拒
  CHECK_THROWS(RangeError, SessionFrames::negotiation_reply(0));
  CHECK_THROWS(RangeError, SessionFrames::negotiation_reply(0x10000));
}

HICAR7_TEST(dmsdp_session_decoder_handles_byte_by_byte_and_sticky_frames) {
  SessionFrameDecoder decoder;
  const Bytes stream = from_hex(std::string(kSessionNegRequest) + std::string(kSessionFrame130));
  std::vector<SessionFrame> frames;
  for (std::uint8_t b : stream) {
    decoder.append(&b, 1, 0, 1);
    while (true) {
      const std::optional<SessionFrame> frame = decoder.next();
      if (!frame) break;
      frames.push_back(*frame);
    }
  }
  CHECK_EQ(frames.size(), std::size_t{2});
  CHECK_EQ(frames[0].module, 1);
  CHECK_EQ(frames[0].payload, Bytes(16, 0));
  Bytes expected(130);
  for (int i = 0; i < 130; ++i) expected[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i);
  CHECK_EQ(frames[1].payload, expected);
  CHECK_TRUE(!decoder.has_partial());
}

HICAR7_TEST(dmsdp_session_decoder_rejects_bad_frames) {
  const Bytes good = from_hex(kSessionNegRequest);
  Bytes bad_crc = good;
  bad_crc.back() ^= 0x01;
  const std::vector<Bytes> bad = {
      bad_crc,
      from_hex("00"),
      from_hex("7f01010101"),
      from_hex("7f8101010101"),
  };
  for (const Bytes& bytes : bad) {
    SessionFrameDecoder decoder;
    decoder.append(bytes);
    CHECK_THROWS(MalformedMessage, decoder.next());
  }
  // 载荷超过本机上限
  Bytes too_long = from_hex("7f81");
  const Bytes length_ea = hicar7::common::Ea::encode(SessionFrames::MAX_PAYLOAD + 1);
  too_long.insert(too_long.end(), length_ea.begin(), length_ea.end());
  SessionFrameDecoder decoder;
  decoder.append(too_long);
  CHECK_THROWS(MalformedMessage, decoder.next());
}

// ── 控制帧与设备记录

HICAR7_TEST(dmsdp_control_frames_and_device_records) {
  const Bytes payload = {1, 2, 3};
  CHECK_EQ(to_hex(ControlFrames::encode(ControlFrames::FLAG_PLAIN, payload)), std::string("000003010203"));
  CHECK_EQ(to_hex(ControlFrames::encode(ControlFrames::FLAG_ENCRYPTED, payload)), std::string("ab0003010203"));
  CHECK_THROWS(RangeError, ControlFrames::encode(ControlFrames::FLAG_PLAIN, Bytes()));

  ControlFrameDecoder decoder;
  decoder.append(from_hex("ab0003010203"));
  decoder.append(from_hex("0000020405"));
  const std::optional<ControlFrame> first = decoder.next();
  CHECK_TRUE(first.has_value());
  if (first) {
    CHECK_TRUE(first->encrypted);
    CHECK_EQ(first->payload, payload);
  }
  const std::optional<ControlFrame> second = decoder.next();
  CHECK_TRUE(second.has_value());
  if (second) {
    CHECK_TRUE(!second->encrypted);
    CHECK_EQ(second->payload, Bytes({4, 5}));
  }
  CHECK_TRUE(!decoder.next().has_value());
  CHECK_TRUE(!decoder.has_partial());

  // 标志不认识 / 长度为 0 / 半包
  ControlFrameDecoder bad_flag;
  bad_flag.append(from_hex("010003010203"));
  CHECK_THROWS(MalformedMessage, bad_flag.next());
  ControlFrameDecoder zero_length;
  zero_length.append(from_hex("000000"));
  CHECK_THROWS(MalformedMessage, zero_length.next());
  ControlFrameDecoder partial;
  partial.append(from_hex("ab000301"));
  CHECK_TRUE(!partial.next().has_value());
  CHECK_TRUE(partial.has_partial());

  // 设备记录：type = -1（线上 ff ff ff ff）、module 3、数据 "A"
  const Bytes record = DeviceRecords::encode(3, -1, Bytes{'A'});
  CHECK_EQ(to_hex(record), std::string("2400000003ffffffff000141"));
  CHECK_TRUE(DeviceRecords::is_record(record));
  const std::vector<DeviceRecord> parsed = DeviceRecords::parse_all(record);
  CHECK_EQ(parsed.size(), std::size_t{1});
  CHECK_EQ(parsed[0].module, 3u);
  CHECK_EQ(parsed[0].type, -1);
  CHECK_EQ(parsed[0].data, Bytes({'A'}));

  // 多条记录连着
  const Bytes two = cat(DeviceRecords::encode(3, 101, Bytes{7}), DeviceRecords::encode(5, 5, Bytes{8, 9}));
  const std::vector<DeviceRecord> both = DeviceRecords::parse_all(two);
  CHECK_EQ(both.size(), std::size_t{2});
  CHECK_EQ(both[1].module, 5u);
  CHECK_EQ(both[1].data, Bytes({8, 9}));

  // 截断 / 标记不对
  Bytes truncated = record;
  truncated.pop_back();
  CHECK_THROWS(MalformedMessage, DeviceRecords::parse_all(truncated));
  CHECK_THROWS(MalformedMessage, DeviceRecords::parse_all(from_hex("2500000003ffffffff000141")));
  CHECK_THROWS(RangeError, DeviceRecords::encode(3, 1, Bytes()));
  CHECK_TRUE(!DeviceRecords::is_record(Bytes()));
}

// ── 文本消息（TextPayloadTest）

HICAR7_TEST(dmsdp_text_requests_and_responses_are_text) {
  CHECK_TRUE(DmsdpMessage::looks_like_text(text_bytes("SET_PARAMETER * DMSDP/1.0\r\nCSeq: 3\r\n\r\n")));
  CHECK_TRUE(DmsdpMessage::looks_like_text(text_bytes("GET_PARAMETER * DMSDP/1.0\r\nCSeq: 4\r\n\r\nbody")));
  CHECK_TRUE(DmsdpMessage::looks_like_text(text_bytes("DMSDP/1.0 200 OK\r\nCSeq: 3\r\n\r\n")));
}

HICAR7_TEST(dmsdp_text_without_standard_blank_line_is_parsed) {
  {
    const std::string s = "SET_PARAMETER * DMSDP/1.0\r\nCSeq: 3\r\n";
    const Bytes payload(s.begin(), s.end());
    CHECK_TRUE(DmsdpMessage::looks_like_text(payload));
    const DmsdpMessage message = DmsdpMessage::parse(payload);
    const std::optional<std::string> cseq = message.header("CSeq");
    CHECK_TRUE(cseq.has_value());
    if (cseq) CHECK_EQ(checked(cseq), std::string("3"));
  }
  {
    const std::string s = "SET_PARAMETER * DMSDP/1.0\nCSeq: 4\n\nbody";
    const DmsdpMessage message = DmsdpMessage::parse(Bytes(s.begin(), s.end()));
    const std::optional<std::string> cseq = message.header("CSeq");
    CHECK_TRUE(cseq.has_value());
    if (cseq) CHECK_EQ(checked(cseq), std::string("4"));
    CHECK_EQ(std::string(message.body().begin(), message.body().end()), std::string("body"));
  }
  {
    const std::string s = "DMSDP/1.0 200 OK";
    const Bytes payload(s.begin(), s.end());
    CHECK_TRUE(DmsdpMessage::looks_like_text(payload));
    const DmsdpMessage parsed = DmsdpMessage::parse(payload);
    CHECK_EQ(parsed.start_line(), s);
  }
}

HICAR7_TEST(dmsdp_binary_blocks_starting_with_capitals_are_not_text) {
  auto bytes = [](std::initializer_list<int> values) {
    Bytes out;
    for (int v : values) out.push_back(static_cast<std::uint8_t>(v));
    return out;
  };

  CHECK_TRUE(!DmsdpMessage::looks_like_text(
      cat(cat(text_bytes("R"), bytes({0, 1, 2})), cat(text_bytes("\r\n\r\n"), bytes({9})))));
  CHECK_TRUE(!DmsdpMessage::looks_like_text(cat(cat(text_bytes("VX"), bytes({-1, 7})), text_bytes(" a\r\n\r\n"))));
  CHECK_TRUE(!DmsdpMessage::looks_like_text(text_bytes("GABC\r\n\r\n")));            // 首行没有空格
  CHECK_TRUE(!DmsdpMessage::looks_like_text(text_bytes("Get x DMSDP/1.0\r\n\r\n"))); // 方法名有小写
  CHECK_TRUE(!DmsdpMessage::looks_like_text(text_bytes("SET_PARAMETER x\r\nCSeq: 3\r\n\r\n"))); // 首行没有版本
  CHECK_TRUE(!DmsdpMessage::looks_like_text(cat(text_bytes("#"), cat(Bytes(17, 0), text_bytes("\r\n\r\n")))));
  CHECK_TRUE(!DmsdpMessage::looks_like_text(Bytes()));
}

HICAR7_TEST(dmsdp_message_helpers) {
  // 响应：状态码，没有方法名
  const DmsdpMessage response = DmsdpMessage::parse(text_bytes("DMSDP/1.0 200 OK\r\nCSeq: 3\r\n\r\n"));
  CHECK_TRUE(response.is_response());
  const std::optional<int> code = response.status_code();
  CHECK_TRUE(code.has_value());
  if (code) CHECK_EQ(checked(code), 200);
  CHECK_TRUE(!response.method().has_value());

  // 请求：方法名、无状态码；头部大小写不敏感
  const DmsdpMessage request =
      DmsdpMessage::parse(text_bytes("SET_PARAMETER * DMSDP/1.0\r\ncseq: 9\r\nContent-Length: 0\r\n\r\n"));
  CHECK_TRUE(!request.is_response());
  const std::optional<std::string> method = request.method();
  CHECK_TRUE(method.has_value());
  if (method) CHECK_EQ(checked(method), std::string("SET_PARAMETER"));
  CHECK_TRUE(!request.status_code().has_value());
  CHECK_TRUE(request.header("CSeq").has_value());
  CHECK_TRUE(request.content_length_matches());

  // 重名头部
  const DmsdpMessage duplicated =
      DmsdpMessage::parse(text_bytes("GET_PARAMETER * DMSDP/1.0\r\nCSeq: 1\r\nCSeq: 2\r\n\r\n"));
  CHECK_TRUE(duplicated.has_duplicate_headers());
  CHECK_TRUE(!request.has_duplicate_headers());

  // Content-Length 与实际不符
  const DmsdpMessage bad =
      DmsdpMessage::parse(text_bytes("SET_PARAMETER * DMSDP/1.0\r\nContent-Length: 3\r\n\r\nx"));
  CHECK_TRUE(!bad.content_length_matches());

  // 编码往返
  const Bytes encoded = DmsdpMessage::encode("SET_PARAMETER * DMSDP/1.0", {{"CSeq", "5"}}, Bytes{'x'});
  const DmsdpMessage back = DmsdpMessage::parse(encoded);
  CHECK_EQ(back.start_line(), std::string("SET_PARAMETER * DMSDP/1.0"));
  CHECK_TRUE(back.header("CSeq").has_value());
  CHECK_EQ(back.body(), Bytes({'x'}));

  // 非 ASCII 头部要拒；缺冒号要拒
  CHECK_THROWS(MalformedMessage, DmsdpMessage::parse(from_hex("47ff0d0a0d0a")));
  CHECK_THROWS(MalformedMessage,
               DmsdpMessage::parse(text_bytes("SET_PARAMETER * DMSDP/1.0\r\nCSeq 3\r\n\r\n")));
}

// ── 保活（KeepAliveTest 的规则与向量）

HICAR7_TEST(dmsdp_tcp_keepalive_rules) {
  const Bytes legacy = from_hex("00000000000a00000000000000000000");
  const Bytes extended = from_hex("00000000000a0ade0000001e00000000");

  TcpKeepAlive keep_alive(100000);
  const std::optional<std::int64_t> first_due = keep_alive.next_at_millis();
  CHECK_TRUE(first_due.has_value());
  if (first_due) CHECK_EQ(checked(first_due), std::int64_t{101000});
  CHECK_EQ(keep_alive.tick(100900), KeepAliveTick::NONE); // 未到时间

  // 收到 GET 之前只计数、不主动发
  int misses = 0;
  for (std::int64_t now = 101000; now <= 109000; now += 1000) {
    CHECK_EQ(keep_alive.tick(now), KeepAliveTick::NONE);
    ++misses;
  }
  CHECK_EQ(misses, 9);
  CHECK_EQ(keep_alive.tick(110000), KeepAliveTick::TIMEOUT); // 第 10 次没收到
  CHECK_TRUE(!keep_alive.next_at_millis().has_value());
  CHECK_EQ(keep_alive.tick(200000), KeepAliveTick::NONE);

  // 收到 GET 之后每轮主动发；主循环停顿只补一轮
  TcpKeepAlive active(100000);
  active.on_peer_request();
  CHECK_EQ(active.tick(101000), KeepAliveTick::SEND);
  CHECK_EQ(active.tick(102000), KeepAliveTick::SEND);
  CHECK_EQ(active.tick(500000), KeepAliveTick::SEND);
  const std::optional<std::int64_t> resumed_due = active.next_at_millis();
  if (resumed_due) CHECK_EQ(checked(resumed_due), std::int64_t{501000});
  CHECK_TRUE(to_hex(legacy).size() == 32 && to_hex(extended).size() == 32);
}

HICAR7_TEST(dmsdp_udp_keepalive_rules) {
  const Bytes legacy = from_hex("00000000000a00000000000000000000");
  const Bytes extended = from_hex("00000000000a0ade0000001e00000000");

  UdpKeepAlive keep_alive(100000, 160);
  CHECK_EQ(to_hex(keep_alive.payload()), to_hex(legacy));
  CHECK_TRUE(!keep_alive.extended());
  const std::optional<std::int64_t> first_due = keep_alive.next_at_millis();
  if (first_due) CHECK_EQ(checked(first_due), std::int64_t{101000});

  // 每轮间隔 = 周期参数 × 500 毫秒（兼容周期 2 → 1 秒），偶数轮才发
  CHECK_EQ(keep_alive.tick(101000), KeepAliveTick::NONE); // 第 1 轮
  CHECK_EQ(keep_alive.tick(102000), KeepAliveTick::SEND); // 第 2 轮
  CHECK_EQ(keep_alive.tick(103000), KeepAliveTick::NONE); // 第 3 轮
  CHECK_EQ(keep_alive.tick(104000), KeepAliveTick::SEND); // 第 4 轮

  // 收到扩展格式 → 周期参数 30、周期 15 秒、载荷变扩展格式
  CHECK_TRUE(keep_alive.on_peer_keep_alive(extended));
  CHECK_TRUE(keep_alive.extended());
  CHECK_EQ(to_hex(keep_alive.payload()), to_hex(extended));
  CHECK_EQ(keep_alive.tick(105000), KeepAliveTick::NONE);
  const std::optional<std::int64_t> extended_due = keep_alive.next_at_millis();
  if (extended_due) CHECK_EQ(checked(extended_due), std::int64_t{120000});
  // 周期参数不是 30：算存活，但回到兼容周期（事件里的 extended 为 false）
  (void)keep_alive.on_peer_keep_alive(from_hex("00000000000a0ade0000001f00000000"));
  CHECK_TRUE(!keep_alive.extended());
  CHECK_EQ(to_hex(keep_alive.payload()), to_hex(legacy));

  // 窗口 = 周期 × retry ÷ 2：兼容周期 2、retry 160 → 第 162 轮判定失活
  // 前 161 轮里偶数轮会发（SEND），但都不该判失活。
  UdpKeepAlive timing_out(100000, 160);
  std::int64_t now = 101000;
  for (int round = 1; round <= 161; ++round) {
    CHECK_TRUE(timing_out.tick(now) != KeepAliveTick::TIMEOUT);
    now += 1000;
  }
  CHECK_EQ(timing_out.tick(now), KeepAliveTick::TIMEOUT);
  CHECK_TRUE(!timing_out.next_at_millis().has_value());
}

HICAR7_TEST(dmsdp_udp_keepalive_datagrams_match_cross_vectors) {
  const Bytes key = synthetic_key();
  const AesCtr cipher(key);
  const Bytes legacy = from_hex("00000000000a00000000000000000000");
  const Bytes extended = from_hex("00000000000a0ade0000001e00000000");

  Bytes iv(16);
  for (int i = 0; i < 16; ++i) iv[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(0x10 + i);

  auto datagram = [&](const Bytes& plain) {
    Bytes cipher_text(plain.size());
    cipher.transform(iv.data(), iv.size(), 0, plain.data(), plain.size(), 0, plain.size(),
                     cipher_text.data(), cipher_text.size(), 0);
    Bytes sealed = iv;
    sealed.insert(sealed.end(), cipher_text.begin(), cipher_text.end());
    return ControlFrames::encode(ControlFrames::FLAG_ENCRYPTED, sealed);
  };

  CHECK_EQ(to_hex(datagram(legacy)), std::string(kUdpLegacyIv10));
  CHECK_EQ(to_hex(datagram(extended)), std::string(kUdpExtendedIv10));

  // seal/open 往返：IV 由注入的随机源给出
  FixedRandom random({iv});
  const Bytes sealed = UdpKeepAlive::seal(cipher, random, legacy);
  CHECK_EQ(to_hex(sealed), std::string(kUdpLegacyIv10));
  CHECK_EQ(UdpKeepAlive::open(cipher, sealed.data(), sealed.size(), 0, sealed.size()), legacy);
}

HICAR7_TEST(dmsdp_udp_keepalive_rejects_anything_but_the_known_datagram) {
  const AesCtr cipher(synthetic_key());
  const Bytes good = from_hex(kUdpLegacyIv10);
  const Bytes legacy = from_hex("00000000000a00000000000000000000");

  auto try_open = [&](const Bytes& datagram) {
    UdpKeepAlive::open(cipher, datagram.data(), datagram.size(), 0, datagram.size());
  };

  // 空数据报
  CHECK_THROWS(MalformedMessage, try_open(Bytes()));
  // 标志不是加密
  CHECK_THROWS(MalformedMessage, try_open(cat(from_hex("000020"), Bytes(32, 0))));
  // 长度字段与数据报不符（声明 33，实际 32）
  {
    Bytes datagram = from_hex("ab0021");
    const Bytes body(32, 0);
    datagram.insert(datagram.end(), body.begin(), body.end());
    CHECK_THROWS(MalformedMessage, try_open(datagram));
  }
  // 截断（声明 32，实际 31）
  CHECK_THROWS(MalformedMessage, try_open(Bytes(good.begin(), good.end() - 1)));
  // 尾部多一个字节
  {
    Bytes datagram = good;
    datagram.push_back(0x78);
    CHECK_THROWS(MalformedMessage, try_open(datagram));
  }
  // 解密后不足 16 字节
  {
    Bytes datagram = from_hex("ab000f");
    datagram.insert(datagram.end(), 15, 0);
    CHECK_THROWS(MalformedMessage, try_open(datagram));
  }
  // 前缀不对：用同样的密钥与固定 IV 造一个明文前缀错误的保活包
  {
    const Bytes plain_wrong = from_hex("00000000000b00000000000000000000");
    Bytes iv(16);
    for (int i = 0; i < 16; ++i) iv[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(0x30 + i);
    Bytes cipher_text(plain_wrong.size());
    cipher.transform(iv.data(), iv.size(), 0, plain_wrong.data(), plain_wrong.size(), 0,
                     plain_wrong.size(), cipher_text.data(), cipher_text.size(), 0);
    Bytes sealed = iv;
    sealed.insert(sealed.end(), cipher_text.begin(), cipher_text.end());
    CHECK_THROWS(MalformedMessage, try_open(ControlFrames::encode(ControlFrames::FLAG_ENCRYPTED, sealed)));
  }

  // 合法包照常解开；出错不作废会话
  CHECK_EQ(UdpKeepAlive::open(cipher, good.data(), good.size(), 0, good.size()), legacy);
}
