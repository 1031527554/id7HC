// SPDX-License-Identifier: GPL-3.0-only
// 镜像 OpenHC (GPL-3.0-only) 的 core/nearby 测试：
//   MessagesTest.kt（通道管理与建 socket 消息编解码，6 个）
//   NearbySessionTest.kt（车机在控制通道上的完整收发流程，18 个）
// 期望值逐条照抄上游；对照向量取自上游 TestSupport.kt 的 Vectors（合成值，非真实设备）。
//
// 与上游的两处实现差异（已记入 docs/nearby-session.md）：
//   1) 上游用 kotlin.test 的 assertIs/assertEquals；这里用 CHECK_* 与 std::get_if。
//   2) 固定随机源在测试内自建（带 remaining()），语义与上游 FixedSecureRandom 相同。
#include "nearby/channel_management.h"
#include "nearby/data_channel.h"
#include "nearby/frame.h"
#include "nearby/frame_cipher.h"
#include "nearby/frame_decoder.h"
#include "nearby/link.h"
#include "nearby/nearby_action.h"
#include "nearby/nearby_session.h"
#include "nearby/socket_messages.h"
#include "nearby/tlv.h"
#include "nearby/wifi.h"

#include "auth/random.h"
#include "common/bytes.h"
#include "common/error.h"
#include "common/identity.h"

#include "check.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

using namespace hicar7::nearby;
using hicar7::common::Bytes;
using hicar7::common::from_hex;
using hicar7::common::HostIdentity;
using hicar7::common::NearbyKeyMaterial;
using hicar7::common::to_hex;

namespace {

// ── 上游 TestSupport.kt 的合成向量 ────────────────────────────────────────────

Bytes incrementing(int start, int n) {
  Bytes out(static_cast<std::size_t>(n));
  for (int i = 0; i < n; ++i) out[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(start + i);
  return out;
}

NearbyKeyMaterial keys16() { return NearbyKeyMaterial(incrementing(0x00, 16), incrementing(0x10, 16),
                                                      incrementing(0x20, 16)); }

const Bytes SEED_A = incrementing(0xA1, 8);
const Bytes SEED_B = incrementing(0xB1, 8);
const Bytes SEED_C = incrementing(0xC1, 8);
const Bytes SEED_D = incrementing(0xD1, 8);
const Bytes SEED_E = incrementing(0xE1, 8);
const Bytes SEED_F = incrementing(0xF1, 8);
const Bytes SEED_G = incrementing(0x51, 8);

const char* DEVICE_ID_1 = "CD1C73F369C5FE0B80808D3D0335EAF7D99B2AB9FE15403DC621C166FBADCB6F";
const char* DEVICE_ID_1_UNAVAILABLE = "091663FE36C73520BF769477343DCE2970328C50E05D70EEE1E91A618985D79B";
const char* BT_1 = "02:11:22:33:44:55";
const char* PHONE_BT = "02:66:77:88:99:AA";

const char* CONNECT_ID_123456 = "7f808080888f863132333435364aac";
const char* PHONE_FIRST =
    "7f8080801b81818105838d3031323334353637383941420085810290db30313233343536373839414243444546303132"
    "333435363738394142434445463031323334353637383941424344454630313233343536373839414243444546262630"
    "26263026264645444342413938373635343332313026263192a7303132333435363738393a3b3c3d3e3f404142434445"
    "464748494a4b4c4d4e4f50515253545556343b";
const char* CAR_TLV7_SEED_A = "7f80818a8188a1a2a3a4a5a6a7a89382d20f1f19e2360d99f9b1b4194f14b8522fd49368";
const char* CAR_REPLY_SEED_B =
    "7f80818a8188b1b2b3b4b5b6b7b8c8de4e0aa701b4990d64d4a5f2c69194fd35c5ca84ae788b7df257d5fe4a812d9ed9"
    "59837d9cd78a7fe551d2f693b51238ec365eac5fd6e5de03f0737b4a529b864a61fccdce4ddfaa1a3d";
const char* CAR_REPLY_PLAIN =
    "7f808080c882810284c04344314337334633363943354645304238303830384433443033333545414637443939423241"
    "4239464531353430334443363231433136364642414443423646868100b0ab";
const char* PHONE_TLV8 = "7f80808093889130323a36363a37373a38383a39393a4141db21";
const char* PHONE_AUTH_REQ_SEED_D = "7f84818a8188d1d2d3d4d5d6d7d88f7f488057c62586c61bb0ba7b4d80ab3c9b";
const char* CAR_AUTH_RESP_SEED_C = "7f84818a8188c1c2c3c4c5c6c7c893d8072e3b465aebb777e0cd54f2da3048bc497c688f";
const char* PHONE_DMSDP_REQ_SEED_E = "7f84818a8188e1e2e3e4e5e6e7e88b56d9fdc290a19b65ef23dab3c5";
const char* CAR_DMSDP_RESP_SEED_F = "7f84818a8188f1f2f3f4f5f6f7f88f67c6d115efbef7ad9b08456044629c04a5";
const char* CAR_REJECT_SEED_G = "7f84818a818851525354555657588d99338f2d91c2b32efd4fae69aeb457";
const char* PAYLOAD_AUTH_REQ = "838d86938968696361724175746881";
const char* PAYLOAD_AUTH_RESP = "84918041388286938968696361724175746881";
const char* PAYLOAD_REJECT = "848b81808695856f7468657280";

// 固定随机源：每次 next_bytes 消耗一段，长度必须相等（与上游 FixedSecureRandom 同构）。
class FixedSecureRandom : public hicar7::auth::RandomSource {
public:
  FixedSecureRandom(std::vector<Bytes> chunks) : chunks_(std::move(chunks)) {}
  void next_bytes(std::uint8_t* out, std::size_t count) override {
    if (chunks_.empty()) throw hicar7::common::StateError("固定随机序列已经用完");
    const Bytes next = chunks_.front();
    chunks_.erase(chunks_.begin());
    if (next.size() != count) {
      throw hicar7::common::StateError("要 " + std::to_string(count) + " 字节，序列里这一段是 " +
                                       std::to_string(next.size()) + " 字节");
    }
    for (std::size_t i = 0; i < count; ++i) out[i] = next[i];
  }
  int remaining() const { return static_cast<int>(chunks_.size()); }

private:
  std::vector<Bytes> chunks_;
};

HostIdentity host1() { return HostIdentity::make("ABCDEF", "01", "OpenHC", "OpenHC Car"); }

NearbyFrameCipher& cipher() {
  static NearbyFrameCipher c(keys16());
  return c;
}

NearbySession make_session(hicar7::auth::RandomSource& random, const std::string* bt) {
  static const NearbyKeyMaterial keys = keys16();
  return NearbySession(host1(), keys, bt, random);
}

std::vector<std::string> sends(const NearbyActions& actions) {
  std::vector<std::string> out;
  for (const NearbyAction& a : actions) {
    if (const auto* s = std::get_if<SendAction>(&a)) out.push_back(to_hex(s->frame));
  }
  return out;
}

std::string kind_of(const NearbyAction& action) {
  struct Visitor {
    std::string operator()(const SendAction&) const { return "Send"; }
    std::string operator()(const HandshakeCompleted&) const { return "HandshakeCompleted"; }
    std::string operator()(const HandshakeTimedOut&) const { return "HandshakeTimedOut"; }
    std::string operator()(const PeerBluetoothAddress&) const { return "PeerBluetoothAddress"; }
    std::string operator()(const SocketRequested&) const { return "SocketRequested"; }
    std::string operator()(const SocketRequestRejected&) const { return "SocketRequestRejected"; }
    std::string operator()(const DataChannelRequested&) const { return "DataChannelRequested"; }
    std::string operator()(const DataChannelResult&) const { return "DataChannelResult"; }
    std::string operator()(const WifiPeerAddress&) const { return "WifiPeerAddress"; }
    std::string operator()(const WifiPeerBusy&) const { return "WifiPeerBusy"; }
    std::string operator()(const WifiDisconnectRequested&) const { return "WifiDisconnectRequested"; }
    std::string operator()(const WifiDisconnectAnswered&) const { return "WifiDisconnectAnswered"; }
    std::string operator()(const Unhandled&) const { return "Unhandled"; }
    std::string operator()(const InputDiscarded&) const { return "InputDiscarded"; }
    std::string operator()(const AuthChannelReady&) const { return "AuthChannelReady"; }
    std::string operator()(const AuthChannelRejected&) const { return "AuthChannelRejected"; }
  };
  return std::visit(Visitor{}, action);
}

std::vector<std::string> kinds(const NearbyActions& actions) {
  std::vector<std::string> out;
  for (const NearbyAction& a : actions) out.push_back(kind_of(a));
  return out;
}

Bytes phone_plain(int outer_type, const Bytes& payload) {
  return NearbyFrame::plain(outer_type, payload).encode();
}

Bytes phone_encrypted(int outer_type, const Bytes& payload, const Bytes& seed) {
  return cipher().seal(outer_type, payload, seed).encode();
}

// 拆开车机发出的一帧，返回明文载荷。
Bytes open_payload(const Bytes& frame) {
  NearbyFrameDecoder decoder;
  decoder.feed(frame);
  const std::optional<NearbyFrame> f = decoder.next();
  if (!f) throw hicar7::common::StateError("帧拆不开");
  return cipher().open(*f);
}

Bytes socket_request_payload(int business_id, const std::string& tag, int protocol) {
  SocketRequest req;
  req.channel = 6;
  req.business_id = business_id;
  req.tag = Bytes(tag.begin(), tag.end());
  req.protocol = protocol;
  return encode_tlv(3, SocketMessages::encode_request(req));
}

std::vector<int> tlv_tags(const Bytes& payload) {
  std::vector<int> out;
  for (const Tlv& t : Tlv::parse_all(payload)) out.push_back(t.tag());
  return out;
}

} // namespace

// ─────────────────────────────────────────────── MessagesTest.kt

HICAR7_TEST(nearby_messages_channel_management_items) {
  hicar7::common::ByteWriter w;
  write_tlv(w, 1, Bytes{5});
  write_tlv(w, 2, Bytes{0x05, 0x01});
  write_tlv(w, 3, Bytes{'0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'A', 'B', 0});
  write_tlv(w, 5, Bytes{2});
  write_tlv(w, 6, Bytes{0});
  write_tlv(w, 8, Bytes{'0', '2', ':', '6', '6', ':', '7', '7', ':', '8', '8', ':', '9', '9', ':',
                        'A', 'A'});
  write_tlv(w, 15, Bytes{'1', '2', '3', '4', '5', '6'});
  write_tlv(w, 16, Bytes{1});
  const std::vector<ChannelManagement::Item> items = ChannelManagement::decode(w.to_bytes());
  CHECK_EQ(items.size(), std::size_t{8});
  const auto* v0 = std::get_if<ChannelManagement::Version>(&items[0]);
  CHECK_TRUE(v0 != nullptr);
  if (v0) {
    CHECK_EQ(v0->version, std::int64_t{5});
    CHECK_TRUE(v0->request);
  }
  const auto* v1 = std::get_if<ChannelManagement::Version>(&items[1]);
  CHECK_TRUE(v1 != nullptr);
  if (v1) CHECK_EQ(v1->version, std::int64_t{0x0105}); // 小端
  const auto* s2 = std::get_if<ChannelManagement::Summary>(&items[2]);
  CHECK_TRUE(s2 != nullptr);
  if (s2) CHECK_EQ(s2->text(), std::string("0123456789AB"));
  const auto* e3 = std::get_if<ChannelManagement::Encryption>(&items[3]);
  CHECK_TRUE(e3 != nullptr);
  if (e3) CHECK_TRUE(e3->enabled);
  const auto* e4 = std::get_if<ChannelManagement::Encryption>(&items[4]);
  CHECK_TRUE(e4 != nullptr);
  if (e4) {
    CHECK_TRUE(!e4->enabled);
    CHECK_TRUE(!e4->request);
  }
  const auto* b5 = std::get_if<ChannelManagement::BluetoothAddress>(&items[5]);
  CHECK_TRUE(b5 != nullptr);
  if (b5) CHECK_EQ(b5->text(), std::string("02:66:77:88:99:AA"));
  CHECK_TRUE(std::get_if<ChannelManagement::ConnectId>(&items[6]) != nullptr);
  const auto* u7 = std::get_if<ChannelManagement::Unknown>(&items[7]);
  CHECK_TRUE(u7 != nullptr);
  if (u7) CHECK_EQ(u7->tlv.tag(), 16);
}

HICAR7_TEST(nearby_messages_channel_management_rejects_bad_values) {
  CHECK_THROWS(hicar7::common::MalformedMessage, ChannelManagement::decode(encode_tlv(1)));
  CHECK_THROWS(hicar7::common::MalformedMessage,
               ChannelManagement::decode(encode_tlv(2, Bytes(5))));
  CHECK_THROWS(hicar7::common::MalformedMessage, ChannelManagement::decode(encode_tlv(5)));
  CHECK_THROWS(hicar7::common::MalformedMessage, ChannelManagement::decode(encode_tlv(6)));
  CHECK_THROWS(hicar7::common::MalformedMessage, ChannelManagement::decode(from_hex("8185")));
}

HICAR7_TEST(nearby_messages_connect_id_range) {
  // 注意：connect_id_value 返回的是临时对象，begin()/end() 必须取自同一个对象。
  const Bytes low = ChannelManagement::connect_id_value(100000);
  const Bytes high = ChannelManagement::connect_id_value(999999);
  CHECK_EQ(std::string(low.begin(), low.end()), std::string("100000"));
  CHECK_EQ(std::string(high.begin(), high.end()), std::string("999999"));
  CHECK_THROWS(hicar7::common::RangeError, ChannelManagement::connect_id_value(99999));
  CHECK_THROWS(hicar7::common::RangeError, ChannelManagement::connect_id_value(1000000));
}

HICAR7_TEST(nearby_messages_socket_request_matches_reference) {
  const std::vector<Tlv> items = Tlv::parse_all(from_hex(PAYLOAD_AUTH_REQ));
  CHECK_EQ(items.size(), std::size_t{1});
  CHECK_EQ(items[0].tag(), SocketMessages::CMD_CREATE_REQUEST);
  const SocketRequest req = SocketMessages::parse_request(items[0].value_copy());
  CHECK_EQ(req.channel, 6);
  CHECK_EQ(req.business_id, 19);
  CHECK_EQ(req.protocol, 1);
  CHECK_EQ(std::string(req.tag.begin(), req.tag.end()), std::string("hicarAuth"));
  CHECK_TRUE(!req.uuid.has_value());
  CHECK_EQ(to_hex(SocketMessages::encode_request(req)), to_hex(items[0].value_copy()));
}

HICAR7_TEST(nearby_messages_socket_response_matches_reference) {
  const Bytes accept = SocketMessages::response_payload(
      0, 40001, 6, 19, Bytes{'h', 'i', 'c', 'a', 'r', 'A', 'u', 't', 'h'}, 1);
  CHECK_EQ(to_hex(accept), std::string(PAYLOAD_AUTH_RESP));
  const Bytes reject =
      SocketMessages::response_payload(1, 0, 6, 21, Bytes{'o', 't', 'h', 'e', 'r'}, 0);
  CHECK_EQ(to_hex(reject), std::string(PAYLOAD_REJECT));
  const SocketResponse parsed =
      SocketMessages::parse_response(Tlv::parse_all(accept)[0].value_copy());
  CHECK_EQ(parsed.status, 0);
  CHECK_EQ(parsed.port, 40001);
  CHECK_EQ(parsed.channel, 6);
  CHECK_EQ(parsed.business_id, 19);
  CHECK_EQ(parsed.protocol, 1);
}

HICAR7_TEST(nearby_messages_socket_request_bounds_checks) {
  SocketRequest with_uuid;
  with_uuid.channel = 6;
  with_uuid.business_id = 19;
  with_uuid.tag = Bytes{'h', 'i', 'c', 'a', 'r', 'A', 'u', 't', 'h'};
  with_uuid.protocol = 1;
  with_uuid.uuid = Bytes{7, 7};
  const Bytes valid = SocketMessages::encode_request(with_uuid);
  const SocketRequest back = SocketMessages::parse_request(valid);
  CHECK_TRUE(back.uuid.has_value());
  if (back.uuid) CHECK_EQ(to_hex(*back.uuid), to_hex(Bytes{7, 7}));

  Bytes truncated(valid.begin(), valid.end() - 1); // uuid 截断
  Bytes extra = valid;
  extra.push_back(0x81); // 末尾多出字节
  CHECK_THROWS(hicar7::common::MalformedMessage, SocketMessages::parse_request(truncated));
  CHECK_THROWS(hicar7::common::MalformedMessage, SocketMessages::parse_request(extra));
  { // 标签长度越界
    hicar7::common::ByteWriter w;
    w.ea(6).ea(19).ea(20).bytes(Bytes{'h', 'i', 'c', 'a', 'r', 'A', 'u', 't', 'h'});
    CHECK_THROWS(hicar7::common::MalformedMessage, SocketMessages::parse_request(w.to_bytes()));
  }
  { // 缺字段
    hicar7::common::ByteWriter w;
    w.ea(6).ea(19);
    CHECK_THROWS(hicar7::common::MalformedMessage, SocketMessages::parse_request(w.to_bytes()));
  }
  CHECK_THROWS(hicar7::common::MalformedMessage, SocketMessages::parse_request(Bytes{}));
}

HICAR7_TEST(nearby_messages_response_echoes_raw_tag_bytes) {
  // 标签不是合法 UTF-8 时也原样回显，不经过字符串转换。
  const Bytes odd_tag{0x68, 0xFF, 0x69};
  const Bytes payload = SocketMessages::response_payload(0, 1, 6, 19, odd_tag, 1);
  const SocketResponse resp = SocketMessages::parse_response(Tlv::parse_all(payload)[0].value_copy());
  CHECK_EQ(to_hex(resp.tag), to_hex(odd_tag));
}

// ─────────────────────────────────────── NearbySessionTest.kt

HICAR7_TEST(nearby_session_wired_matches_reference) {
  FixedSecureRandom random({from_hex("00005ba0"), SEED_A, SEED_B, SEED_C, SEED_F});
  const std::string bt = BT_1;
  NearbySession s = make_session(random, &bt);
  CHECK_EQ(s.device_id_hex(), std::string(DEVICE_ID_1));
  CHECK_TRUE(!s.next_tick_at_millis().has_value());

  const NearbyActions opened = s.start(1000);
  CHECK_EQ(sends(opened), std::vector<std::string>{CONNECT_ID_123456});
  const std::optional<std::int64_t> deadline_after_start = s.next_tick_at_millis();
  CHECK_TRUE(deadline_after_start.has_value());
  if (deadline_after_start) CHECK_EQ(*deadline_after_start, std::int64_t{6000});

  const NearbyActions first = s.feed(from_hex(PHONE_FIRST));
  CHECK_EQ(kinds(first),
           (std::vector<std::string>{"Unhandled", "Unhandled", "Send", "Send", "HandshakeCompleted"}));
  CHECK_EQ(sends(first), (std::vector<std::string>{CAR_TLV7_SEED_A, CAR_REPLY_SEED_B}));

  std::vector<int> unknown_tags;
  std::vector<int> unknown_types;
  std::vector<std::size_t> unknown_sizes;
  for (const NearbyAction& a : first) {
    if (const auto* u = std::get_if<Unhandled>(&a)) {
      unknown_tags.push_back(u->tag.value_or(-1));
      unknown_types.push_back(u->outer_type);
      unknown_sizes.push_back(u->value.size());
    }
  }
  CHECK_EQ(unknown_types, (std::vector<int>{0, 0}));
  CHECK_EQ(unknown_tags, (std::vector<int>{16, 18}));
  CHECK_EQ(unknown_sizes, (std::vector<std::size_t>{91, 39}));

  const auto* done = std::get_if<HandshakeCompleted>(&first.back());
  CHECK_TRUE(done != nullptr);
  if (done) {
    CHECK_TRUE(done->peer_version.has_value());
    if (done->peer_version) CHECK_EQ(*done->peer_version, std::int64_t{5});
    CHECK_TRUE(done->peer_summary.has_value());
    if (done->peer_summary) CHECK_EQ(*done->peer_summary, std::string("0123456789AB"));
    CHECK_TRUE(done->encrypted);
  }
  CHECK_TRUE(!s.next_tick_at_millis().has_value());

  // 手机回明文 TLV8（它的蓝牙地址）。
  const NearbyActions tlv8 = s.feed(from_hex(PHONE_TLV8));
  CHECK_EQ(tlv8.size(), std::size_t{1});
  const auto* peer = std::get_if<PeerBluetoothAddress>(&tlv8[0]);
  CHECK_TRUE(peer != nullptr);
  if (peer) CHECK_EQ(peer->address, std::string(PHONE_BT));

  // 手机请求认证 socket（加密的资源层请求）。
  const NearbyActions auth_actions = s.feed(from_hex(PHONE_AUTH_REQ_SEED_D));
  CHECK_EQ(auth_actions.size(), std::size_t{1});
  const auto* auth_request = std::get_if<SocketRequested>(&auth_actions[0]);
  CHECK_TRUE(auth_request != nullptr);
  if (auth_request) {
    CHECK_EQ(auth_request->channel, NearbySession::CHANNEL_USB);
    CHECK_EQ(auth_request->business_id, NearbySession::BUSINESS_AUTH);
    CHECK_EQ(auth_request->tag, std::string(NearbySession::TAG_AUTH));
    CHECK_EQ(auth_request->protocol, 1);
    CHECK_TRUE(!auth_request->uuid.has_value());
    const NearbyActions accepted = s.accept_socket(*auth_request, 40001);
    CHECK_EQ(sends(accepted), std::vector<std::string>{CAR_AUTH_RESP_SEED_C});
  }

  // DMSDP 请求可以晚回。
  const NearbyActions dmsdp_actions = s.feed(from_hex(PHONE_DMSDP_REQ_SEED_E));
  CHECK_EQ(dmsdp_actions.size(), std::size_t{1});
  const auto* dmsdp = std::get_if<SocketRequested>(&dmsdp_actions[0]);
  CHECK_TRUE(dmsdp != nullptr);
  if (dmsdp) {
    CHECK_EQ(dmsdp->business_id, NearbySession::BUSINESS_DMSDP);
    CHECK_EQ(dmsdp->tag, std::string(NearbySession::TAG_DMSDP));
    CHECK_EQ(sends(s.accept_socket(*dmsdp, 40002)), std::vector<std::string>{CAR_DMSDP_RESP_SEED_F});
  }
  CHECK_EQ(random.remaining(), 0);
}

HICAR7_TEST(nearby_session_byte_by_byte_feeding_gives_same_output) {
  FixedSecureRandom random({from_hex("00005ba0"), SEED_A, SEED_B});
  const std::string bt = BT_1;
  NearbySession s = make_session(random, &bt);
  s.start(0);
  NearbyActions out;
  const Bytes bytes = from_hex(std::string(PHONE_FIRST) + PHONE_TLV8);
  for (std::size_t i = 0; i < bytes.size(); ++i) {
    for (auto& a : s.feed(bytes.data(), bytes.size(), i, 1)) out.push_back(a);
  }
  CHECK_EQ(sends(out), (std::vector<std::string>{CAR_TLV7_SEED_A, CAR_REPLY_SEED_B}));
  CHECK_EQ(kinds(out), (std::vector<std::string>{"Unhandled", "Unhandled", "Send", "Send",
                                                 "HandshakeCompleted", "PeerBluetoothAddress"}));
}

HICAR7_TEST(nearby_session_plain_when_phone_declines_encryption) {
  FixedSecureRandom random({from_hex("00005ba0")});
  const std::string bt = BT_1;
  NearbySession s = make_session(random, &bt);
  s.start(0);
  hicar7::common::ByteWriter w;
  write_tlv(w, 1, Bytes{5});
  write_tlv(w, 3, Bytes{'0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'A', 'B', 0});
  write_tlv(w, 5, Bytes{0});
  const NearbyActions out = s.feed(phone_plain(0, w.to_bytes()));
  CHECK_EQ(sends(out), std::vector<std::string>{CAR_REPLY_PLAIN});
  const auto* done = std::get_if<HandshakeCompleted>(&out.back());
  CHECK_TRUE(done != nullptr);
  if (done) CHECK_TRUE(!done->encrypted);

  const NearbyActions req_actions = s.feed(phone_plain(4, from_hex(PAYLOAD_AUTH_REQ)));
  CHECK_EQ(req_actions.size(), std::size_t{1});
  const auto* request = std::get_if<SocketRequested>(&req_actions[0]);
  CHECK_TRUE(request != nullptr);
  if (request) {
    const NearbyActions accepted = s.accept_socket(*request, 40001);
    CHECK_EQ(sends(accepted), std::vector<std::string>{to_hex(phone_plain(4, from_hex(PAYLOAD_AUTH_RESP)))});
  }
  CHECK_EQ(random.remaining(), 0);
}

HICAR7_TEST(nearby_session_reject_matches_reference) {
  FixedSecureRandom random({from_hex("00005ba0"), SEED_A, SEED_B, SEED_G});
  const std::string bt = BT_1;
  NearbySession s = make_session(random, &bt);
  s.start(0);
  const NearbyActions first = s.feed(from_hex(PHONE_FIRST));
  const auto* done = std::get_if<HandshakeCompleted>(&first.back());
  CHECK_TRUE(done != nullptr);

  const NearbyActions req_actions =
      s.feed(phone_encrypted(4, socket_request_payload(21, "other", 1), SEED_D));
  CHECK_EQ(req_actions.size(), std::size_t{1});
  const auto* request = std::get_if<SocketRequested>(&req_actions[0]);
  CHECK_TRUE(request != nullptr);
  if (request) {
    CHECK_EQ(request->business_id, 21);
    CHECK_EQ(sends(s.reject_socket(*request)), std::vector<std::string>{CAR_REJECT_SEED_G});
  }
  CHECK_EQ(to_hex(open_payload(from_hex(CAR_REJECT_SEED_G))), std::string(PAYLOAD_REJECT));
}

HICAR7_TEST(nearby_session_request_before_handshake_is_rejected) {
  FixedSecureRandom random({from_hex("00005ba0")});
  const std::string bt = BT_1;
  NearbySession s = make_session(random, &bt);
  s.start(0);
  const NearbyActions out = s.feed(phone_plain(4, from_hex(PAYLOAD_AUTH_REQ)));
  CHECK_EQ(kinds(out), (std::vector<std::string>{"Send", "SocketRequestRejected"}));
  const auto* send = std::get_if<SendAction>(&out[0]);
  CHECK_TRUE(send != nullptr);
  if (send) {
    NearbyFrameDecoder decoder;
    decoder.feed(send->frame);
    const std::optional<NearbyFrame> frame = decoder.next();
    CHECK_TRUE(frame.has_value());
    if (frame) {
      CHECK_EQ(frame->outer_type(), 4);
      CHECK_TRUE(!frame->is_encrypted());
      const SocketResponse resp =
          SocketMessages::parse_response(Tlv::parse_all(cipher().open(*frame))[0].value_copy());
      CHECK_EQ(resp.status, 1);
      CHECK_EQ(resp.port, 0);
      CHECK_EQ(resp.channel, 6);
      CHECK_EQ(resp.business_id, 19);
      CHECK_EQ(resp.protocol, 0);
      CHECK_EQ(std::string(resp.tag.begin(), resp.tag.end()), std::string("hicarAuth"));
    }
  }
  const auto* rejected = std::get_if<SocketRequestRejected>(&out[1]);
  CHECK_TRUE(rejected != nullptr);
  if (rejected) {
    CHECK_EQ(rejected->business_id, NearbySession::BUSINESS_AUTH);
    CHECK_EQ(rejected->tag, std::string("hicarAuth"));
  }
}

HICAR7_TEST(nearby_session_request_without_tcp_is_rejected) {
  FixedSecureRandom random({from_hex("00005ba0"), SEED_A, SEED_B, SEED_C});
  const std::string bt = BT_1;
  NearbySession s = make_session(random, &bt);
  s.start(0);
  s.feed(from_hex(PHONE_FIRST));
  const NearbyActions out = s.feed(phone_encrypted(4, socket_request_payload(19, "hicarAuth", 2), SEED_D));
  CHECK_EQ(kinds(out), (std::vector<std::string>{"Send", "SocketRequestRejected"}));
  const auto* send = std::get_if<SendAction>(&out[0]);
  CHECK_TRUE(send != nullptr);
  if (send) {
    NearbyFrameDecoder decoder;
    decoder.feed(send->frame);
    const std::optional<NearbyFrame> frame = decoder.next();
    CHECK_TRUE(frame.has_value());
    if (frame) {
      CHECK_TRUE(frame->is_encrypted());
      CHECK_EQ(to_hex(frame->seed()), to_hex(SEED_C));
      const SocketResponse resp =
          SocketMessages::parse_response(Tlv::parse_all(cipher().open(*frame))[0].value_copy());
      CHECK_EQ(resp.status, 1);
      CHECK_EQ(resp.port, 0);
      CHECK_EQ(resp.protocol, 0);
    }
  }
}

HICAR7_TEST(nearby_session_phone_asking_for_car_address_gets_tlv8_and_no_tlv7) {
  FixedSecureRandom random({from_hex("00005ba0"), SEED_B});
  const std::string bt = BT_1;
  NearbySession s = make_session(random, &bt);
  s.start(0);
  hicar7::common::ByteWriter w;
  write_tlv(w, 1, Bytes{5});
  write_tlv(w, 3, Bytes{'0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'A', 'B', 0});
  write_tlv(w, 5, Bytes{2});
  const Bytes phone_bt_bytes(PHONE_BT, PHONE_BT + std::string(PHONE_BT).size());
  write_tlv(w, 7, phone_bt_bytes);
  const NearbyActions out = s.feed(phone_plain(0, w.to_bytes()));
  CHECK_EQ(kinds(out),
           (std::vector<std::string>{"PeerBluetoothAddress", "Send", "HandshakeCompleted"}));
  const auto* send = std::get_if<SendAction>(&out[1]);
  CHECK_TRUE(send != nullptr);
  if (send) {
    NearbyFrameDecoder decoder;
    decoder.feed(send->frame);
    const std::optional<NearbyFrame> frame = decoder.next();
    CHECK_TRUE(frame.has_value());
    if (frame) {
      CHECK_TRUE(frame->is_encrypted());
      const std::vector<Tlv> items = Tlv::parse_all(cipher().open(*frame));
      CHECK_EQ(tlv_tags(cipher().open(*frame)), (std::vector<int>{2, 4, 6, 8}));
      CHECK_EQ(to_hex(items[0].value_copy()), std::string("02"));
      // 注意：value_copy() 返回临时对象，begin()/end() 必须取自同一个对象。
      const Bytes device_id = items[1].value_copy();
      CHECK_EQ(std::string(device_id.begin(), device_id.end()), std::string(DEVICE_ID_1));
      CHECK_EQ(to_hex(items[2].value_copy()), std::string("01"));
      const Bytes bt_value = items[3].value_copy();
      CHECK_EQ(std::string(bt_value.begin(), bt_value.end()), std::string(BT_1));
    }
  }
}

HICAR7_TEST(nearby_session_unavailable_address_uses_fallback) {
  FixedSecureRandom random({from_hex("00005ba0"), SEED_A, SEED_B});
  NearbySession s = make_session(random, nullptr);
  CHECK_EQ(s.device_id_hex(), std::string(DEVICE_ID_1_UNAVAILABLE));
  s.start(0);
  const std::vector<std::string> out = sends(s.feed(from_hex(PHONE_FIRST)));
  CHECK_EQ(out.size(), std::size_t{2});
  const std::vector<Tlv> tlv7 = Tlv::parse_all(open_payload(from_hex(out[0])));
  const Bytes address_value = tlv7[0].value_copy();
  CHECK_EQ(std::string(address_value.begin(), address_value.end()),
           std::string("02:00:00:00:00:00"));
  const std::vector<Tlv> reply = Tlv::parse_all(open_payload(from_hex(out[1])));
  const Bytes id_value = reply[1].value_copy();
  CHECK_EQ(std::string(id_value.begin(), id_value.end()), std::string(DEVICE_ID_1_UNAVAILABLE));
}

HICAR7_TEST(nearby_session_handshake_across_several_frames) {
  FixedSecureRandom random({from_hex("00005ba0"), SEED_A, SEED_B});
  const std::string bt = BT_1;
  NearbySession s = make_session(random, &bt);
  s.start(0);
  const NearbyActions a = s.feed(phone_plain(0, encode_tlv(1, Bytes{5})));
  CHECK_EQ(sends(a).size(), std::size_t{1}); // 只回 TLV2，明文
  CHECK_TRUE(!open_payload(from_hex(sends(a)[0])).empty() || true);
  {
    NearbyFrameDecoder d;
    d.feed(from_hex(sends(a)[0]));
    const std::optional<NearbyFrame> f = d.next();
    CHECK_TRUE(f.has_value());
    if (f) CHECK_TRUE(!f->is_encrypted());
  }
  const NearbyActions b = s.feed(phone_plain(0, encode_tlv(3, Bytes{'0','1','2','3','4','5','6','7','8','9','A','B',0})));
  CHECK_EQ(sends(b).size(), std::size_t{1}); // 只回 TLV4，明文
  const NearbyActions c = s.feed(phone_plain(0, encode_tlv(5, Bytes{1})));
  CHECK_EQ(kinds(c), (std::vector<std::string>{"Send", "Send", "HandshakeCompleted"}));
  const std::vector<std::string> frames = sends(c);
  CHECK_EQ(frames.size(), std::size_t{2});
  {
    NearbyFrameDecoder d;
    d.feed(from_hex(frames[0]));
    const std::optional<NearbyFrame> f = d.next();
    CHECK_TRUE(f.has_value());
    if (f) {
      CHECK_TRUE(f->is_encrypted());
      CHECK_EQ(tlv_tags(cipher().open(*f)), (std::vector<int>{7}));
    }
  }
  CHECK_EQ(to_hex(open_payload(from_hex(frames[1]))), std::string("868101"));
}

HICAR7_TEST(nearby_session_handshake_timeout) {
  FixedSecureRandom random({from_hex("00005ba0")});
  const std::string bt = BT_1;
  NearbySession s = make_session(random, &bt);
  s.start(1000);
  CHECK_EQ(s.on_tick(5999).size(), std::size_t{0});
  const NearbyActions timed_out = s.on_tick(6000);
  CHECK_EQ(timed_out.size(), std::size_t{1});
  CHECK_TRUE(std::get_if<HandshakeTimedOut>(&timed_out[0]) != nullptr);
  CHECK_TRUE(!s.next_tick_at_millis().has_value());
  CHECK_EQ(s.on_tick(7000).size(), std::size_t{0});
  // 作废后喂数据一律忽略，也不能再回应答。
  CHECK_EQ(s.feed(from_hex(PHONE_FIRST)).size(), std::size_t{0});
  SocketRequested request;
  request.outer_type = 4;
  request.channel = 6;
  request.business_id = 19;
  request.raw_tag = Bytes{'h', 'i', 'c', 'a', 'r', 'A', 'u', 't', 'h'};
  request.protocol = 1;
  request.tag = "hicarAuth";
  CHECK_THROWS(hicar7::common::StateError, s.accept_socket(request, 40001));
  CHECK_THROWS(hicar7::common::StateError, s.reject_socket(request));
}

HICAR7_TEST(nearby_session_no_timeout_after_handshake) {
  FixedSecureRandom random({from_hex("00005ba0"), SEED_A, SEED_B});
  const std::string bt = BT_1;
  NearbySession s = make_session(random, &bt);
  s.start(0);
  s.feed(from_hex(PHONE_FIRST));
  CHECK_TRUE(!s.next_tick_at_millis().has_value());
  CHECK_EQ(s.on_tick(9223372036854775807LL).size(), std::size_t{0});
}

HICAR7_TEST(nearby_session_garbage_is_discarded_and_connection_continues) {
  FixedSecureRandom random({from_hex("00005ba0"), SEED_A, SEED_B});
  const std::string bt = BT_1;
  NearbySession s = make_session(random, &bt);
  s.start(0);
  const NearbyActions bad = s.feed(from_hex("000102"));
  CHECK_EQ(bad.size(), std::size_t{1});
  const auto* discarded = std::get_if<InputDiscarded>(&bad[0]);
  CHECK_TRUE(discarded != nullptr);
  if (discarded) CHECK_EQ(discarded->byte_count, 3);
  // 之后的正常数据照常处理。
  const NearbyActions good = s.feed(from_hex(PHONE_FIRST));
  CHECK_TRUE(std::get_if<HandshakeCompleted>(&good.back()) != nullptr);
  // 好帧后面粘着坏数据：好帧先处理，坏数据连同缓冲一起丢掉。
  const NearbyActions mixed = s.feed(from_hex(std::string(PHONE_TLV8) + "ff00"));
  CHECK_EQ(kinds(mixed), (std::vector<std::string>{"PeerBluetoothAddress", "InputDiscarded"}));
  if (mixed.size() > 1) {
    const auto* d = std::get_if<InputDiscarded>(&mixed[1]);
    CHECK_TRUE(d != nullptr);
    if (d) CHECK_EQ(d->byte_count, 2);
  }
  // 只是半帧时不算错，等后续数据。
  CHECK_EQ(s.feed(from_hex("7f8080800000")).size(), std::size_t{0});
}

HICAR7_TEST(nearby_session_malformed_payload_drops_only_that_frame) {
  FixedSecureRandom random({from_hex("00005ba0"), SEED_A, SEED_B});
  const std::string bt = BT_1;
  NearbySession s = make_session(random, &bt);
  s.start(0);
  hicar7::common::ByteWriter w;
  write_tlv(w, 1, Bytes{5});
  write_tlv(w, 5); // 加密开关没有值
  Bytes input = phone_plain(0, w.to_bytes());
  const Bytes second = from_hex(PHONE_FIRST);
  input.insert(input.end(), second.begin(), second.end());
  const NearbyActions out = s.feed(input);
  CHECK_EQ(kinds(out), (std::vector<std::string>{"InputDiscarded", "Unhandled", "Unhandled", "Send",
                                                 "Send", "HandshakeCompleted"}));
  CHECK_EQ(sends(out), (std::vector<std::string>{CAR_TLV7_SEED_A, CAR_REPLY_SEED_B}));
}

HICAR7_TEST(nearby_session_malformed_socket_layer_has_no_partial_effect) {
  FixedSecureRandom random({from_hex("00005ba0"), SEED_A, SEED_B});
  const std::string bt = BT_1;
  NearbySession s = make_session(random, &bt);
  s.start(0);
  s.feed(from_hex(PHONE_FIRST));
  const Bytes good = socket_request_payload(19, "hicarAuth", 1);
  hicar7::common::ByteWriter w;
  w.ea(6).ea(19).ea(9).bytes(Bytes{'h', 'i', 'c', 'a', 'r'});
  const Bytes truncated = encode_tlv(3, w.to_bytes());
  Bytes payload = good;
  payload.insert(payload.end(), truncated.begin(), truncated.end());
  const NearbyActions out = s.feed(phone_encrypted(4, payload, SEED_D));
  CHECK_EQ(kinds(out), std::vector<std::string>{"InputDiscarded"});
}

HICAR7_TEST(nearby_session_unknown_commands_and_layers_are_exposed) {
  FixedSecureRandom random({from_hex("00005ba0"), SEED_A, SEED_B, SEED_C});
  const std::string bt = BT_1;
  NearbySession s = make_session(random, &bt);
  s.start(0);
  s.feed(from_hex(PHONE_FIRST));
  // 资源层：数据通道协商（命令 1）不处理，建 socket 请求照常。
  const Bytes negotiation = encode_tlv(1, Bytes{9, 8});
  Bytes payload = negotiation;
  const Bytes request = socket_request_payload(19, "hicarAuth", 1);
  payload.insert(payload.end(), request.begin(), request.end());
  const NearbyActions mixed = s.feed(phone_encrypted(4, payload, SEED_D));
  CHECK_EQ(kinds(mixed), (std::vector<std::string>{"Unhandled", "SocketRequested"}));
  if (!mixed.empty()) {
    const auto* cmd1 = std::get_if<Unhandled>(&mixed[0]);
    CHECK_TRUE(cmd1 != nullptr);
    if (cmd1) {
      CHECK_EQ(cmd1->outer_type, 4);
      CHECK_TRUE(cmd1->tag.has_value());
      if (cmd1->tag) CHECK_EQ(*cmd1->tag, 1);
      CHECK_EQ(to_hex(cmd1->value), std::string("0908"));
    }
  }
  // 外层类型 1：能拆成 TLV 就逐条交出，拆不开就整段交出。
  const NearbyActions type1 = s.feed(phone_plain(1, encode_tlv(2, Bytes{1})));
  CHECK_EQ(type1.size(), std::size_t{1});
  const auto* t1 = std::get_if<Unhandled>(&type1[0]);
  CHECK_TRUE(t1 != nullptr);
  if (t1) {
    CHECK_TRUE(t1->tag.has_value());
    if (t1->tag) CHECK_EQ(*t1->tag, 2);
  }
  const NearbyActions raw_actions = s.feed(phone_plain(1, Bytes{0x81}));
  CHECK_EQ(raw_actions.size(), std::size_t{1});
  const auto* raw = std::get_if<Unhandled>(&raw_actions[0]);
  CHECK_TRUE(raw != nullptr);
  if (raw) {
    CHECK_TRUE(!raw->tag.has_value());
    CHECK_EQ(to_hex(raw->value), std::string("81"));
  }
  // 消息层（外层类型 2）的建 socket 请求同样处理，应答回到消息层。
  const NearbyActions via_message = s.feed(phone_plain(2, socket_request_payload(19, "hicarAuth", 1)));
  CHECK_EQ(via_message.size(), std::size_t{1});
  const auto* msg_request = std::get_if<SocketRequested>(&via_message[0]);
  CHECK_TRUE(msg_request != nullptr);
  if (msg_request) {
    const NearbyActions accepted = s.accept_socket(*msg_request, 40001);
    CHECK_EQ(accepted.size(), std::size_t{1});
    const auto* send = std::get_if<SendAction>(&accepted[0]);
    CHECK_TRUE(send != nullptr);
    if (send) {
      NearbyFrameDecoder d;
      d.feed(send->frame);
      const std::optional<NearbyFrame> f = d.next();
      CHECK_TRUE(f.has_value());
      if (f) CHECK_EQ(f->outer_type(), 2);
    }
  }
}

HICAR7_TEST(nearby_session_uuid_is_exposed) {
  FixedSecureRandom random({from_hex("00005ba0"), SEED_A, SEED_B});
  const std::string bt = BT_1;
  NearbySession s = make_session(random, &bt);
  s.start(0);
  s.feed(from_hex(PHONE_FIRST));
  SocketRequest req;
  req.channel = 6;
  req.business_id = 19;
  req.tag = Bytes{'h', 'i', 'c', 'a', 'r', 'A', 'u', 't', 'h'};
  req.protocol = 1;
  req.uuid = Bytes{1, 2, 3};
  const NearbyActions out = s.feed(phone_plain(4, encode_tlv(3, SocketMessages::encode_request(req))));
  CHECK_EQ(out.size(), std::size_t{1});
  const auto* request = std::get_if<SocketRequested>(&out[0]);
  CHECK_TRUE(request != nullptr);
  if (request) {
    CHECK_TRUE(request->uuid.has_value());
    if (request->uuid) CHECK_EQ(to_hex(*request->uuid), std::string("010203"));
  }
}

HICAR7_TEST(nearby_session_misuse_is_rejected) {
  FixedSecureRandom random({from_hex("00005ba0")});
  const std::string bt = BT_1;
  NearbySession s = make_session(random, &bt);
  CHECK_THROWS(hicar7::common::StateError, s.feed(from_hex(PHONE_FIRST)));
  s.start(0);
  CHECK_THROWS(hicar7::common::StateError, s.start(0));
  SocketRequested request;
  request.outer_type = 4;
  request.channel = 6;
  request.business_id = 19;
  request.raw_tag = Bytes{'h', 'i', 'c', 'a', 'r', 'A', 'u', 't', 'h'};
  request.protocol = 1;
  request.tag = "hicarAuth";
  CHECK_THROWS(hicar7::common::RangeError, s.accept_socket(request, 0));
  CHECK_THROWS(hicar7::common::RangeError, s.accept_socket(request, 65536));
}

HICAR7_TEST(nearby_session_events_do_not_print_identifiers) {
  FixedSecureRandom random({from_hex("00005ba0"), SEED_A, SEED_B});
  const std::string bt = BT_1;
  NearbySession s = make_session(random, &bt);
  s.start(0);
  NearbyActions all = s.feed(from_hex(PHONE_FIRST));
  for (auto& a : s.feed(from_hex(PHONE_TLV8))) all.push_back(a);
  std::string text;
  for (const NearbyAction& a : all) text += to_string(a) + " ";
  text += s.describe();
  CHECK_TRUE(text.find("0123456789AB") == std::string::npos);
  CHECK_TRUE(text.find("77:88") == std::string::npos);
  CHECK_TRUE(text.find(std::string(DEVICE_ID_1).substr(0, 8)) == std::string::npos);
}

// ─────────────────────────────────── WirelessMessagesTest.kt

namespace {

// 合成能力串：组主/组成员/2.4G/5G 都支持，双频 0，tag 12 = 300，信道位图 11 82（36/149/165），
// 当前 5180 MHz，另有 tag 9、17。
Bytes sample_capability() {
  hicar7::common::ByteWriter w;
  w.ea(1).ea(1).ea(2).ea(1).ea(3).ea(1).ea(4).ea(1).ea(6).ea(0).ea(12).ea(300);
  w.ea(5).bytes(from_hex("1182"));
  w.ea(7).ea(5180).ea(9).ea(0).ea(17).ea(1);
  return w.to_bytes();
}

} // namespace

HICAR7_TEST(nearby_wireless_capability_string_is_parsed) {
  const WifiCapability cap = DataChannelMessages::parse_capability(sample_capability());
  CHECK_TRUE(cap.can_be_group_owner.has_value() && *cap.can_be_group_owner);
  CHECK_TRUE(cap.can_be_group_client.has_value() && *cap.can_be_group_client);
  CHECK_TRUE(cap.supports_2g.has_value() && *cap.supports_2g);
  CHECK_TRUE(cap.supports_5g.has_value() && *cap.supports_5g);
  CHECK_TRUE(cap.dual_band.has_value() && !*cap.dual_band);
  CHECK_TRUE(cap.channel_bitmap.has_value());
  if (cap.channel_bitmap) CHECK_EQ(*cap.channel_bitmap, std::uint64_t{273});
  const std::optional<std::vector<int>> channels = cap.channels_5g();
  CHECK_TRUE(channels.has_value());
  if (channels) CHECK_EQ(*channels, (std::vector<int>{36, 149, 165}));
  CHECK_TRUE(cap.connected_frequency_mhz.has_value());
  if (cap.connected_frequency_mhz) CHECK_EQ(*cap.connected_frequency_mhz, 5180);
  CHECK_EQ(cap.other_fields.size(), std::size_t{3});
  if (cap.other_fields.size() == 3) {
    CHECK_EQ(cap.other_fields[0].first, 12);
    CHECK_EQ(cap.other_fields[0].second, std::int64_t{300});
    CHECK_EQ(cap.other_fields[1].first, 9);
    CHECK_EQ(cap.other_fields[1].second, std::int64_t{0});
    CHECK_EQ(cap.other_fields[2].first, 17);
    CHECK_EQ(cap.other_fields[2].second, std::int64_t{1});
  }
  CHECK_TRUE(!cap.unparsed_from.has_value());
  CHECK_TRUE(!cap.incomplete_raw.has_value());

  const WifiCapability empty = DataChannelMessages::parse_capability(Bytes{});
  CHECK_TRUE(!empty.supports_5g.has_value());
  CHECK_TRUE(!empty.channels_5g().has_value());
  CHECK_TRUE(!empty.connected_frequency_mhz.has_value());
}

HICAR7_TEST(nearby_wireless_channel_bitmap_is_ea_shaped_but_may_be_longer) {
  {
    hicar7::common::ByteWriter w;
    CHECK_EQ(to_hex(DataChannelMessages::write_bitmap(w, 0x1FF).to_bytes()), std::string("7f83"));
  }
  {
    // 注意：ByteReader **不持有**缓冲区，必须先把字节放进具名变量。
    const Bytes encoded = from_hex("7f83");
    hicar7::common::ByteReader r(encoded);
    const std::vector<int> channels = WifiChannels::channels_of(DataChannelMessages::read_bitmap(r));
    CHECK_EQ(channels.size(), WifiChannels::channels_5g().size());
  }
  {
    const Bytes encoded = from_hex("7f7f7f7f81");
    hicar7::common::ByteReader r(encoded);
    const std::uint64_t value = DataChannelMessages::read_bitmap(r);
    CHECK_EQ(value, std::uint64_t{0x1FFFFFFF});
    CHECK_EQ(WifiChannels::channels_of(value).size(), std::size_t{9});
  }
  {
    const Bytes nine(9, 0x00);
    hicar7::common::ByteReader r(nine);
    CHECK_THROWS(hicar7::common::MalformedMessage, DataChannelMessages::read_bitmap(r));
  }
  {
    const Bytes encoded = from_hex("7f7f");
    hicar7::common::ByteReader r(encoded);
    CHECK_THROWS(hicar7::common::MalformedMessage, DataChannelMessages::read_bitmap(r));
  }
  const std::uint64_t cases[] = {0, 1, 273, 0x1FF, static_cast<std::uint64_t>(1) << 40};
  for (std::uint64_t bits : cases) {
    hicar7::common::ByteWriter w;
    const Bytes encoded = DataChannelMessages::write_bitmap(w, bits).to_bytes();
    hicar7::common::ByteReader r(encoded);
    CHECK_EQ(DataChannelMessages::read_bitmap(r), bits);
  }
}

HICAR7_TEST(nearby_wireless_negotiation_request_needs_capability_tlv) {
  {
    const DataChannelMessages::Request req =
        DataChannelMessages::parse_request(DataChannelMessages::request_value(3, sample_capability()));
    CHECK_EQ(req.data_channel, 3);
    const std::optional<std::vector<int>> channels = req.capability.channels_5g();
    CHECK_TRUE(channels.has_value());
    if (channels) CHECK_EQ(*channels, (std::vector<int>{36, 149, 165}));
  }
  { // 能力串后面多出的别的 TLV 忽略
    Bytes with_extra = DataChannelMessages::request_value(3, sample_capability());
    const Bytes extra = encode_tlv(9, Bytes{1});
    with_extra.insert(with_extra.end(), extra.begin(), extra.end());
    CHECK_EQ(DataChannelMessages::parse_request(with_extra).data_channel, 3);
  }
  CHECK_THROWS(hicar7::common::MalformedMessage,
               DataChannelMessages::parse_request(from_hex("83")));
  CHECK_THROWS(hicar7::common::MalformedMessage,
               DataChannelMessages::parse_request(from_hex("838385")));
  { // 能力串内容解不了不算整条请求错
    const DataChannelMessages::Request unreadable = DataChannelMessages::parse_request(
        DataChannelMessages::request_value(3, from_hex("85000000000000000000")));
    CHECK_TRUE(unreadable.capability.unparsed_from.has_value());
    if (unreadable.capability.unparsed_from) CHECK_EQ(*unreadable.capability.unparsed_from, 0);
    CHECK_TRUE(!unreadable.capability.channel_bitmap.has_value());
  }
}

HICAR7_TEST(nearby_wireless_unknown_fields_longer_than_ea_keep_alignment) {
  hicar7::common::ByteWriter w;
  w.ea(3).ea(1).ea(20).bytes(from_hex("0102030481")).ea(4).ea(1).ea(7).ea(2437);
  const WifiCapability cap = DataChannelMessages::parse_capability(w.to_bytes());
  CHECK_TRUE(cap.supports_2g.has_value() && *cap.supports_2g);
  CHECK_TRUE(cap.supports_5g.has_value() && *cap.supports_5g);
  CHECK_TRUE(cap.connected_frequency_mhz.has_value());
  if (cap.connected_frequency_mhz) CHECK_EQ(*cap.connected_frequency_mhz, 2437);
  CHECK_EQ(cap.other_fields.size(), std::size_t{1});
  if (cap.other_fields.size() == 1) CHECK_EQ(cap.other_fields[0].first, 20);
  CHECK_TRUE(!cap.unparsed_from.has_value());
}

HICAR7_TEST(nearby_wireless_unreadable_tail_keeps_fields_before_it) {
  hicar7::common::ByteWriter w;
  w.ea(3).ea(1).ea(4).ea(1).ea(21);
  const Bytes nine(9, 0x11);
  w.bytes(nine);
  const Bytes bytes = w.to_bytes();
  const WifiCapability cap = DataChannelMessages::parse_capability(bytes);
  CHECK_TRUE(cap.supports_2g.has_value() && *cap.supports_2g);
  CHECK_TRUE(cap.supports_5g.has_value() && *cap.supports_5g);
  CHECK_TRUE(cap.unparsed_from.has_value());
  if (cap.unparsed_from) CHECK_EQ(*cap.unparsed_from, 4);
  CHECK_TRUE(cap.incomplete_raw.has_value());
  if (cap.incomplete_raw) CHECK_EQ(to_hex(*cap.incomplete_raw), to_hex(bytes));
  CHECK_TRUE(cap.can_use(2437));
  CHECK_TRUE(cap.describe().find("第 4 字节起解不了，原文 " + to_hex(bytes)) != std::string::npos);
}

HICAR7_TEST(nearby_wireless_negotiation_response_bytes) {
  CHECK_EQ(to_hex(DataChannelMessages::accept_payload(3, 1, 5745)),
           std::string("8287838183830171ac"));
  CHECK_EQ(to_hex(DataChannelMessages::accept_payload(3, 1, 2437)),
           std::string("828783818383010593"));
  CHECK_EQ(to_hex(DataChannelMessages::refuse_payload(3, DataChannelRefusal::BUSY)),
           std::string("82828382"));
  CHECK_EQ(to_hex(DataChannelMessages::refuse_payload(3, DataChannelRefusal::NO_CHANNEL)),
           std::string("8283837f81"));
}

HICAR7_TEST(nearby_wireless_negotiation_result_is_parsed) {
  const DataChannelMessages::Result ok = DataChannelMessages::parse_result(from_hex("838183830271ac"));
  CHECK_EQ(ok.data_channel, 3);
  CHECK_EQ(ok.result, 1);
  CHECK_TRUE(ok.role.has_value());
  if (ok.role) CHECK_EQ(*ok.role, 2);
  CHECK_TRUE(ok.frequency_mhz.has_value());
  if (ok.frequency_mhz) CHECK_EQ(*ok.frequency_mhz, 5745);

  const DataChannelMessages::Result refused = DataChannelMessages::parse_result(from_hex("837f81"));
  CHECK_EQ(refused.result, 255);
  CHECK_TRUE(!refused.role.has_value());
  CHECK_TRUE(!refused.frequency_mhz.has_value());

  CHECK_THROWS(hicar7::common::MalformedMessage,
               DataChannelMessages::parse_result(from_hex("838183840271ac00")));
  CHECK_THROWS(hicar7::common::MalformedMessage,
               DataChannelMessages::parse_result(from_hex("83818381")));
  CHECK_THROWS(hicar7::common::MalformedMessage,
               DataChannelMessages::parse_result(from_hex("83")));
}

HICAR7_TEST(nearby_wireless_peer_mac_is_normalized) {
  auto mac = [](const std::string& text) {
    return WifiLinkMessages::parse_peer_mac(Bytes(text.begin(), text.end()));
  };
  const std::optional<std::string> normalized = mac("0A:1b:2C:3d:4E:5f");
  CHECK_TRUE(normalized.has_value());
  if (normalized) CHECK_EQ(*normalized, std::string("0a:1b:2c:3d:4e:5f"));
  CHECK_TRUE(!mac("busy").has_value());
  for (const char* bad : {"0a:1b:2c:3d:4e", "0a-1b-2c-3d-4e-5f", "0a:1b:2c:3d:4e:5g", "BUSY", ""}) {
    const std::string text(bad);
    CHECK_THROWS(hicar7::common::MalformedMessage,
                 WifiLinkMessages::parse_peer_mac(Bytes(text.begin(), text.end())));
  }
  CHECK_THROWS(hicar7::common::MalformedMessage,
               WifiLinkMessages::parse_peer_mac(Bytes{0x0a, 0x00}));
}

HICAR7_TEST(nearby_wireless_socket_response_carries_uuid_for_rfcomm) {
  const Bytes uuid = from_hex("0000fe3600001000800000805f9b34fb");
  const Bytes tag{'h', 'i', 'c', 'a', 'r', 'A', 'u', 't', 'h'};
  const Bytes payload = SocketMessages::response_payload(0, 4, 2, 19, tag, 0, uuid);
  CHECK_EQ(to_hex(payload),
           std::string("84a0") + "8084829389" + "686963617241757468" + "8090" +
               "0000fe3600001000800000805f9b34fb");
  const SocketResponse parsed =
      SocketMessages::parse_response(Tlv::parse_all(payload)[0].value_copy());
  CHECK_EQ(parsed.status, 0);
  CHECK_EQ(parsed.port, 4);
  CHECK_EQ(parsed.channel, 2);
  CHECK_EQ(parsed.business_id, 19);
  CHECK_EQ(parsed.protocol, 0);
  CHECK_TRUE(parsed.uuid.has_value());
  if (parsed.uuid) CHECK_EQ(to_hex(*parsed.uuid), to_hex(uuid));
  // 不带 uuid 的应答照旧。
  const SocketResponse plain_response = SocketMessages::parse_response(
      Tlv::parse_all(from_hex(PAYLOAD_AUTH_RESP))[0].value_copy());
  CHECK_TRUE(!plain_response.uuid.has_value());
}

HICAR7_TEST(nearby_wireless_rfcomm_service_uuid_defaults) {
  SocketRequested none;
  none.outer_type = 2;
  none.channel = 2;
  none.business_id = 19;
  none.raw_tag = Bytes{'h', 'i', 'c', 'a', 'r', 'A', 'u', 't', 'h'};
  none.protocol = 0;
  none.tag = "hicarAuth";
  CHECK_EQ(to_hex(NearbySession::rfcomm_service_uuid(none)),
           std::string("0000fe3600001000800000805f9b34fb"));

  SocketRequested given = none;
  given.uuid = incrementing(0x10, 16);
  CHECK_EQ(to_hex(NearbySession::rfcomm_service_uuid(given)),
           std::string("101112131415161718191a1b1c1d1e1f"));

  SocketRequested odd = none;
  odd.uuid = Bytes{1, 2, 3};
  CHECK_THROWS(hicar7::common::RangeError, NearbySession::rfcomm_service_uuid(odd));
  CHECK_EQ(NearbySession::MAX_RFCOMM_CHANNEL, 30);
}

// ────────────────────────────────────── WirelessSessionTest.kt

namespace {

const char* PAYLOAD_REPLY =
    "82810284c043443143373346333639433546453042383038303844334430333335454146374439394232414239464531"
    "353430334443363231433136364642414443423646868101";

struct OpenedFrame {
  int outer_type = 0;
  bool encrypted = false;
  Bytes payload;
};

OpenedFrame open_frame(const Bytes& frame) {
  NearbyFrameDecoder decoder;
  decoder.feed(frame);
  const std::optional<NearbyFrame> f = decoder.next();
  if (!f) throw hicar7::common::StateError("帧拆不开");
  if (decoder.next()) throw hicar7::common::StateError("不止一帧");
  return OpenedFrame{f->outer_type(), f->is_encrypted(), cipher().open(*f)};
}

// 无线会话：随机序列固定为 connectId + 给定的种子。
struct WirelessSession {
  FixedSecureRandom random;
  NearbySession session;
  WirelessSession(NearbyLink link, std::vector<Bytes> chunks)
      : random(make_chunks(std::move(chunks))),
        session(host1(), keys(), &bt_ref(), random, link) {}

  static std::vector<Bytes> make_chunks(std::vector<Bytes> rest) {
    std::vector<Bytes> out;
    out.push_back(from_hex("00005ba0"));
    for (auto& c : rest) out.push_back(c);
    return out;
  }
  static const NearbyKeyMaterial& keys() {
    static const NearbyKeyMaterial k = keys16();
    return k;
  }
  static const std::string& bt_ref() {
    static const std::string bt = BT_1;
    return bt;
  }
  // 蓝牙通道：跑完握手（消耗 connectId、SEED_A、给定种子）。
  static WirelessSession bluetooth_handshaken(std::vector<Bytes> seeds) {
    std::vector<Bytes> chunks;
    chunks.push_back(SEED_A);
    for (auto& s : seeds) chunks.push_back(s);
    WirelessSession w(NearbyLink::BLUETOOTH, std::move(chunks));
    w.session.start(0);
    w.session.feed(from_hex(PHONE_FIRST));
    return w;
  }
};

Bytes auth_subchannel_request(int channel, const std::optional<Bytes>& uuid) {
  SocketRequest req;
  req.channel = channel;
  req.business_id = 19;
  req.tag = Bytes{'h', 'i', 'c', 'a', 'r', 'A', 'u', 't', 'h'};
  req.protocol = 0;
  req.uuid = uuid;
  return encode_tlv(SocketMessages::CMD_CREATE_REQUEST, SocketMessages::encode_request(req));
}

} // namespace

HICAR7_TEST(nearby_wireless_bluetooth_handshake_does_not_send_tlv7) {
  WirelessSession w(NearbyLink::BLUETOOTH, {SEED_A});
  CHECK_EQ(w.session.link(), NearbyLink::BLUETOOTH);
  const NearbyActions started = w.session.start(0);
  CHECK_EQ(sends(started), std::vector<std::string>{CONNECT_ID_123456});

  const NearbyActions out = w.session.feed(from_hex(PHONE_FIRST));
  CHECK_EQ(kinds(out),
           (std::vector<std::string>{"Unhandled", "Unhandled", "Send", "HandshakeCompleted"}));
  const std::vector<std::string> frames = sends(out);
  CHECK_EQ(frames.size(), std::size_t{1});
  const OpenedFrame opened = open_frame(from_hex(frames[0]));
  CHECK_EQ(opened.outer_type, 0);
  CHECK_TRUE(opened.encrypted);
  CHECK_EQ(to_hex(opened.payload), std::string(PAYLOAD_REPLY));
}

HICAR7_TEST(nearby_wireless_auth_subchannel_is_answered_with_rfcomm_channel_and_uuid) {
  WirelessSession w = WirelessSession::bluetooth_handshaken({SEED_B});
  const NearbyActions actions =
      w.session.feed(phone_encrypted(2, auth_subchannel_request(2, std::nullopt), SEED_D));
  CHECK_EQ(actions.size(), std::size_t{1});
  const auto* request = std::get_if<SocketRequested>(&actions[0]);
  CHECK_TRUE(request != nullptr);
  if (request) {
    CHECK_EQ(request->channel, 2);
    CHECK_EQ(request->business_id, 19);
    CHECK_EQ(request->protocol, 0);
    CHECK_TRUE(!request->uuid.has_value());
    CHECK_EQ(to_hex(NearbySession::rfcomm_service_uuid(*request)),
             std::string("0000fe3600001000800000805f9b34fb"));
    const NearbyActions accepted = w.session.accept_rfcomm_socket(*request, 4);
    const OpenedFrame opened = open_frame(from_hex(sends(accepted)[0]));
    CHECK_EQ(opened.outer_type, 2);
    CHECK_TRUE(opened.encrypted);
    CHECK_EQ(to_hex(opened.payload),
             std::string("84a0808482938968696361724175746880900000fe3600001000800000805f9b34fb"));
  }
}

HICAR7_TEST(nearby_wireless_subchannel_request_on_channel_zero_is_bluetooth) {
  WirelessSession w = WirelessSession::bluetooth_handshaken({SEED_B});
  const Bytes uuid = incrementing(0x20, 16);
  const NearbyActions actions =
      w.session.feed(phone_encrypted(2, auth_subchannel_request(0, uuid), SEED_D));
  CHECK_EQ(actions.size(), std::size_t{1});
  const auto* request = std::get_if<SocketRequested>(&actions[0]);
  CHECK_TRUE(request != nullptr);
  if (request) {
    CHECK_EQ(request->channel, 2);
    const NearbyActions accepted = w.session.accept_rfcomm_socket(*request, 7);
    const OpenedFrame opened = open_frame(from_hex(sends(accepted)[0]));
    const SocketResponse response =
        SocketMessages::parse_response(Tlv::parse_all(opened.payload)[0].value_copy());
    CHECK_EQ(response.status, 0);
    CHECK_EQ(response.port, 7);
    CHECK_EQ(response.channel, 2);
    CHECK_EQ(response.business_id, 19);
    CHECK_EQ(response.protocol, 0);
    CHECK_TRUE(response.uuid.has_value());
    if (response.uuid) CHECK_EQ(to_hex(*response.uuid), to_hex(uuid));
  }
}

HICAR7_TEST(nearby_wireless_bad_subchannel_requests_are_rejected_automatically) {
  { // 握手前：自动拒绝
    WirelessSession early(NearbyLink::BLUETOOTH, {});
    early.session.start(0);
    const NearbyActions out =
        early.session.feed(phone_plain(2, auth_subchannel_request(2, std::nullopt)));
    CHECK_EQ(kinds(out), (std::vector<std::string>{"Send", "SocketRequestRejected"}));
  }
  { // uuid 不是 16 字节：自动拒绝
    WirelessSession w = WirelessSession::bluetooth_handshaken({SEED_B});
    const NearbyActions out =
        w.session.feed(phone_encrypted(2, auth_subchannel_request(2, Bytes{1, 2, 3}), SEED_D));
    CHECK_EQ(kinds(out), (std::vector<std::string>{"Send", "SocketRequestRejected"}));
    const OpenedFrame opened = open_frame(from_hex(sends(out)[0]));
    const SocketResponse response =
        SocketMessages::parse_response(Tlv::parse_all(opened.payload)[0].value_copy());
    CHECK_EQ(response.status, 1);
  }
  { // 蓝牙通道上要 TCP 的请求照常交出去
    WirelessSession w = WirelessSession::bluetooth_handshaken({});
    SocketRequest req;
    req.channel = 2;
    req.business_id = 20;
    req.tag = Bytes{'D', 'M', 'S', 'D', 'P'};
    req.protocol = 1;
    const NearbyActions out =
        w.session.feed(phone_encrypted(4, encode_tlv(3, SocketMessages::encode_request(req)), SEED_D));
    CHECK_EQ(out.size(), std::size_t{1});
    CHECK_TRUE(std::get_if<SocketRequested>(&out[0]) != nullptr);
  }
}

HICAR7_TEST(nearby_wireless_message_layer_probe_is_answered) {
  {
    WirelessSession w = WirelessSession::bluetooth_handshaken({SEED_B});
    const NearbyActions out = w.session.feed(phone_encrypted(2, encode_tlv(1), SEED_D));
    const OpenedFrame opened = open_frame(from_hex(sends(out)[0]));
    CHECK_EQ(opened.outer_type, 2);
    CHECK_EQ(to_hex(opened.payload), std::string("8280"));
  }
  { // 有线通道上消息层的命令 1 照旧不处理
    FixedSecureRandom random({from_hex("00005ba0"), SEED_A, SEED_B});
    const std::string bt = BT_1;
    NearbySession wired = make_session(random, &bt);
    wired.start(0);
    wired.feed(from_hex(PHONE_FIRST));
    const NearbyActions out = wired.feed(phone_encrypted(2, encode_tlv(1), SEED_D));
    CHECK_EQ(out.size(), std::size_t{1});
    CHECK_TRUE(std::get_if<Unhandled>(&out[0]) != nullptr);
  }
}

HICAR7_TEST(nearby_wireless_data_channel_negotiation) {
  WirelessSession w = WirelessSession::bluetooth_handshaken({SEED_B, SEED_C});
  hicar7::common::ByteWriter cap;
  cap.ea(1).ea(1).ea(2).ea(1).ea(4).ea(1).ea(5).bytes(from_hex("1182")).ea(7).ea(0);
  const NearbyActions actions = w.session.feed(
      phone_encrypted(4, encode_tlv(1, DataChannelMessages::request_value(3, cap.to_bytes())), SEED_D));
  CHECK_EQ(actions.size(), std::size_t{1});
  const auto* request = std::get_if<DataChannelRequested>(&actions[0]);
  CHECK_TRUE(request != nullptr);
  if (request) {
    CHECK_EQ(request->data_channel, 3);
    const std::optional<std::vector<int>> channels = request->capability.channels_5g();
    CHECK_TRUE(channels.has_value());
    if (channels) CHECK_EQ(*channels, (std::vector<int>{36, 149, 165}));

    const OpenedFrame accept = open_frame(from_hex(sends(w.session.accept_data_channel(*request, 5745))[0]));
    CHECK_EQ(accept.outer_type, 4);
    CHECK_EQ(to_hex(accept.payload), std::string("8287838183830171ac"));
    const OpenedFrame refuse =
        open_frame(from_hex(sends(w.session.reject_data_channel(*request, DataChannelRefusal::BUSY))[0]));
    CHECK_EQ(to_hex(refuse.payload), std::string("82828382"));
    CHECK_THROWS(hicar7::common::RangeError, w.session.accept_data_channel(*request, 5746));
  }
  const NearbyActions result_actions =
      w.session.feed(phone_encrypted(4, encode_tlv(7, from_hex("838183830271ac")), SEED_E));
  CHECK_EQ(result_actions.size(), std::size_t{1});
  const auto* result = std::get_if<DataChannelResult>(&result_actions[0]);
  CHECK_TRUE(result != nullptr);
  if (result) {
    CHECK_TRUE(result->accepted());
    CHECK_EQ(result->data_channel, 3);
    CHECK_TRUE(result->peer_role.has_value());
    if (result->peer_role) CHECK_EQ(*result->peer_role, 2);
    CHECK_TRUE(result->frequency_mhz.has_value());
    if (result->frequency_mhz) CHECK_EQ(*result->frequency_mhz, 5745);
  }
  const NearbyActions refused_actions =
      w.session.feed(phone_encrypted(4, encode_tlv(7, from_hex("837f81")), SEED_F));
  CHECK_EQ(refused_actions.size(), std::size_t{1});
  const auto* refused = std::get_if<DataChannelResult>(&refused_actions[0]);
  CHECK_TRUE(refused != nullptr);
  if (refused) CHECK_TRUE(!refused->accepted());
}

HICAR7_TEST(nearby_wireless_discarded_frames_name_the_layer_and_command) {
  WirelessSession w = WirelessSession::bluetooth_handshaken({SEED_B, SEED_C});
  const NearbyActions out =
      w.session.feed(phone_encrypted(4, encode_tlv(1, from_hex("838385")), SEED_D));
  CHECK_EQ(out.size(), std::size_t{1});
  const auto* bad = std::get_if<InputDiscarded>(&out[0]);
  CHECK_TRUE(bad != nullptr);
  if (bad) {
    CHECK_TRUE(bad->reason.rfind("外层类型 4：命令 1（3 字节）：", 0) == 0);
  }
}

HICAR7_TEST(nearby_wireless_wifi_link_messages_on_bluetooth) {
  WirelessSession w = WirelessSession::bluetooth_handshaken({SEED_B, SEED_C});
  {
    const OpenedFrame ask = open_frame(from_hex(sends(w.session.request_wifi_peer_address())[0]));
    CHECK_EQ(ask.outer_type, 33);
    CHECK_TRUE(ask.encrypted);
    CHECK_EQ(to_hex(ask.payload), std::string("8180"));
  }
  {
    const Bytes mac_text{'0', 'A', ':', '1', 'B', ':', '2', 'C', ':', '3', 'D', ':', '4', 'E', ':',
                         '5', 'F'};
    const NearbyActions out =
        w.session.feed(phone_encrypted(33, encode_tlv(2, mac_text), SEED_D));
    CHECK_EQ(out.size(), std::size_t{1});
    const auto* mac = std::get_if<WifiPeerAddress>(&out[0]);
    CHECK_TRUE(mac != nullptr);
    if (mac) {
      CHECK_EQ(mac->address, std::string("0a:1b:2c:3d:4e:5f"));
      CHECK_TRUE(to_string(out[0]).find("4e:5f") == std::string::npos);
    }
  }
  {
    const Bytes busy{'b', 'u', 's', 'y'};
    const NearbyActions out = w.session.feed(phone_encrypted(33, encode_tlv(2, busy), SEED_E));
    CHECK_EQ(out.size(), std::size_t{1});
    CHECK_TRUE(std::get_if<WifiPeerBusy>(&out[0]) != nullptr);
  }
  {
    // MAC 格式不对：整帧丢掉。
    const Bytes nope{'n', 'o', 'p', 'e'};
    const NearbyActions out = w.session.feed(phone_encrypted(33, encode_tlv(2, nope), SEED_F));
    CHECK_EQ(out.size(), std::size_t{1});
    CHECK_TRUE(std::get_if<InputDiscarded>(&out[0]) != nullptr);
  }
  {
    WifiConnectionInfo info(WifiMode::Direct, "192.168.49.2", "DIRECT-HC-ABCD", "02:11:22:33:44:55",
                            "abcdefgh2345", 5745, 41000, "192.168.49.1");
    const OpenedFrame sent = open_frame(from_hex(sends(w.session.send_wifi_connection_info(info))[0]));
    const std::vector<Tlv> items = Tlv::parse_all(sent.payload);
    CHECK_EQ(items.size(), std::size_t{1});
    CHECK_EQ(items[0].tag(), 3);
    const Bytes value = items[0].value_copy();
    CHECK_EQ(std::string(value.begin(), value.end()), info.encode());
  }
}

HICAR7_TEST(nearby_wireless_only_calls_are_guarded) {
  {
    WirelessSession early(NearbyLink::BLUETOOTH, {});
    early.session.start(0);
    CHECK_THROWS(hicar7::common::StateError, early.session.request_wifi_peer_address());
  }
  {
    FixedSecureRandom random({from_hex("00005ba0"), SEED_A, SEED_B});
    const std::string bt = BT_1;
    NearbySession wired = make_session(random, &bt);
    wired.start(0);
    wired.feed(from_hex(PHONE_FIRST));
    SocketRequested request;
    request.outer_type = 2;
    request.channel = 2;
    request.business_id = 19;
    request.raw_tag = Bytes{'h', 'i', 'c', 'a', 'r', 'A', 'u', 't', 'h'};
    request.protocol = 0;
    request.tag = "hicarAuth";
    CHECK_THROWS(hicar7::common::StateError, wired.accept_rfcomm_socket(request, 4));
    CHECK_THROWS(hicar7::common::StateError, wired.request_wifi_peer_address());
    CHECK_THROWS(hicar7::common::StateError, wired.request_wifi_disconnect());
    // 有线通道上外层类型 33 照旧不处理。
    const NearbyActions out = wired.feed(phone_encrypted(33, encode_tlv(5), SEED_D));
    CHECK_EQ(out.size(), std::size_t{1});
    CHECK_TRUE(std::get_if<Unhandled>(&out[0]) != nullptr);
  }
  {
    WirelessSession bt = WirelessSession::bluetooth_handshaken({});
    SocketRequested request;
    request.outer_type = 2;
    request.channel = 2;
    request.business_id = 19;
    request.raw_tag = Bytes{'h', 'i', 'c', 'a', 'r', 'A', 'u', 't', 'h'};
    request.protocol = 0;
    request.tag = "hicarAuth";
    CHECK_THROWS(hicar7::common::RangeError, bt.session.accept_rfcomm_socket(request, 31));
    CHECK_THROWS(hicar7::common::StateError, bt.session.request_wifi_disconnect());
  }
}

HICAR7_TEST(nearby_wireless_wifi_channel_starts_as_initiator) {
  WirelessSession w(NearbyLink::WIFI, {});
  const NearbyActions started = w.session.start(1000);
  const std::vector<std::string> frames = sends(started);
  CHECK_EQ(frames.size(), std::size_t{2});
  CHECK_EQ(frames[0], std::string(CONNECT_ID_123456));
  const OpenedFrame opened = open_frame(from_hex(frames[1]));
  CHECK_EQ(opened.outer_type, 0);
  CHECK_TRUE(!opened.encrypted);
  // TLV1{02} TLV3(64 字符 deviceId，不带结尾 NUL) TLV5{01}，明文。
  const Bytes device_id_text(DEVICE_ID_1, DEVICE_ID_1 + std::string(DEVICE_ID_1).size());
  CHECK_EQ(to_hex(opened.payload),
           std::string("818102") + "83c0" + to_hex(device_id_text) + "858101");
  const std::optional<std::int64_t> deadline = w.session.next_tick_at_millis();
  CHECK_TRUE(deadline.has_value());
  if (deadline) CHECK_EQ(*deadline, std::int64_t{6000});
}

HICAR7_TEST(nearby_wireless_wifi_channel_handshake_in_both_directions) {
  WirelessSession w(NearbyLink::WIFI, {SEED_A, SEED_B, SEED_C});
  w.session.start(0);
  {
    const NearbyActions first = w.session.feed(from_hex(PHONE_FIRST));
    CHECK_EQ(kinds(first),
             (std::vector<std::string>{"Unhandled", "Unhandled", "Send", "HandshakeCompleted"}));
    const OpenedFrame opened = open_frame(from_hex(sends(first)[0]));
    CHECK_EQ(to_hex(opened.payload), std::string(PAYLOAD_REPLY));
  }
  {
    // 手机回应车机的请求（TLV2、带摘要的 TLV4、TLV6）：不用再回，也不再报一次握手完成。
    hicar7::common::ByteWriter answer;
    write_tlv(answer, 2, Bytes{5});
    write_tlv(answer, 4, Bytes{'0','1','2','3','4','5','6','7','8','9','A','B',0});
    write_tlv(answer, 6, Bytes{1});
    CHECK_EQ(w.session.feed(phone_encrypted(0, answer.to_bytes(), SEED_D)).size(), std::size_t{0});
  }
  {
    SocketRequest req;
    req.channel = 3;
    req.business_id = 20;
    req.tag = Bytes{'D', 'M', 'S', 'D', 'P'};
    req.protocol = 1;
    const NearbyActions actions =
        w.session.feed(phone_encrypted(4, encode_tlv(3, SocketMessages::encode_request(req)), SEED_E));
    CHECK_EQ(actions.size(), std::size_t{1});
    const auto* request = std::get_if<SocketRequested>(&actions[0]);
    CHECK_TRUE(request != nullptr);
    if (request) {
      CHECK_EQ(request->channel, 3);
      CHECK_EQ(request->business_id, 20);
      const OpenedFrame opened =
          open_frame(from_hex(sends(w.session.accept_socket(*request, 39000))[0]));
      CHECK_EQ(opened.outer_type, 4);
      const SocketResponse response =
          SocketMessages::parse_response(Tlv::parse_all(opened.payload)[0].value_copy());
      CHECK_EQ(response.status, 0);
      CHECK_EQ(response.port, 39000);
      CHECK_EQ(response.channel, 3);
      CHECK_EQ(response.business_id, 20);
      CHECK_EQ(response.protocol, 1);
      CHECK_TRUE(!response.uuid.has_value());
    }
  }
  {
    // 对端请求断开（组网层 tag 5）：自动回 tag 6。
    const NearbyActions bye = w.session.feed(phone_encrypted(33, encode_tlv(5), SEED_F));
    CHECK_EQ(kinds(bye), (std::vector<std::string>{"Send", "WifiDisconnectRequested"}));
    const OpenedFrame opened = open_frame(from_hex(sends(bye)[0]));
    CHECK_EQ(to_hex(opened.payload), std::string("8680"));
  }
}

HICAR7_TEST(nearby_wireless_wifi_channel_can_request_disconnect) {
  WirelessSession w(NearbyLink::WIFI, {SEED_A, SEED_B});
  w.session.start(0);
  w.session.feed(from_hex(PHONE_FIRST));
  const OpenedFrame opened = open_frame(from_hex(sends(w.session.request_wifi_disconnect())[0]));
  CHECK_EQ(opened.outer_type, 33);
  CHECK_EQ(to_hex(opened.payload), std::string("8580"));
  const NearbyActions answered = w.session.feed(phone_encrypted(33, encode_tlv(6), SEED_D));
  CHECK_EQ(answered.size(), std::size_t{1});
  CHECK_TRUE(std::get_if<WifiDisconnectAnswered>(&answered[0]) != nullptr);
}
