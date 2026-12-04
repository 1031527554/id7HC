// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/ChannelManagement.kt。
#include "nearby/channel_management.h"

#include "common/byte_writer.h"
#include "common/error.h"

#include <string>

namespace hicar7::nearby {
namespace {

std::int64_t little_endian_version(int tag, const Bytes& v) {
  if (v.empty() || v.size() > 4) {
    throw hicar7::common::MalformedMessage("版本 tag " + std::to_string(tag) + " 应为 1～4 字节，实际 " +
                                          std::to_string(v.size()) + " 字节");
  }
  std::int64_t out = 0;
  for (std::size_t i = v.size(); i-- > 0;) {
    out = (out << 8) | static_cast<std::int64_t>(v[i]);
  }
  return out;
}

} // namespace

std::vector<ChannelManagement::Item> ChannelManagement::decode(const Bytes& payload) {
  std::vector<Item> out;
  for (const Tlv& t : Tlv::parse_all(payload)) {
    const Bytes v = t.value_copy();
    switch (t.tag()) {
      case TAG_VERSION_REQUEST:
      case TAG_VERSION_RESPONSE:
        out.push_back(Version{t.tag() == TAG_VERSION_REQUEST, little_endian_version(t.tag(), v)});
        break;
      case TAG_SUMMARY_REQUEST:
      case TAG_SUMMARY_RESPONSE:
        out.push_back(Summary{t.tag() == TAG_SUMMARY_REQUEST, v});
        break;
      case TAG_ENCRYPTION_REQUEST:
      case TAG_ENCRYPTION_RESPONSE:
        if (v.empty()) {
          throw hicar7::common::MalformedMessage("加密开关 tag " + std::to_string(t.tag()) + " 没有值");
        }
        out.push_back(Encryption{t.tag() == TAG_ENCRYPTION_REQUEST, v[0] != 0});
        break;
      case TAG_BLUETOOTH_REQUEST:
      case TAG_BLUETOOTH_RESPONSE:
        out.push_back(BluetoothAddress{t.tag() == TAG_BLUETOOTH_REQUEST, v});
        break;
      case TAG_CONNECT_ID:
        out.push_back(ConnectId{v});
        break;
      default:
        out.push_back(Unknown(t));
        break;
    }
  }
  return out;
}

Bytes ChannelManagement::connect_id_value(int connect_id) {
  if (connect_id < CONNECT_ID_MIN || connect_id > CONNECT_ID_MAX) {
    throw hicar7::common::RangeError("connectId 应为 6 位十进制数: " + std::to_string(connect_id));
  }
  const std::string text = std::to_string(connect_id);
  return Bytes(text.begin(), text.end());
}

std::string ChannelManagement::text_of(const Bytes& raw) {
  std::size_t end = raw.size();
  while (end > 0 && raw[end - 1] == 0) --end;
  return std::string(raw.begin(), raw.begin() + static_cast<std::ptrdiff_t>(end));
}

} // namespace hicar7::nearby
