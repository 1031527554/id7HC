// SPDX-License-Identifier: GPL-3.0-only
#include "nearby/ble_advertisement.h"

#include "common/byte_writer.h"

namespace hicar7::nearby {

using common::ByteWriter;
using common::Bytes;
using common::HostIdentity;
using common::RangeError;

namespace {

/** AD 类型：Flags。 */
constexpr std::uint8_t kAdFlags = 0x01;
/** AD 类型：16 位 UUID 的 Service Data。 */
constexpr std::uint8_t kAdServiceData16 = 0x16;
/** AD 类型：16 位 Service UUID 列表（本端不主动发，保留常量便于对照）。 */
constexpr std::uint8_t kAdServiceUuid16 = 0x03;
/** 一般可发现（LE General Discoverable）；不置「不支持经典蓝牙」位。 */
constexpr std::uint8_t kFlagsGeneralDiscoverable = 0x02;

} // namespace

BleAdvertisement::Options::Options() : declare_random_address(false), tx_power_dbm(std::nullopt) {}

BleAdvertisement::Options::Options(bool declare_random_address_in, std::optional<int> tx_power_dbm_in)
    : declare_random_address(declare_random_address_in), tx_power_dbm(tx_power_dbm_in) {
  if (tx_power_dbm.has_value() && (*tx_power_dbm < -127 || *tx_power_dbm > 127)) {
    throw RangeError("发射功率要在 -127..127 dBm 之间");
  }
}

BleAdvertisement::Options BleAdvertisement::Options::with_random_address() {
  return Options(true, std::nullopt);
}

BleAdvertisement::Options BleAdvertisement::Options::with_tx_power(int dbm) {
  return Options(false, dbm);
}

Bytes BleAdvertisement::payload(const HostIdentity& host, int sequence, Options options) {
  if (sequence < 0 || sequence > 0xFF) throw RangeError("序列号要在 0..255 之间");

  ByteWriter out(PAYLOAD_LENGTH + 4);
  out.u8(VERSION).u8(0x01);
  out.u8(options.declare_random_address ? ABILITY_RANDOM_ADDRESS : ABILITY_DEFAULT);
  // 车型编号必须按 6 + 2 拆开发：整 8 位当一个字段发，手机按 tag 解出的长度对不上会把广播丢掉
  out.u8(TAG_MODEL_ID).bytes(host.model_id_bytes());
  out.u8(TAG_SUB_MODEL_ID).u8(static_cast<std::uint32_t>(host.sub_model_id_value()));
  out.u8(TAG_SEQUENCE).u8(static_cast<std::uint32_t>(sequence));
  if (options.tx_power_dbm.has_value()) {
    out.u8(TAG_TX_POWER).u8(static_cast<std::uint32_t>(*options.tx_power_dbm) & 0xFFu);
  }
  if (options.declare_random_address) out.u8(TAG_RANDOM_ADDRESS).u8(0x01);
  return out.to_bytes();
}

Bytes BleAdvertisement::legacy_advertising_data(const Bytes& payload) {
  const std::size_t service_data_length = 1 + 2 + payload.size();
  const std::size_t total = 3 + 1 + service_data_length;
  if (total > MAX_LEGACY_DATA) {
    throw RangeError("广播数据 " + std::to_string(total) + " 字节，超出传统广播的 " +
                     std::to_string(MAX_LEGACY_DATA) + " 字节");
  }
  Bytes out(total, 0);
  out[0] = 0x02;
  out[1] = kAdFlags;
  out[2] = kFlagsGeneralDiscoverable;
  out[3] = static_cast<std::uint8_t>(service_data_length);
  out[4] = kAdServiceData16;
  // 16 位 UUID 在空口上是小端：FDEE → EE FD
  out[5] = static_cast<std::uint8_t>(SERVICE_DATA_UUID16 & 0xFF);
  out[6] = static_cast<std::uint8_t>((SERVICE_DATA_UUID16 >> 8) & 0xFF);
  for (std::size_t i = 0; i < payload.size(); ++i) out[7 + i] = payload[i];
  (void)kAdServiceUuid16;
  return out;
}

} // namespace hicar7::nearby
