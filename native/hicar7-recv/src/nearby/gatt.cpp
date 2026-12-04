// SPDX-License-Identifier: GPL-3.0-only
#include "nearby/gatt.h"

#include <algorithm>
#include <cstdio>
#include <string>

#include "common/bytes.h"

namespace hicar7::nearby {

using common::Bytes;
using common::RangeError;
using common::to_hex;

namespace {

/** 蓝牙基础 UUID：16 位 UUID 填在第 3、4 字节（大端）。 */
const Bytes& base_uuid() {
  static const Bytes base = common::from_hex("0000000000001000800000805f9b34fb");
  return base;
}

std::string uuid_text(const Uuid& uuid) {
  // 规范小写形式 xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx
  std::string out;
  for (std::size_t i = 0; i < uuid.size(); ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10) out.push_back('-');
    char buffer[3];
    std::snprintf(buffer, sizeof(buffer), "%02x", uuid[i]);
    out += buffer;
  }
  return out;
}

} // namespace

Uuid NearbyGatt::uuid16(std::uint16_t value) {
  Uuid uuid = base_uuid();
  uuid[2] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
  uuid[3] = static_cast<std::uint8_t>(value & 0xFF);
  return uuid;
}

const Uuid& NearbyGatt::service() {
  static const Uuid uuid = uuid16(0xFE35);
  return uuid;
}
const Uuid& NearbyGatt::legacy_service() {
  static const Uuid uuid = uuid16(0x046A);
  return uuid;
}
const Uuid& NearbyGatt::exchange() {
  static const Uuid uuid = uuid16(0x2A00);
  return uuid;
}
const Uuid& NearbyGatt::notification() {
  static const Uuid uuid = uuid16(0x2A01);
  return uuid;
}
const Uuid& NearbyGatt::synergy_receive() {
  static const Uuid uuid = uuid16(0x2A02);
  return uuid;
}
const Uuid& NearbyGatt::synergy_notify() {
  static const Uuid uuid = uuid16(0x2A03);
  return uuid;
}
const Uuid& NearbyGatt::legacy_exchange() {
  static const Uuid uuid = uuid16(0x046C);
  return uuid;
}
const Uuid& NearbyGatt::client_config() {
  static const Uuid uuid = uuid16(0x2902);
  return uuid;
}

const Bytes& NearbyGatt::notifications_enabled() {
  static const Bytes value = {0x01, 0x00};
  return value;
}
const Bytes& NearbyGatt::notifications_disabled() {
  static const Bytes value = {0x00, 0x00};
  return value;
}
const Bytes& NearbyGatt::legacy_busy() {
  static const Bytes value = {'b', 'u', 's', 'y'};
  return value;
}

const std::vector<GattService>& NearbyGatt::services() {
  static const std::vector<GattService> layout = [] {
    GattService main_service;
    main_service.uuid = service();
    main_service.characteristics.push_back(GattCharacteristic{
        exchange(), static_cast<std::uint8_t>(PROPERTY_READ | PROPERTY_WRITE), true, true, std::nullopt});
    main_service.characteristics.push_back(GattCharacteristic{
        notification(), static_cast<std::uint8_t>(PROPERTY_NOTIFY | PROPERTY_INDICATE), true, true,
        notifications_enabled()});
    main_service.characteristics.push_back(GattCharacteristic{
        synergy_receive(), PROPERTY_WRITE, false, true, std::nullopt});
    main_service.characteristics.push_back(GattCharacteristic{
        synergy_notify(), static_cast<std::uint8_t>(PROPERTY_NOTIFY | PROPERTY_INDICATE), true, true,
        notifications_disabled()});

    GattService legacy_service_value;
    legacy_service_value.uuid = legacy_service();
    legacy_service_value.characteristics.push_back(GattCharacteristic{
        legacy_exchange(), static_cast<std::uint8_t>(PROPERTY_READ | PROPERTY_WRITE), true, true,
        std::nullopt});

    std::vector<GattService> out;
    out.push_back(std::move(main_service));
    out.push_back(std::move(legacy_service_value));
    return out;
  }();
  return layout;
}

const GattCharacteristic* NearbyGatt::characteristic(const Uuid& uuid) {
  for (const GattService& service_value : services()) {
    for (const GattCharacteristic& candidate : service_value.characteristics) {
      if (candidate.uuid == uuid) return &candidate;
    }
  }
  return nullptr;
}

std::string NearbyGatt::short_uuid(const Uuid& uuid) {
  if (uuid.size() == base_uuid().size() && uuid[0] == 0 && uuid[1] == 0 &&
      std::equal(uuid.begin() + 4, uuid.end(), base_uuid().begin() + 4)) {
    const std::uint16_t value = static_cast<std::uint16_t>((uuid[2] << 8) | uuid[3]);
    char buffer[8];
    std::snprintf(buffer, sizeof(buffer), "%04X", value);
    return std::string(buffer);
  }
  return uuid_text(uuid);
}

// ── 回应规则

NearbyGattResponder::NearbyGattResponder(int max_prepared_bytes)
    : max_prepared_bytes_(max_prepared_bytes > 0 ? max_prepared_bytes : 1) {}

NearbyGattResponder::Client& NearbyGattResponder::client_or_create(const std::string& client) {
  return clients_[client];
}

void NearbyGattResponder::connected(const std::string& client) {
  std::lock_guard<std::mutex> guard(mutex_);
  (void)client_or_create(client);
}

void NearbyGattResponder::disconnected(const std::string& client) {
  std::lock_guard<std::mutex> guard(mutex_);
  clients_.erase(client);
}

std::size_t NearbyGattResponder::connected_count() const {
  std::lock_guard<std::mutex> guard(mutex_);
  return clients_.size();
}

NearbyGattResponder::Reply NearbyGattResponder::read_characteristic(const std::string& client,
                                                                    const Uuid& characteristic_uuid,
                                                                    int offset) {
  std::lock_guard<std::mutex> guard(mutex_);
  if (!(characteristic_uuid == NearbyGatt::legacy_exchange())) {
    return Reply{STATUS_READ_NOT_PERMITTED, std::nullopt};
  }
  const Bytes& value = NearbyGatt::legacy_busy();
  if (offset < 0 || static_cast<std::size_t>(offset) > value.size()) {
    return Reply{STATUS_INVALID_OFFSET, std::nullopt};
  }
  (void)client_or_create(client);
  Bytes slice(value.begin() + offset, value.end());
  return Reply{STATUS_SUCCESS, std::move(slice)};
}

NearbyGattResponder::WriteResult NearbyGattResponder::write_characteristic(
    const std::string& client, const Uuid& characteristic_uuid, bool prepared, int offset,
    const std::optional<Bytes>& value) {
  std::lock_guard<std::mutex> guard(mutex_);
  const GattCharacteristic* known = NearbyGatt::characteristic(characteristic_uuid);
  if (known == nullptr || !known->writable) {
    return WriteResult{Reply{STATUS_WRITE_NOT_PERMITTED, std::nullopt}, characteristic_uuid, std::nullopt};
  }
  const Bytes data = value.has_value() ? *value : Bytes();
  if (!prepared) {
    if (offset != 0) {
      return WriteResult{Reply{STATUS_INVALID_OFFSET, std::nullopt}, characteristic_uuid, std::nullopt};
    }
    return WriteResult{Reply{STATUS_SUCCESS, data}, characteristic_uuid, data};
  }

  Client& state = client_or_create(client);
  if (state.prepared_for.has_value() && !(state.prepared_for.value() == characteristic_uuid)) {
    state.reset();
  }
  if (offset < 0 || static_cast<std::size_t>(offset) != state.prepared.size()) {
    return WriteResult{Reply{STATUS_INVALID_OFFSET, std::nullopt}, characteristic_uuid, std::nullopt};
  }
  if (state.prepared.size() + data.size() > static_cast<std::size_t>(max_prepared_bytes_)) {
    state.reset();
    return WriteResult{Reply{STATUS_PREPARE_QUEUE_FULL, std::nullopt}, characteristic_uuid, std::nullopt};
  }
  state.prepared_for = characteristic_uuid;
  state.prepared.insert(state.prepared.end(), data.begin(), data.end());
  return WriteResult{Reply{STATUS_SUCCESS, data}, characteristic_uuid, std::nullopt};
}

NearbyGattResponder::WriteResult NearbyGattResponder::execute_write(const std::string& client,
                                                                    bool execute) {
  std::lock_guard<std::mutex> guard(mutex_);
  auto found = clients_.find(client);
  if (found == clients_.end()) return WriteResult{Reply{STATUS_SUCCESS, std::nullopt}, std::nullopt, std::nullopt};

  Client& state = found->second;
  const std::optional<Uuid> characteristic = state.prepared_for;
  const Bytes data = state.prepared;
  state.reset();
  if (execute && characteristic.has_value()) {
    return WriteResult{Reply{STATUS_SUCCESS, std::nullopt}, characteristic, data};
  }
  return WriteResult{Reply{STATUS_SUCCESS, std::nullopt}, characteristic, std::nullopt};
}

NearbyGattResponder::Reply NearbyGattResponder::read_descriptor(const std::string& client,
                                                                const Uuid& characteristic_uuid,
                                                                const Uuid& descriptor, int offset) {
  std::lock_guard<std::mutex> guard(mutex_);
  const Bytes* initial = client_config_initial(characteristic_uuid, descriptor);
  if (initial == nullptr) return Reply{STATUS_READ_NOT_PERMITTED, std::nullopt};
  if (offset != 0) return Reply{STATUS_INVALID_OFFSET, std::nullopt};

  auto found = clients_.find(client);
  if (found != clients_.end()) {
    auto overridden = found->second.client_config.find(to_hex(characteristic_uuid));
    if (overridden != found->second.client_config.end()) {
      return Reply{STATUS_SUCCESS, overridden->second};
    }
  }
  return Reply{STATUS_SUCCESS, *initial};
}

NearbyGattResponder::Reply NearbyGattResponder::write_descriptor(const std::string& client,
                                                                 const Uuid& characteristic_uuid,
                                                                 const Uuid& descriptor, int offset,
                                                                 const std::optional<Bytes>& value) {
  std::lock_guard<std::mutex> guard(mutex_);
  const Bytes* initial = client_config_initial(characteristic_uuid, descriptor);
  if (initial == nullptr) return Reply{STATUS_WRITE_NOT_PERMITTED, std::nullopt};
  if (offset != 0) return Reply{STATUS_INVALID_OFFSET, std::nullopt};
  if (!value.has_value() || value->size() != 2) {
    return Reply{STATUS_INVALID_ATTRIBUTE_LENGTH, std::nullopt};
  }
  client_or_create(client).client_config[to_hex(characteristic_uuid)] = *value;
  return Reply{STATUS_SUCCESS, *value};
}

bool NearbyGattResponder::notifications_enabled(const std::string& client,
                                                const Uuid& characteristic_uuid) const {
  std::lock_guard<std::mutex> guard(mutex_);
  const GattCharacteristic* known = NearbyGatt::characteristic(characteristic_uuid);
  if (known == nullptr || !known->client_config.has_value()) return false;
  Bytes current = *known->client_config;
  auto found = clients_.find(client);
  if (found != clients_.end()) {
    auto overridden = found->second.client_config.find(to_hex(characteristic_uuid));
    if (overridden != found->second.client_config.end()) current = overridden->second;
  }
  return !current.empty() && (current[0] & 0x03) != 0;
}

const Bytes* NearbyGattResponder::client_config_initial(const Uuid& characteristic_uuid,
                                                        const Uuid& descriptor) const {
  if (!(descriptor == NearbyGatt::client_config())) return nullptr;
  const GattCharacteristic* known = NearbyGatt::characteristic(characteristic_uuid);
  if (known == nullptr || !known->client_config.has_value()) return nullptr;
  return &known->client_config.value();
}

std::string NearbyGattResponder::describe(const Bytes& data) {
  if (data.empty()) return "0 字节";
  const std::uint8_t head = data[0];
  char buffer[8];
  std::snprintf(buffer, sizeof(buffer), "%02X", head);
  std::string out = std::to_string(data.size()) + " 字节，首字节 " + buffer;
  if (head == 0x7F) out += "（像 nearby 控制帧：手机想在 GATT 上跑控制通道）";
  return out;
}

} // namespace hicar7::nearby
