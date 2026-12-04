// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/CarInfo.kt。
#include "nearby/car_info.h"

#include "common/byte_reader.h"
#include "common/byte_writer.h"
#include "common/error.h"
#include "common/ipv4_text.h"

#include <array>
#include <map>
#include <string>
#include <vector>

namespace hicar7::nearby {

using hicar7::common::ByteReader;
using hicar7::common::ByteWriter;
using hicar7::common::Bytes;
using hicar7::common::Ipv4Text;
using hicar7::common::MalformedMessage;
using hicar7::common::RangeError;

namespace {

const char kMagic[] = "hwnearby";
const std::array<std::uint8_t, 9> kFixedHeader = {0x01, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x01, 0x01};

const std::map<int, std::size_t>& field_sizes() {
  static const std::map<int, std::size_t> sizes = {
      {CarInfo::TAG_MODEL_ID, CarInfo::MODEL_ID_SIZE},
      {CarInfo::TAG_SUB_MODEL_ID, 1},
      {CarInfo::TAG_DEVICE_ID, CarInfo::DEVICE_ID_SIZE},
      {CarInfo::TAG_BLUETOOTH, CarInfo::BLUETOOTH_SIZE},
      {CarInfo::TAG_HOST_IP, CarInfo::HOST_IP_LENGTH},
      {CarInfo::TAG_PORT, 4},
  };
  return sizes;
}

void field(ByteWriter& w, int tag, const Bytes& value) {
  w.u8(static_cast<std::uint32_t>(tag));
  w.u8(static_cast<std::uint32_t>(value.size()));
  w.bytes(value);
}

} // namespace

CarInfo::CarInfo(Bytes model_id, int sub_model_id, Bytes device_id, Bytes bluetooth_address,
                 std::string host_ip, int port)
    : model_(std::move(model_id)),
      sub_model_id_(sub_model_id),
      id_(std::move(device_id)),
      bt_(std::move(bluetooth_address)),
      host_ip_(std::move(host_ip)),
      port_(port) {
  if (model_.size() != MODEL_ID_SIZE) {
    throw RangeError("车型编号应为 " + std::to_string(MODEL_ID_SIZE) + " 字节");
  }
  if (sub_model_id_ < 0 || sub_model_id_ > 0xFF) throw RangeError("子编号应为 1 字节");
  if (id_.size() != DEVICE_ID_SIZE) {
    throw RangeError("deviceId 应为 " + std::to_string(DEVICE_ID_SIZE) + " 字节");
  }
  if (bt_.size() != BLUETOOTH_SIZE) {
    throw RangeError("蓝牙地址应为 " + std::to_string(BLUETOOTH_SIZE) + " 字节");
  }
  require_valid_host_ip(host_ip_);
  require_valid_port(port_);
}

Bytes CarInfo::encode() const {
  ByteWriter w(static_cast<std::size_t>(LENGTH));
  w.bytes(reinterpret_cast<const std::uint8_t*>(kMagic), sizeof(kMagic) - 1);
  w.u16_le(static_cast<std::uint32_t>(LENGTH));
  w.bytes(kFixedHeader.data(), kFixedHeader.size());
  field(w, TAG_MODEL_ID, model_);
  field(w, TAG_SUB_MODEL_ID, Bytes{static_cast<std::uint8_t>(sub_model_id_)});
  field(w, TAG_DEVICE_ID, id_);
  field(w, TAG_BLUETOOTH, bt_);
  field(w, TAG_HOST_IP, Bytes(host_ip_.begin(), host_ip_.end()));
  field(w, TAG_PORT, Bytes{static_cast<std::uint8_t>(port_ & 0xFF),
                           static_cast<std::uint8_t>((port_ >> 8) & 0xFF), 0, 0});
  const Bytes out = w.to_bytes();
  if (out.size() != static_cast<std::size_t>(LENGTH)) {
    throw RangeError("carInfo 长度应为 " + std::to_string(LENGTH) + "，实际 " +
                     std::to_string(out.size()));
  }
  return out;
}

CarInfo CarInfo::parse(const Bytes& data) {
  if (data.size() != static_cast<std::size_t>(LENGTH)) {
    throw MalformedMessage("carInfo 应为 " + std::to_string(LENGTH) + " 字节，实际 " +
                           std::to_string(data.size()));
  }
  ByteReader r(data);
  const Bytes magic = r.bytes(sizeof(kMagic) - 1);
  if (!std::equal(magic.begin(), magic.end(), reinterpret_cast<const std::uint8_t*>(kMagic))) {
    throw MalformedMessage("carInfo 魔数不对");
  }
  const std::uint16_t total = r.u16_le();
  if (total != static_cast<std::uint16_t>(LENGTH)) {
    throw MalformedMessage("carInfo 总长字段为 " + std::to_string(total) + "，应为 " +
                           std::to_string(LENGTH));
  }
  const Bytes fixed = r.bytes(kFixedHeader.size());
  if (fixed != Bytes(kFixedHeader.begin(), kFixedHeader.end())) {
    throw MalformedMessage("carInfo 固定头与已知布局不符");
  }

  std::map<int, Bytes> fields;
  while (r.remaining() > 0) {
    const int tag = r.u8();
    const int len = r.u8();
    const auto it = field_sizes().find(tag);
    if (it == field_sizes().end()) {
      throw MalformedMessage("carInfo 出现未知 tag " + std::to_string(tag));
    }
    if (static_cast<std::size_t>(len) != it->second) {
      throw MalformedMessage("carInfo tag " + std::to_string(tag) + " 长度应为 " +
                             std::to_string(it->second) + "，实际 " + std::to_string(len));
    }
    if (fields.find(tag) != fields.end()) {
      throw MalformedMessage("carInfo tag " + std::to_string(tag) + " 重复");
    }
    fields.emplace(tag, r.bytes(static_cast<std::size_t>(len)));
  }
  for (const auto& kv : field_sizes()) {
    if (fields.find(kv.first) == fields.end()) {
      throw MalformedMessage("carInfo 缺少 tag " + std::to_string(kv.first));
    }
  }

  const Bytes& ip_bytes = fields.at(TAG_HOST_IP);
  for (std::uint8_t b : ip_bytes) {
    if (b < 0x20 || b > 0x7E) throw MalformedMessage("carInfo 的 IP 文本不是 ASCII");
  }
  const std::string ip(ip_bytes.begin(), ip_bytes.end());
  const std::uint32_t port = ByteReader(fields.at(TAG_PORT)).u32_le();
  if (!Ipv4Text::is_canonical(ip)) {
    throw MalformedMessage("carInfo 的 IP 文本不是 IPv4 点分十进制");
  }
  if (port < 1 || port > 65535) {
    throw MalformedMessage("carInfo 的端口越界: " + std::to_string(port));
  }
  return CarInfo(fields.at(TAG_MODEL_ID), fields.at(TAG_SUB_MODEL_ID)[0], fields.at(TAG_DEVICE_ID),
                 fields.at(TAG_BLUETOOTH), ip, static_cast<int>(port));
}

CarInfo CarInfo::create(const hicar7::common::HostIdentity& identity, const Bytes& device_id,
                        const Bytes& bluetooth_address, const std::string& host_ip, int port) {
  return CarInfo(identity.model_id_bytes(), identity.sub_model_id_value(), device_id,
                 bluetooth_address, host_ip, port);
}

void CarInfo::require_valid_host_ip(const std::string& ip) {
  if (ip.size() != HOST_IP_LENGTH) {
    throw RangeError("车机 IP 文本必须正好 " + std::to_string(HOST_IP_LENGTH) +
                     " 个字符（carInfo 里这个字段定长、不补齐，例如 192.168.66.100～192.168.66.253），"
                     "实际 " + std::to_string(ip.size()) + " 个字符: \"" + ip + "\"");
  }
  if (!Ipv4Text::is_canonical(ip)) {
    throw RangeError("车机 IP 不是规范的 IPv4 点分十进制（每段 0～255、不带前导 0）: \"" + ip + "\"");
  }
}

void CarInfo::require_valid_port(int port) {
  if (port < 1 || port > 65535) {
    throw RangeError("端口必须在 1～65535 之间，实际 " + std::to_string(port));
  }
}

} // namespace hicar7::nearby
