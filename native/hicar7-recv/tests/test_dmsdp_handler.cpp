// SPDX-License-Identifier: GPL-3.0-only
// 镜像 OpenHC (GPL-3.0-only) core/dmsdp 的
//   src/test/.../DeviceMessageHandlerTest.kt（全部 9 个用例）
//   + ControlSessionTest.kt 里依赖设备消息分派的用例（deviceRecordsAreDispatchedInOrder、displayPortMustBeExact）。
//
// 交叉向量（PHONE_101 与 5 条本机应答）由脚本从上游 CrossVectors.kt 机械提取后内联在此，见常量上方的出处注释
// —— 几百字符的十六进制手抄必错。
#include "dmsdp/device_message_handler.h"
#include "dmsdp/dmsdp_config.h"
#include "dmsdp/dmsdp_output.h"
#include "dmsdp/dmsdp_session.h"
#include "dmsdp/framing.h"

#include "check.h"
#include "common/aes_ctr.h"
#include "common/bytes.h"
#include "common/error.h"
#include "common/ea.h"
#include "common/identity.h"
#include "common/json.h"

#include "dmsdp_cross_vectors.h"

#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using hicar7::common::AesCtr;
using hicar7::common::Bytes;
using hicar7::common::Ea;
using hicar7::common::from_hex;
using hicar7::common::JsonCodec;
using hicar7::common::JsonValue;
using hicar7::common::MalformedMessage;
using hicar7::common::RandomSource;
using hicar7::common::RangeError;
using hicar7::common::to_hex;
using namespace hicar7::dmsdp;

namespace {

// ── 合成值（上游 TestSupport.kt 的 Synthetic；全是假值）
constexpr const char* kSelfId =
    "0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF";
constexpr const char* kPeerId =
    "FEDCBA9876543210FEDCBA9876543210FEDCBA9876543210FEDCBA9876543210";
constexpr const char* kMac = "0A:1B:2C:3D:4E:5F";
constexpr const char* kLocalIp = "192.0.2.10";
constexpr const char* kPhoneIp = "192.0.2.20";
// 上游 TestSupport.kt:96-98
constexpr const char* kCryptoSelect =
    "SET_PARAMETER * DMSDP/1.0\r\nCSeq: 1\r\nCryptoVer: 1\r\nCryptoSwitch: 222\r\nCryptoAlg: aes128-ctr\r\n";

// ── 交叉向量：CrossVectors.kt 机械提取（未手抄）
// CrossVectors.kt PHONE_101（183 字节）
constexpr const char* kPhone101 =
    "e57b226465766963654964223a20224645444342413938373635343332313046454443424139383736353433323130464544"
    "4342413938373635343332313046454443424139383736353433323130222c202264657669636554797065223a20312c2022"
    "6465766963654e616d65223a2022e59088e68890e6898be69cba222c20226c6f63616c4970223a20223139322e302e322e32"
    "30222c202270726f70657274696573223a207b2235303031223a20747275657d7d";
// CrossVectors.kt DEVICE_101_REPLY_DISPLAY（400 字节）
constexpr const char* kDevice101ReplyDisplay =
    "e57b226465766963654964223a22303132333435363738394142434445463031323334353637383941424344454630313233"
    "34353637383941424344454630313233343536373839414243444546222c226465766963654e616d65223a22e6b58be8af95"
    "e8bda6e69cba20c39c6ec3af222c2264657669636554797065223a342c22626c7565746f6f74684d6163223a2230413a3142"
    "3a32433a33443a34453a3546222c2262744e616d65223a22e6b58be8af95e8bda6e69cba20c39c6ec3af222c226c6f63616c"
    "4970223a223139322e302e322e3130222c2272656d6f74654970223a223139322e302e322e3230222c22706f7274223a2d31"
    "2c22627573696e6573734964223a312c2270726f70657274696573223a7b2231303035223a313238302c2231303036223a34"
    "38302c2231303132223a313932302c2231303133223a3732302c2231303131223a3234302c2231303135223a33302c223130"
    "3134223a312c2231303136223a36302c2231303137223a383030303030302c2232303033223a224142434445463031227d7d";
// CrossVectors.kt DEVICE_101_REPLY_PLAIN（275 字节）
constexpr const char* kDevice101ReplyPlain =
    "e57b226465766963654964223a22303132333435363738394142434445463031323334353637383941424344454630313233"
    "34353637383941424344454630313233343536373839414243444546222c226465766963654e616d65223a224f70656e4843"
    "222c2264657669636554797065223a342c22626c7565746f6f74684d6163223a2230413a31423a32433a33443a34453a3546"
    "222c2262744e616d65223a224f70656e4843222c226c6f63616c4970223a223139322e302e322e3130222c2272656d6f7465"
    "4970223a223139322e302e322e3230222c22706f7274223a2d312c22627573696e6573734964223a312c2270726f70657274"
    "696573223a7b2232303033223a224142434445463031227d7d";
// CrossVectors.kt DEVICE_101_REPLY_MIN（349 字节）
constexpr const char* kDevice101ReplyMin =
    "e57b226465766963654964223a22303132333435363738394142434445463031323334353637383941424344454630313233"
    "34353637383941424344454630313233343536373839414243444546222c226465766963654e616d65223a224f70656e4843"
    "222c2264657669636554797065223a342c22626c7565746f6f74684d6163223a2230413a31423a32433a33443a34453a3546"
    "222c2262744e616d65223a224f70656e4843222c226c6f63616c4970223a223139322e302e322e3130222c2272656d6f7465"
    "4970223a223139322e302e322e3230222c22706f7274223a2d312c22627573696e6573734964223a312c2270726f70657274"
    "696573223a7b2231303035223a3830302c2231303036223a3438302c2231303132223a3830302c2231303133223a3438302c"
    "2231303131223a3136302c2231303135223a36302c2231303134223a312c2232303033223a224142434445463031227d7d";
// CrossVectors.kt DEVICE_102_DISPLAY（214 字节）
constexpr const char* kDevice102Display =
    "e67b226465766963654964223a22303132333435363738394142434445463031323334353637383941424344454630313233"
    "34353637383941424344454630313233343536373839414243444546222c226465766963654e616d65223a22e6b58be8af95"
    "e8bda6e69cba20c39c6ec3af222c227365727669636554797065223a382c22736572766963654964223a22646973706c6179"
    "31222c2270726f70657274696573223a7b2234303031223a312e352c2231303039223a313932302c2231303130223a373230"
    "7d2c22737461747573223a7b7d7d";
// CrossVectors.kt DEVICE_102_DISPLAY_MIN (201 字节)
constexpr const char* kDevice102DisplayMin =
    "e67b226465766963654964223a22303132333435363738394142434445463031323334353637383941424344454630313233"
    "34353637383941424344454630313233343536373839414243444546222c226465766963654e616d65223a224f70656e4843"
    "222c227365727669636554797065223a382c22736572766963654964223a22646973706c617931222c2270726f7065727469"
    "6573223a7b2234303031223a312e302c2231303039223a3830302c2231303130223a3438307d2c22737461747573223a7b7d"
    "7d";

Bytes hex(const std::string& text) { return from_hex(text); }

Bytes text_bytes(const std::string& text) { return Bytes(text.begin(), text.end()); }

std::string to_text(const Bytes& bytes) { return std::string(bytes.begin(), bytes.end()); }

Bytes cat(const Bytes& first, const Bytes& second) {
  Bytes out = first;
  out.insert(out.end(), second.begin(), second.end());
  return out;
}

std::string replace_all(std::string text, const std::string& from, const std::string& to) {
  if (from.empty()) return text;
  std::size_t at = 0;
  while ((at = text.find(from, at)) != std::string::npos) {
    text.replace(at, from.size(), to);
    at += to.size();
  }
  return text;
}

hicar7::common::HostIdentity synthetic_host(const std::string& name = "测试车机 Ünï") {
  return hicar7::common::HostIdentity::make("ABCDEF", "01", "OpenHC", name);
}

// 上游 TestSupport.kt:32-35 的 Synthetic.DISPLAY
DisplayConfig synthetic_display() {
  return DisplayConfig(1920, 720, 1.5, 240, 30, 1280, 480, CODEC_H264, 60, 8000000);
}

DmsdpConfig synthetic_config(std::optional<DisplayConfig> display = synthetic_display(),
                             const std::string& name = "测试车机 Ünï",
                             std::vector<ServiceConfig> additional_services = {},
                             std::optional<SpeakerConfig> speaker = std::nullopt,
                             std::optional<std::string> phone_version = std::nullopt) {
  return DmsdpConfig(synthetic_host(name), kSelfId, kMac, kLocalIp, kPhoneIp, true, 160, 0,
                     phone_version.value_or(std::string()), std::move(display), std::move(speaker),
                     std::nullopt, std::move(additional_services));
}

Bytes synthetic_key() {
  Bytes key(16);
  for (int i = 0; i < 16; ++i) key[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i);
  return key;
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

private:
  std::size_t index_ = 0;
};

// 模拟手机：自己的 IV，不消耗会话的随机序列（上游 TestSupport.kt:57-94）。
class Phone {
public:
  Bytes encrypted_frame(const Bytes& plain) {
    const Bytes iv = next_iv();
    Bytes out(AesCtr::IV_BYTES + plain.size());
    for (std::size_t i = 0; i < AesCtr::IV_BYTES; ++i) out[i] = iv[i];
    cipher_.transform(iv.data(), iv.size(), 0, plain.data(), plain.size(), 0, plain.size(),
                      out.data(), out.size(), AesCtr::IV_BYTES);
    return ControlFrames::encode(ControlFrames::FLAG_ENCRYPTED, out);
  }

  Bytes plain_frame(const std::string& text) {
    return ControlFrames::encode(ControlFrames::FLAG_PLAIN, text_bytes(text));
  }

  Bytes encrypted_record(std::uint32_t module, std::int32_t type, const Bytes& data) {
    return encrypted_frame(DeviceRecords::encode(module, type, data));
  }

  Bytes open_control_frame(const Bytes& frame) {
    const std::size_t length = (static_cast<std::size_t>(frame[1]) << 8) | frame[2];
    if (frame.size() != length + 3) throw std::runtime_error("控制帧长度字段不符");
    Bytes payload(frame.begin() + 3, frame.end());
    if (frame[0] == ControlFrames::FLAG_ENCRYPTED) return cipher_.open(payload);
    return payload;
  }

private:
  Bytes next_iv() {
    iv_counter_ += 1;
    Bytes iv(16);
    for (int i = 0; i < 16; ++i) {
      iv[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(0xC0 + iv_counter_ + i);
    }
    return iv;
  }

  AesCtr cipher_{synthetic_key()};
  int iv_counter_ = 0;
};

// ── 处理一条设备命令，收集应答与事件（对应上游 DeviceMessageHandlerTest.Result）
struct HandlerResult {
  std::vector<Bytes> replies;
  DmsdpOutputs events;
};

HandlerResult run(DeviceMessageHandler& handler, const Bytes& data) {
  HandlerResult result;
  handler.handle(
      data, [&result](const Bytes& reply) { result.replies.push_back(reply); }, result.events);
  return result;
}

template <typename T>
const T& event_at(const DmsdpOutputs& events, std::size_t index) {
  if (index >= events.size()) {
    throw std::runtime_error("事件数量不足: " + std::to_string(events.size()));
  }
  const T* value = std::get_if<T>(&events[index]);
  if (value == nullptr) {
    throw std::runtime_error("第 " + std::to_string(index) + " 项不是期望的事件类型");
  }
  return *value;
}

// 上游 DeviceMessageHandlerTest.kt:30-40 的 phone101 构造器
Bytes phone_101(const std::vector<std::pair<std::string, std::string>>& changes = {}) {
  std::vector<std::pair<std::string, std::string>> fields = {
      {"deviceId", std::string("\"") + kPeerId + "\""},
      {"deviceType", "1"},
      {"deviceName", "\"合成手机\""},
      {"properties", "{\"5001\": true}"},
  };
  for (const auto& change : changes) {
    bool replaced = false;
    for (auto& field : fields) {
      if (field.first == change.first) {
        field.second = change.second;
        replaced = true;
      }
    }
    if (!replaced) fields.push_back(change);
  }
  std::string json = "{";
  for (std::size_t i = 0; i < fields.size(); ++i) {
    if (i > 0) json += ", ";
    json += "\"" + fields[i].first + "\": " + fields[i].second;
  }
  json += "}";
  return cat(hex("e5"), text_bytes(json));
}

// 本机应答（EA 命令号 ‖ JSON）→ JSON 对象
JsonValue json_of_command_reply(const Bytes& reply) {
  const DeviceMessageHandler::Decoded command =
      DeviceMessageHandler::decode_complete(reply, 0, "本机应答");
  const std::string text = std::string(reply.begin() + static_cast<std::ptrdiff_t>(command.next),
                                      reply.end());
  return JsonCodec::parse(text, "本机应答");
}

const JsonValue& member(const JsonValue& object, const std::string& key) {
  const JsonValue* value = object.find(key);
  if (value == nullptr) throw std::runtime_error("JSON 里没有成员: " + key);
  return *value;
}

// 走完业务 20 协商、OPTIONS 与加密选择的会话（镜像 test_dmsdp_session.cpp 的 Harness）。
struct SessionHarness {
  SessionHarness() : session_(synthetic_config(), synthetic_key(), random_) {
    session_.feed(DmsdpChannel::SESSION, hex(dmsdp_cross::kSessionNegRequest), 0);
    session_.control_listener_ready(40001);
    session_.on_connected(DmsdpChannel::CONTROL, 1000);
    session_.feed(DmsdpChannel::CONTROL,
                  phone_.plain_frame(std::string(kCryptoSelect) + "\r\n"), 1000);
  }

  DmsdpSession& session() { return session_; }
  Phone& phone() { return phone_; }

private:
  SequenceRandom random_;
  Phone phone_;
  DmsdpSession session_;
};

} // namespace

// ── DeviceMessageHandlerTest.kt:localDeviceInfoMatchesCrossVectors
HICAR7_TEST(handler_local_device_info_matches_cross_vectors) {
  {
    DmsdpConfig config = synthetic_config();
    DeviceMessageHandler handler(config);
    const HandlerResult result = run(handler, hex(kPhone101));
    CHECK_EQ(result.replies.size(), std::size_t{1});
    CHECK_EQ(to_hex(result.replies[0]), std::string(kDevice101ReplyDisplay));
  }
  {
    DmsdpConfig config = synthetic_config(std::nullopt, "OpenHC");
    DeviceMessageHandler handler(config);
    const HandlerResult result = run(handler, hex(kPhone101));
    CHECK_EQ(result.replies.size(), std::size_t{1});
    CHECK_EQ(to_hex(result.replies[0]), std::string(kDevice101ReplyPlain));
  }
  {
    const DisplayConfig minimal(800, 480, 1.0, 160, 60);
    DmsdpConfig config = synthetic_config(minimal, "OpenHC");
    DeviceMessageHandler exchange(config);
    CHECK_EQ(to_hex(run(exchange, hex(kPhone101)).replies[0]), std::string(kDevice101ReplyMin));
    CHECK_EQ(to_hex(run(exchange, hex("e80027ffff")).replies[0]), std::string(kDevice102DisplayMin));
  }
  {
    DmsdpConfig config = synthetic_config();
    DeviceMessageHandler exchange(config);
    CHECK_EQ(to_hex(run(exchange, hex("e800000008")).replies[0]), std::string(kDevice102Display));
  }
}

// ── DeviceMessageHandlerTest.kt:localDeviceJsonTypes
HICAR7_TEST(handler_local_device_json_types) {
  DmsdpConfig config = synthetic_config();
  DeviceMessageHandler handler(config);
  {
    const Bytes reply = run(handler, hex(kPhone101)).replies[0];
    const JsonValue json = json_of_command_reply(reply);
    CHECK_EQ(member(json, "deviceType").text(), std::string("4"));
    CHECK_EQ(member(json, "port").text(), std::string("-1"));
    CHECK_EQ(member(json, "businessId").text(), std::string("1"));
    CHECK_EQ(member(member(json, "properties"), "2003").text(), std::string("ABCDEF01"));
  }
  {
    const Bytes reply = run(handler, hex("e800000008")).replies[0];
    const JsonValue json = json_of_command_reply(reply);
    CHECK_EQ(member(member(json, "properties"), "4001").text(), std::string("1.5"));
    CHECK_EQ(member(member(json, "properties"), "1009").text(), std::string("1920"));
  }
  {
    const DisplayConfig integral(800, 480, 2.0, 320, 30);
    DmsdpConfig integral_config = synthetic_config(integral);
    DeviceMessageHandler integral_handler(integral_config);
    const Bytes reply = run(integral_handler, hex("e800000008")).replies[0];
    const std::string text = to_text(reply);
    CHECK_TRUE(text.find("\"4001\":2.0") != std::string::npos); // 整数值也带小数点
  }
}

// ── DeviceMessageHandlerTest.kt:deviceInfoIsAnsweredOnceAndIdentityIsPinned
HICAR7_TEST(handler_device_info_answered_once_and_identity_pinned) {
  DmsdpConfig config = synthetic_config();
  DeviceMessageHandler handler(config);
  {
    const HandlerResult first = run(handler, phone_101());
    CHECK_EQ(first.replies.size(), std::size_t{1});
    const PeerDeviceInfoEvent& event = event_at<PeerDeviceInfoEvent>(first.events, 0);
    CHECK_EQ(event.device_id, std::string(kPeerId));
    CHECK_EQ(event.device_type, std::int64_t{1});
    CHECK_TRUE(member(member(event.device, "properties"), "5001").is_bool()); // 未知属性原样保留
    CHECK_TRUE(member(member(event.device, "properties"), "5001").as_bool());
    CHECK_TRUE(describe(first.events[0]).find(kPeerId) == std::string::npos); // 标识不进日志
  }
  {
    const HandlerResult again = run(handler, phone_101({{"deviceName", "\"改名\""}}));
    CHECK_TRUE(again.replies.empty()); // 同一连接只回一次本机 101
    const PeerDeviceInfoEvent& event = event_at<PeerDeviceInfoEvent>(again.events, 0);
    CHECK_EQ(member(event.device, "deviceName").text(), std::string("改名"));
  }
  CHECK_THROWS(MalformedMessage,
               run(handler, phone_101({{"deviceId", std::string("\"") + kSelfId + "\""}})));
}

// ── DeviceMessageHandlerTest.kt:serviceRequestAnswersOnlyDeclaredServices
HICAR7_TEST(handler_service_request_answers_only_declared_services) {
  DmsdpConfig config = synthetic_config();
  DeviceMessageHandler handler(config);
  {
    const HandlerResult result = run(handler, hex("e80027ffff"));
    const ServicesRequestedEvent& event = event_at<ServicesRequestedEvent>(result.events, 0);
    CHECK_EQ(event.answered_service_ids.size(), std::size_t{1});
    CHECK_EQ(event.answered_service_ids[0], std::string("display1"));
  }
  for (const char* mask : {"e800000007", "e800000000"}) {
    const HandlerResult result = run(handler, hex(mask));
    CHECK_TRUE(result.replies.empty());
    CHECK_TRUE(event_at<ServicesRequestedEvent>(result.events, 0).answered_service_ids.empty());
  }
  {
    DmsdpConfig no_display_config = synthetic_config(std::nullopt);
    DeviceMessageHandler no_display(no_display_config);
    CHECK_TRUE(run(no_display, hex("e8ffffffff")).replies.empty()); // 默认不声明显示
    const JsonValue properties = member(no_display.local_device_object(), "properties");
    CHECK_EQ(JsonCodec::encode_compact(properties), std::string("{\"2003\":\"ABCDEF01\"}"));
  }
}

// ── DeviceMessageHandlerTest.kt:additionalServicesAreDeclaredByTheirTypeBit
HICAR7_TEST(handler_additional_services_are_declared_by_their_type_bit) {
  JsonValue speaker_properties = JsonValue::make_object();
  speaker_properties.put("2003", JsonValue::make_string(""));
  ServiceConfig speaker(SERVICE_TYPE_SPEAKER, SPEAKER_SERVICE_ID, std::move(speaker_properties));

  DmsdpConfig config = synthetic_config(synthetic_display(), "测试车机 Ünï", {speaker});
  DeviceMessageHandler handler(config);

  const HandlerResult both = run(handler, hex("e80000000c"));
  const ServicesRequestedEvent& event = event_at<ServicesRequestedEvent>(both.events, 0);
  CHECK_EQ(event.answered_service_ids.size(), std::size_t{2});
  CHECK_EQ(event.answered_service_ids[0], std::string("display1"));
  CHECK_EQ(event.answered_service_ids[1], std::string("speaker1"));
  CHECK_EQ(both.replies.size(), std::size_t{2});
  // 第二条应答的 JSON 逐字对齐（含 deviceName 的非 ASCII 与 status 空对象）
  const DeviceMessageHandler::Decoded command =
      DeviceMessageHandler::decode_complete(both.replies[1], 0, "本机应答");
  const std::string body =
      std::string(both.replies[1].begin() + static_cast<std::ptrdiff_t>(command.next),
                  both.replies[1].end());
  CHECK_EQ(body, std::string("{\"deviceId\":\"") + kSelfId +
                     "\",\"deviceName\":\"测试车机 Ünï\",\"serviceType\":4,\"serviceId\":"
                     "\"speaker1\",\"properties\":{\"2003\":\"\"},\"status\":{}}");
  CHECK_EQ(run(handler, hex("e800000004")).replies.size(), std::size_t{1});

  // serviceId 不能与已声明（display1）重复
  JsonValue empty = JsonValue::make_object();
  CHECK_THROWS(RangeError,
               synthetic_config(synthetic_display(), "测试车机 Ünï",
                                {ServiceConfig(SERVICE_TYPE_DISPLAY, DISPLAY_SERVICE_ID,
                                               std::move(empty))}));
}

// ── DeviceMessageHandlerTest.kt:peerServiceStatusAndDisconnectNotifications
HICAR7_TEST(handler_peer_service_status_and_disconnect_notifications) {
  DmsdpConfig config = synthetic_config();
  DeviceMessageHandler handler(config);
  {
    const std::string service = std::string("{\"deviceId\":\"") + kPeerId +
                                "\",\"serviceType\":8,\"serviceId\":\"remote\","
                                "\"properties\":{},\"status\":{}}";
    const HandlerResult info = run(handler, cat(hex("e6"), text_bytes(service)));
    CHECK_TRUE(info.replies.empty());
    const PeerServiceInfoEvent& event = event_at<PeerServiceInfoEvent>(info.events, 0);
    CHECK_EQ(event.service_type, std::int64_t{8});
    CHECK_EQ(event.service_id, std::string("remote"));
  }
  {
    const std::vector<ServiceConfig> services = handler.local_services();
    CHECK_EQ(services.size(), std::size_t{1});
    const Bytes status = JsonCodec::encode_to_utf8(handler.service_object(services[0]));
    for (std::int32_t action : {202, -123456}) {
      Bytes body(4);
      put_s32_be(body.data(), 0, action);
      const HandlerResult result = run(handler, cat(hex("e7"), cat(body, status)));
      CHECK_TRUE(result.replies.empty()); // 103 不应答
      const ServiceStatusChangedEvent& event =
          event_at<ServiceStatusChangedEvent>(result.events, 0);
      CHECK_EQ(event.action, action);
      CHECK_EQ(event.service_id, std::string("display1"));
    }
  }
  {
    const std::vector<std::int32_t> reasons = {0, 2, -1, std::numeric_limits<std::int32_t>::min(),
                                               std::numeric_limits<std::int32_t>::max()};
    for (std::int32_t reason : reasons) {
      Bytes body(4);
      put_s32_be(body.data(), 0, reason);
      const HandlerResult result = run(handler, cat(hex("e9"), body));
      CHECK_TRUE(result.replies.empty()); // 105 不应答
      CHECK_EQ(event_at<DisconnectTypeNotifiedEvent>(result.events, 0).disconnect_type, reason);
    }
  }
}

// ── DeviceMessageHandlerTest.kt:unknownCommandsAreReportedNotAnswered
HICAR7_TEST(handler_unknown_commands_are_reported_not_answered) {
  for (int command : {106, 110, 0, 0x3FFF}) {
    DmsdpConfig config = synthetic_config();
    DeviceMessageHandler handler(config);
    const HandlerResult result = run(handler, cat(Ea::encode(command), hex("00000000")));
    CHECK_TRUE(result.replies.empty());
    const UnsupportedDeviceCommandEvent& event =
        event_at<UnsupportedDeviceCommandEvent>(result.events, 0);
    CHECK_EQ(event.command, command);
    CHECK_EQ(event.body.size(), std::size_t{4});
  }
}

// ── DeviceMessageHandlerTest.kt:malformedBodiesAreRejected
HICAR7_TEST(handler_malformed_bodies_are_rejected) {
  const std::string service_json =
      "{\"deviceId\":\"x\",\"serviceId\":\"y\",\"serviceType\":8,\"deviceName\":\"n\"}";
  std::vector<std::pair<std::string, Bytes>> cases;
  cases.emplace_back("空数据", Bytes{});
  cases.emplace_back("未结束的 EA", hex("65"));
  cases.emplace_back("4 字节 EA", hex("01010101"));
  cases.emplace_back("空对象", cat(hex("e5"), text_bytes("{}")));
  cases.emplace_back("数组", cat(hex("e5"), text_bytes("[]")));
  cases.emplace_back("坏 JSON", cat(hex("e5"), text_bytes("{")));
  cases.emplace_back("坏 UTF-8", cat(hex("e5"), hex("ff")));
  cases.emplace_back("deviceType 是布尔", phone_101({{"deviceType", "true"}}));
  cases.emplace_back("deviceType 是浮点", phone_101({{"deviceType", "1.0"}}));
  cases.emplace_back("deviceType 是字符串", phone_101({{"deviceType", "\"1\""}}));
  cases.emplace_back("deviceId 为空", phone_101({{"deviceId", "\"\""}}));
  cases.emplace_back("properties 是数组", phone_101({{"properties", "[]"}}));
  cases.emplace_back("104 只有 3 字节", hex("e8000008"));
  cases.emplace_back("104 多 1 字节", hex("e80000000800"));
  cases.emplace_back("103 没有 JSON", hex("e7000000ca"));
  cases.emplace_back("103 截断", hex("e7000000"));
  cases.emplace_back("103 缺 deviceName",
                     cat(hex("e7000000ca"),
                         text_bytes(replace_all(service_json, ",\"deviceName\":\"n\"", ""))));
  cases.emplace_back("103 serviceType 是布尔",
                     cat(hex("e7000000ca"), text_bytes(replace_all(service_json, "8", "true"))));
  cases.emplace_back("102 status 是数组",
                     cat(hex("e6"), text_bytes(replace_all(service_json, "}", ",\"status\":[]}"))));
  cases.emplace_back("105 长度不对", hex("e9000000"));
  cases.emplace_back("105 多字节", hex("e90000000000"));

  for (const auto& entry : cases) {
    DmsdpConfig config = synthetic_config();
    DeviceMessageHandler handler(config);
    CHECK_THROWS(MalformedMessage, run(handler, entry.second));
  }
}

// ── DeviceMessageHandlerTest.kt:duplicateJsonKeysKeepLastValue
HICAR7_TEST(handler_duplicate_json_keys_keep_last_value) {
  DmsdpConfig config = synthetic_config();
  DeviceMessageHandler handler(config);
  const std::string json =
      std::string("{\"deviceId\":\"") + kPeerId + "\",\"deviceType\":1,\"deviceType\":2}";
  const HandlerResult result = run(handler, cat(hex("e5"), text_bytes(json)));
  CHECK_EQ(event_at<PeerDeviceInfoEvent>(result.events, 0).device_type, std::int64_t{2});
}

// ── DeviceMessageHandlerTest.kt:parseErrorsDoNotCarryPeerData
HICAR7_TEST(handler_parse_errors_do_not_carry_peer_data) {
  DmsdpConfig config = synthetic_config();
  DeviceMessageHandler handler(config);
  const Bytes bad =
      cat(hex("e5"), text_bytes(std::string("{\"deviceId\":\"") + kPeerId + "\",\"deviceType\":}"));
  bool threw = false;
  std::string message;
  try {
    (void)run(handler, bad);
  } catch (const MalformedMessage& error) {
    threw = true;
    message = error.what();
  }
  CHECK_TRUE(threw);
  CHECK_TRUE(message.find(std::string(kPeerId).substr(0, 16)) == std::string::npos);
}

// ── ControlSessionTest.kt:deviceRecordsAreDispatchedInOrder
HICAR7_TEST(session_dispatches_device_records_in_order) {
  SessionHarness harness;
  CHECK_TRUE(harness.session().is_encrypted());
  Phone& phone = harness.phone();
  const Bytes payload =
      cat(phone.encrypted_record(3, 110, hex("58")),
          cat(phone.encrypted_record(3, -1, hex("e900000002")),
              cat(phone.encrypted_record(1, 17, text_bytes("{\"cmdId\":\"9\"}")),
                  cat(phone.encrypted_record(5, -1, cat(hex("e5"), Ea::encode(40078))),
                      phone.encrypted_record(1, 546, text_bytes("{}"))))));
  const DmsdpOutputs out = harness.session().feed(DmsdpChannel::CONTROL, payload, 1000);
  CHECK_EQ(out.size(), std::size_t{5});
  CHECK_EQ(event_at<UnhandledDeviceDataEvent>(out, 0).type, 110);
  CHECK_EQ(event_at<DisconnectTypeNotifiedEvent>(out, 1).disconnect_type, 2);
  CHECK_EQ(event_at<UnhandledDeviceDataEvent>(out, 2).type, 17);
  CHECK_EQ(event_at<DisplayPortAnnouncedEvent>(out, 3).port, 40078);
  CHECK_EQ(event_at<UnhandledDeviceDataEvent>(out, 4).type, 546);

  // 半条记录：**明文**记录被截断（长度字段声明 5 字节数据、实际只有 1 字节），
  // 但外层控制帧是完整的 —— 这样格式错误才会暴露（截断外层帧只会被当成半包继续等）。
  SessionHarness broken;
  Bytes truncated = DeviceRecords::encode(3, -1, hex("e900000002"));
  truncated.resize(12);
  CHECK_THROWS(
      MalformedMessage,
      broken.session().feed(DmsdpChannel::CONTROL, broken.phone().encrypted_frame(truncated), 1000));
}

// ── 本任务的关键验收：加密控制连接上"手机 104 请求 → 车机回 102"
HICAR7_TEST(session_service_request_answers_service_info_over_control) {
  SessionHarness harness;
  const DmsdpOutputs out = harness.session().feed(
      DmsdpChannel::CONTROL, harness.phone().encrypted_record(3, -1, hex("e800000008")), 1000);
  CHECK_EQ(out.size(), std::size_t{2}); // 先应答，再 ServicesRequested 事件（与上游 reply/emit 顺序一致）

  const SendAction& send = event_at<SendAction>(out, 0);
  CHECK_EQ(send.channel, DmsdpChannel::CONTROL);
  const std::vector<DeviceRecord> records =
      DeviceRecords::parse_all(harness.phone().open_control_frame(send.bytes));
  CHECK_EQ(records.size(), std::size_t{1});
  CHECK_EQ(records[0].module, std::uint32_t{3});
  CHECK_EQ(records[0].type, std::int32_t{-1});
  CHECK_EQ(to_hex(records[0].data), std::string(kDevice102Display)); // 与交叉向量逐字节一致

  const ServicesRequestedEvent& event = event_at<ServicesRequestedEvent>(out, 1);
  CHECK_EQ(event.mask, std::uint32_t{8});
  CHECK_EQ(event.answered_service_ids.size(), std::size_t{1});
  CHECK_EQ(event.answered_service_ids[0], std::string("display1"));
}

// ── ControlSessionTest.kt:displayPortMustBeExact
HICAR7_TEST(session_display_port_must_be_exact) {
  const std::vector<std::pair<std::string, int>> good = {
      {"e581", 1}, {"e5ff", 127}, {"e50081", 128}, {"e57f7f83", 65535}};
  for (const auto& entry : good) {
    SessionHarness harness;
    const DmsdpOutputs out = harness.session().feed(
        DmsdpChannel::CONTROL, harness.phone().encrypted_record(5, -1, hex(entry.first)), 1000);
    CHECK_EQ(out.size(), std::size_t{1});
    CHECK_EQ(event_at<DisplayPortAnnouncedEvent>(out, 0).port, entry.second);
  }
  for (const char* bad : {"e5", "e580", "e5000084", "e58181", "e5000000"}) {
    SessionHarness harness;
    CHECK_THROWS(MalformedMessage, harness.session().feed(
                                       DmsdpChannel::CONTROL,
                                       harness.phone().encrypted_record(5, -1, hex(bad)), 1000));
  }
  {
    // 命令不是 101：按未支持交出（不抛）
    SessionHarness harness;
    const DmsdpOutputs out = harness.session().feed(
        DmsdpChannel::CONTROL, harness.phone().encrypted_record(5, -1, hex("e681")), 1000);
    CHECK_EQ(out.size(), std::size_t{1});
    const UnsupportedDeviceCommandEvent& event = event_at<UnsupportedDeviceCommandEvent>(out, 0);
    CHECK_EQ(event.command, 102);
    CHECK_EQ(event.module, std::uint32_t{5});
  }
}
