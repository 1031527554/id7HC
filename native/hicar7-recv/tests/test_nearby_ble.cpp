// SPDX-License-Identifier: GPL-3.0-only
// 镜像 OpenHC (GPL-3.0-only) core/nearby 的 BleAdvertisementTest.kt 与 NearbyGattTest.kt：
// BLE 广播载荷逐字节核对（车型编号、序列号都是合成值），以及 GATT 布局与回应规则。
// 另加一组 `BleTransport` 端口的自检（平台 BLE 本身不在本轮范围）。
#include "nearby/ble_advertisement.h"
#include "nearby/gatt.h"

#include "check.h"
#include "common/bytes.h"
#include "common/error.h"
#include "common/identity.h"
#include "nearby/nearby_session.h"

#include <string>

using hicar7::common::Bytes;
using hicar7::common::from_hex;
using hicar7::common::HostIdentity;
using hicar7::common::RangeError;
using hicar7::common::to_hex;
using hicar7::nearby::BleAdvertisement;
using hicar7::nearby::GattCharacteristic;
using hicar7::nearby::NearbyGatt;
using hicar7::nearby::NearbyGattResponder;
using hicar7::nearby::NullBleTransport;
using hicar7::nearby::Uuid;

namespace {

HostIdentity host_of(const char* model, const char* sub) {
  return HostIdentity::make(model, sub, "OpenHC", "OpenHC Car");
}

const char* kPhone = "02:00:00:00:00:01";
const char* kOther = "02:00:00:00:00:02";

Uuid custom_uuid(const char* hex) { return from_hex(hex); }

} // namespace

// ── 广播载荷（BleAdvertisementTest）

HICAR7_TEST(ble_payload_default_is_eleven_bytes_in_tag_order) {
  const Bytes payload = BleAdvertisement::payload(host_of("ABCDEF", "01"), 0x5A);
  CHECK_EQ(payload.size(), BleAdvertisement::PAYLOAD_LENGTH);
  // 版本 01、01、能力 01、03 + 车型前 3 字节、04 + 子编号、10 + 序列号
  CHECK_EQ(to_hex(payload), std::string("01010103abcdef0401105a"));
}

HICAR7_TEST(ble_payload_splits_model_id_six_plus_two) {
  const Bytes payload = BleAdvertisement::payload(host_of("123456", "78"), 0);
  CHECK_EQ(to_hex(payload), std::string("0101010312345604781000"));
}

HICAR7_TEST(ble_air_data_is_flags_then_service_data_under_fdee) {
  const Bytes payload = BleAdvertisement::payload(host_of("ABCDEF", "01"), 0x5A);
  const Bytes air = BleAdvertisement::legacy_advertising_data(payload);
  // Flags（一般可发现）+ 长度 0E、类型 16、UUID 小端 EE FD + 载荷
  CHECK_EQ(to_hex(air), std::string("0201020e16eefd01010103abcdef0401105a"));
  CHECK_EQ(air.size(), std::size_t{18});
}

HICAR7_TEST(ble_service_data_uuid_is_the_sixteen_bit_fdee) {
  CHECK_EQ(BleAdvertisement::SERVICE_DATA_UUID16, std::uint16_t{0xFDEE});
}

HICAR7_TEST(ble_random_address_variant_changes_ability_and_appends_marker) {
  const Bytes payload = BleAdvertisement::payload(host_of("ABCDEF", "01"), 0x5A,
                                                  BleAdvertisement::Options::with_random_address());
  CHECK_EQ(to_hex(payload), std::string("01010f03abcdef0401105aff01"));
}

HICAR7_TEST(ble_tx_power_goes_after_sequence_and_before_random_marker) {
  const Bytes power = BleAdvertisement::payload(host_of("ABCDEF", "01"), 0x5A,
                                               BleAdvertisement::Options::with_tx_power(-7));
  CHECK_EQ(to_hex(power), std::string("01010103abcdef0401105a11f9"));
  const BleAdvertisement::Options both(/*declare_random_address=*/true, /*tx_power_dbm=*/4);
  const Bytes combined = BleAdvertisement::payload(host_of("ABCDEF", "01"), 0x5A, both);
  CHECK_EQ(to_hex(combined), std::string("01010f03abcdef0401105a1104ff01"));
  CHECK_EQ(BleAdvertisement::legacy_advertising_data(combined).size(), std::size_t{22});
}

HICAR7_TEST(ble_sequence_wraps_and_is_range_checked) {
  CHECK_EQ(BleAdvertisement::next_sequence(0), 1);
  CHECK_EQ(BleAdvertisement::next_sequence(0xFF), 0);
  const Bytes payload = BleAdvertisement::payload(host_of("ABCDEF", "01"), 0xFF);
  CHECK_EQ(to_hex(Bytes(payload.begin() + 9, payload.end())), std::string("10ff"));
  CHECK_THROWS(RangeError, BleAdvertisement::payload(host_of("ABCDEF", "01"), 256));
  CHECK_THROWS(RangeError, BleAdvertisement::payload(host_of("ABCDEF", "01"), -1));
  CHECK_THROWS(RangeError, (BleAdvertisement::Options(false, 128)));
  CHECK_THROWS(RangeError, (BleAdvertisement::Options(false, -128)));
}

HICAR7_TEST(ble_air_data_longer_than_legacy_limit_is_rejected) {
  CHECK_THROWS(RangeError, BleAdvertisement::legacy_advertising_data(Bytes(25, 0xAA)));
  // 24 字节载荷正好 31 字节
  CHECK_EQ(BleAdvertisement::legacy_advertising_data(Bytes(24, 0xAA)).size(), std::size_t{31});
}

// ── GATT 布局（NearbyGattTest）

HICAR7_TEST(gatt_layout_has_two_services_in_add_order) {
  const auto& services = NearbyGatt::services();
  CHECK_EQ(services.size(), std::size_t{2});
  CHECK_EQ(NearbyGatt::short_uuid(services[0].uuid), std::string("FE35"));
  CHECK_EQ(NearbyGatt::short_uuid(services[1].uuid), std::string("046A"));
  CHECK_EQ(services[0].characteristics.size(), std::size_t{4});
  CHECK_EQ(NearbyGatt::short_uuid(services[0].characteristics[0].uuid), std::string("2A00"));
  CHECK_EQ(NearbyGatt::short_uuid(services[0].characteristics[1].uuid), std::string("2A01"));
  CHECK_EQ(NearbyGatt::short_uuid(services[0].characteristics[2].uuid), std::string("2A02"));
  CHECK_EQ(NearbyGatt::short_uuid(services[0].characteristics[3].uuid), std::string("2A03"));
  CHECK_EQ(services[1].characteristics.size(), std::size_t{1});
  CHECK_EQ(NearbyGatt::short_uuid(services[1].characteristics[0].uuid), std::string("046C"));
  // 主服务必须与蓝牙控制通道的 RFCOMM 服务 UUID 一致
  const Bytes rfcomm_service = from_hex("0000fe3500001000800000805f9b34fb");
  CHECK_TRUE(NearbyGatt::service() == rfcomm_service);
}

HICAR7_TEST(gatt_characteristic_properties_and_client_config) {
  const GattCharacteristic* exchange = NearbyGatt::characteristic(NearbyGatt::exchange());
  CHECK_TRUE(exchange != nullptr);
  if (exchange != nullptr) {
    CHECK_EQ(exchange->properties, std::uint8_t{0x0A});
    CHECK_TRUE(exchange->readable && exchange->writable);
    CHECK_TRUE(!exchange->has_client_config());
  }

  const GattCharacteristic* notification = NearbyGatt::characteristic(NearbyGatt::notification());
  CHECK_TRUE(notification != nullptr);
  if (notification != nullptr) {
    CHECK_EQ(notification->properties, std::uint8_t{0x30});
    CHECK_TRUE(notification->client_config.has_value());
    CHECK_EQ(to_hex(*notification->client_config), std::string("0100"));
  }

  const GattCharacteristic* synergy_receive = NearbyGatt::characteristic(NearbyGatt::synergy_receive());
  CHECK_TRUE(synergy_receive != nullptr);
  if (synergy_receive != nullptr) {
    CHECK_EQ(synergy_receive->properties, std::uint8_t{0x08});
    CHECK_TRUE(!synergy_receive->readable);
    CHECK_TRUE(synergy_receive->writable);
  }

  const GattCharacteristic* synergy_notify = NearbyGatt::characteristic(NearbyGatt::synergy_notify());
  CHECK_TRUE(synergy_notify != nullptr);
  if (synergy_notify != nullptr) {
    CHECK_EQ(synergy_notify->properties, std::uint8_t{0x30});
    CHECK_TRUE(synergy_notify->client_config.has_value());
    CHECK_EQ(to_hex(*synergy_notify->client_config), std::string("0000"));
  }

  const GattCharacteristic* legacy = NearbyGatt::characteristic(NearbyGatt::legacy_exchange());
  CHECK_TRUE(legacy != nullptr);
  if (legacy != nullptr) CHECK_EQ(legacy->properties, std::uint8_t{0x0A});
  CHECK_TRUE(NearbyGatt::characteristic(NearbyGatt::client_config()) == nullptr); // CCCD 不是特征
}

HICAR7_TEST(gatt_sixteen_bit_uuids_expand_on_the_bluetooth_base) {
  CHECK_TRUE(NearbyGatt::exchange() == from_hex("00002a0000001000800000805f9b34fb"));
  CHECK_TRUE(NearbyGatt::legacy_exchange() == from_hex("0000046c00001000800000805f9b34fb"));
  CHECK_EQ(NearbyGatt::short_uuid(NearbyGatt::client_config()), std::string("2902"));
  const Uuid custom = custom_uuid("1234567800001000800000805f9b34fb");
  CHECK_EQ(NearbyGatt::short_uuid(custom), std::string("12345678-0000-1000-8000-00805f9b34fb"));
}

// ── 回应规则

HICAR7_TEST(gatt_legacy_exchange_read_answers_busy_with_long_reads) {
  NearbyGattResponder responder;
  responder.connected(kPhone);
  const auto first = responder.read_characteristic(kPhone, NearbyGatt::legacy_exchange(), 0);
  CHECK_EQ(first.status, NearbyGattResponder::STATUS_SUCCESS);
  CHECK_TRUE(first.value.has_value());
  if (first.value.has_value()) CHECK_EQ(std::string(first.value->begin(), first.value->end()), std::string("busy"));

  const auto middle = responder.read_characteristic(kPhone, NearbyGatt::legacy_exchange(), 2);
  CHECK_TRUE(middle.value.has_value());
  if (middle.value.has_value()) CHECK_EQ(std::string(middle.value->begin(), middle.value->end()), std::string("sy"));

  const auto end = responder.read_characteristic(kPhone, NearbyGatt::legacy_exchange(), 4);
  CHECK_EQ(end.status, NearbyGattResponder::STATUS_SUCCESS);
  CHECK_TRUE(end.value.has_value() && end.value->empty());
  CHECK_EQ(responder.read_characteristic(kPhone, NearbyGatt::legacy_exchange(), 5).status,
           NearbyGattResponder::STATUS_INVALID_OFFSET);
}

HICAR7_TEST(gatt_other_reads_are_not_permitted) {
  NearbyGattResponder responder;
  const Uuid characteristics[] = {NearbyGatt::exchange(), NearbyGatt::notification(),
                                  NearbyGatt::synergy_notify()};
  for (const Uuid& uuid : characteristics) {
    const auto reply = responder.read_characteristic(kPhone, uuid, 0);
    CHECK_EQ(reply.status, NearbyGattResponder::STATUS_READ_NOT_PERMITTED);
    CHECK_TRUE(!reply.value.has_value());
  }
}

HICAR7_TEST(gatt_plain_write_succeeds_and_is_handed_over) {
  NearbyGattResponder responder;
  const Bytes frame = {0x7F, 0x00, 0x01, 0x02};
  const auto write = responder.write_characteristic(kPhone, NearbyGatt::exchange(), false, 0, frame);
  CHECK_EQ(write.reply.status, NearbyGattResponder::STATUS_SUCCESS);
  CHECK_TRUE(write.reply.value.has_value() && *write.reply.value == frame);
  CHECK_TRUE(write.received.has_value() && *write.received == frame);
  CHECK_TRUE(write.characteristic.has_value() && *write.characteristic == NearbyGatt::exchange());

  CHECK_EQ(responder.write_characteristic(kPhone, NearbyGatt::exchange(), false, 1, frame).reply.status,
           NearbyGattResponder::STATUS_INVALID_OFFSET);

  const Uuid unknown = custom_uuid("0000123400001000800000805f9b34fb");
  CHECK_EQ(responder.write_characteristic(kPhone, unknown, false, 0, frame).reply.status,
           NearbyGattResponder::STATUS_WRITE_NOT_PERMITTED);
}

HICAR7_TEST(gatt_prepared_writes_are_joined_on_execute) {
  NearbyGattResponder responder;
  responder.connected(kPhone);
  const auto a = responder.write_characteristic(kPhone, NearbyGatt::exchange(), true, 0,
                                                Bytes{1, 2, 3});
  CHECK_EQ(a.reply.status, NearbyGattResponder::STATUS_SUCCESS);
  CHECK_TRUE(!a.received.has_value()); // 分段写执行前不算收到
  responder.write_characteristic(kPhone, NearbyGatt::exchange(), true, 3, Bytes{4, 5});
  // 偏移对不上（不是接着写）回「偏移无效」，已攒的不受影响
  CHECK_EQ(responder.write_characteristic(kPhone, NearbyGatt::exchange(), true, 9, Bytes{6}).reply.status,
           NearbyGattResponder::STATUS_INVALID_OFFSET);

  const auto done = responder.execute_write(kPhone, true);
  CHECK_EQ(done.reply.status, NearbyGattResponder::STATUS_SUCCESS);
  CHECK_TRUE(done.received.has_value());
  if (done.received.has_value()) CHECK_EQ(to_hex(*done.received), std::string("0102030405"));
  CHECK_TRUE(done.characteristic.has_value() && *done.characteristic == NearbyGatt::exchange());
  CHECK_TRUE(!responder.execute_write(kPhone, true).received.has_value()); // 执行过就清空
}

HICAR7_TEST(gatt_cancelled_or_oversized_prepared_writes_are_dropped) {
  NearbyGattResponder responder(/*max_prepared_bytes=*/4);
  responder.write_characteristic(kPhone, NearbyGatt::exchange(), true, 0, Bytes{1, 2});
  CHECK_TRUE(!responder.execute_write(kPhone, false).received.has_value()); // 取消：攒的丢掉
  responder.write_characteristic(kPhone, NearbyGatt::exchange(), true, 0, Bytes{1, 2, 3});
  CHECK_EQ(responder.write_characteristic(kPhone, NearbyGatt::exchange(), true, 3, Bytes{4, 5}).reply.status,
           NearbyGattResponder::STATUS_PREPARE_QUEUE_FULL);
  CHECK_TRUE(!responder.execute_write(kPhone, true).received.has_value()); // 超限后攒的丢掉
}

HICAR7_TEST(gatt_client_config_is_per_client_with_layout_defaults) {
  NearbyGattResponder responder;
  responder.connected(kPhone);
  responder.connected(kOther);
  CHECK_TRUE(responder.notifications_enabled(kPhone, NearbyGatt::notification()));       // 2A01 默认开
  CHECK_TRUE(!responder.notifications_enabled(kPhone, NearbyGatt::synergy_notify()));    // 2A03 默认关

  const auto read = responder.read_descriptor(kPhone, NearbyGatt::notification(),
                                              NearbyGatt::client_config(), 0);
  CHECK_EQ(read.status, NearbyGattResponder::STATUS_SUCCESS);
  CHECK_TRUE(read.value.has_value() && to_hex(*read.value) == "0100");

  CHECK_EQ(responder.write_descriptor(kPhone, NearbyGatt::synergy_notify(), NearbyGatt::client_config(), 0,
                                      Bytes{1, 0}).status,
           NearbyGattResponder::STATUS_SUCCESS);
  CHECK_TRUE(responder.notifications_enabled(kPhone, NearbyGatt::synergy_notify()));
  CHECK_TRUE(!responder.notifications_enabled(kOther, NearbyGatt::synergy_notify())); // 另一个客户端不受影响

  CHECK_EQ(responder.write_descriptor(kPhone, NearbyGatt::notification(), NearbyGatt::client_config(), 0,
                                      Bytes{1}).status,
           NearbyGattResponder::STATUS_INVALID_ATTRIBUTE_LENGTH);
  CHECK_EQ(responder.write_descriptor(kPhone, NearbyGatt::notification(), NearbyGatt::client_config(), 1,
                                      Bytes{0, 0}).status,
           NearbyGattResponder::STATUS_INVALID_OFFSET);
  CHECK_EQ(responder.write_descriptor(kPhone, NearbyGatt::exchange(), NearbyGatt::client_config(), 0,
                                      Bytes{1, 0}).status,
           NearbyGattResponder::STATUS_WRITE_NOT_PERMITTED);

  responder.disconnected(kPhone);
  CHECK_TRUE(!responder.notifications_enabled(kPhone, NearbyGatt::synergy_notify())); // 断开后回初值
  CHECK_EQ(responder.connected_count(), std::size_t{1});
}

HICAR7_TEST(gatt_describe_tells_length_and_whether_it_looks_like_a_frame) {
  CHECK_EQ(NearbyGattResponder::describe(Bytes()), std::string("0 字节"));
  const std::string frame = NearbyGattResponder::describe(Bytes{0x7F, 1, 2});
  CHECK_EQ(frame.rfind("3 字节，首字节 7F（像", 0), std::size_t{0});
  CHECK_EQ(NearbyGattResponder::describe(Bytes{1, 2}), std::string("2 字节，首字节 01"));
}

// ── 平台端口（本轮唯一的新增：平台 BLE 的实现留空）

HICAR7_TEST(ble_transport_null_implementation_records_calls) {
  NullBleTransport transport;
  transport.publish_services(NearbyGatt::services());
  CHECK_EQ(transport.published, std::size_t{2});

  const Bytes payload = BleAdvertisement::payload(host_of("ABCDEF", "01"), 1);
  transport.advertise(payload, BleAdvertisement::SERVICE_DATA_UUID16);
  CHECK_EQ(transport.advertised, std::uint64_t{1});
  CHECK_EQ(transport.last_size, payload.size());
  CHECK_EQ(transport.last_uuid, std::uint16_t{0xFDEE});

  transport.stop_advertising();
  CHECK_EQ(transport.stopped, std::uint64_t{1});

  // 端口只是"我们要平台做什么"：平台收到请求后调 NearbyGattResponder 拿应答
  NearbyGattResponder responder;
  responder.connected(kPhone);
  CHECK_EQ(responder.read_characteristic(kPhone, NearbyGatt::legacy_exchange(), 0).status,
           NearbyGattResponder::STATUS_SUCCESS);
}
