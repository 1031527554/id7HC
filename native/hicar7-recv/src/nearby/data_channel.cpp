// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/DataChannel.kt。
#include "nearby/data_channel.h"

#include "common/error.h"
#include "nearby/tlv.h"
#include "nearby/wifi.h"

#include <algorithm>
#include <climits>
#include <string>

namespace hicar7::nearby {
namespace {

// 上游用 LinkedHashMap：同名 tag 后出现的覆盖先出现的，位置保持第一次出现的位置。
void put_value(std::vector<std::pair<int, std::int64_t>>& values, int tag, std::int64_t value) {
  for (auto& kv : values) {
    if (kv.first == tag) {
      kv.second = value;
      return;
    }
  }
  values.emplace_back(tag, value);
}

std::optional<std::int64_t> take_value(std::vector<std::pair<int, std::int64_t>>& values, int tag) {
  for (std::size_t i = 0; i < values.size(); ++i) {
    if (values[i].first == tag) {
      const std::int64_t v = values[i].second;
      values.erase(values.begin() + static_cast<std::ptrdiff_t>(i));
      return v;
    }
  }
  return std::nullopt;
}

std::optional<bool> take_flag(std::vector<std::pair<int, std::int64_t>>& values, int tag) {
  const std::optional<std::int64_t> v = take_value(values, tag);
  if (!v) return std::nullopt;
  return *v != 0;
}

} // namespace

std::optional<std::vector<int>> WifiCapability::channels_5g() const {
  if (!channel_bitmap) return std::nullopt;
  return WifiChannels::channels_of(*channel_bitmap);
}

bool WifiCapability::can_use(int frequency_mhz) const {
  if (WifiChannels::is_2g(frequency_mhz)) {
    return !(supports_2g.has_value() && !*supports_2g); // supports2g != false
  }
  if (WifiChannels::is_5g(frequency_mhz)) {
    const bool reports_5g = supports_5g.has_value() && *supports_5g;
    if (!reports_5g) return false;
    const std::optional<std::vector<int>> channels = channels_5g();
    if (!channels) return true;
    const std::optional<int> channel = WifiChannels::channel_of(frequency_mhz);
    if (!channel) return false;
    return std::find(channels->begin(), channels->end(), *channel) != channels->end();
  }
  return false;
}

std::string WifiCapability::describe() const {
  auto flag_text = [](const std::optional<bool>& v) -> std::string {
    if (!v) return "null";
    return *v ? "true" : "false";
  };
  std::string out = "WifiCapability(组主=" + flag_text(can_be_group_owner) +
                    ", 组成员=" + flag_text(can_be_group_client) + ", 2.4G=" + flag_text(supports_2g) +
                    ", 5G=" + flag_text(supports_5g);
  out += ", 5G 信道=";
  const std::optional<std::vector<int>> ch = channels_5g();
  if (!ch) {
    out += "null";
  } else {
    out += "[";
    for (std::size_t i = 0; i < ch->size(); ++i) {
      if (i) out += ", ";
      out += std::to_string((*ch)[i]);
    }
    out += "]";
  }
  out += ", 双频=" + flag_text(dual_band);
  out += ", 当前频率=" + (connected_frequency_mhz ? std::to_string(*connected_frequency_mhz)
                                                 : std::string("null"));
  out += ", 其他 tag=[";
  for (std::size_t i = 0; i < other_fields.size(); ++i) {
    if (i) out += ", ";
    out += std::to_string(other_fields[i].first) + "=" + std::to_string(other_fields[i].second);
  }
  out += "]";
  if (!unparsed_from) return out + ")";
  out += "，第 " + std::to_string(*unparsed_from) + " 字节起解不了";
  if (incomplete_raw) out += "，原文 " + hicar7::common::to_hex(*incomplete_raw);
  return out + ")";
}

std::uint64_t DataChannelMessages::read_bitmap(hicar7::common::ByteReader& r) {
  std::uint64_t value = 0;
  for (int i = 0; i < MAX_BITMAP_BYTES; ++i) {
    const std::uint8_t b = r.u8();
    value |= static_cast<std::uint64_t>(b & 0x7F) << (7 * i);
    if ((b & 0x80) != 0) return value;
  }
  throw hicar7::common::MalformedMessage("信道位图连续 " + std::to_string(MAX_BITMAP_BYTES) +
                                         " 字节都没有终止位");
}

hicar7::common::ByteWriter& DataChannelMessages::write_bitmap(hicar7::common::ByteWriter& w,
                                                              std::uint64_t bitmap) {
  std::uint64_t rest = bitmap;
  while (true) {
    const int group = static_cast<int>(rest & 0x7F);
    rest >>= 7;
    if (rest == 0) return w.u8(static_cast<std::uint32_t>(group | 0x80));
    w.u8(static_cast<std::uint32_t>(group));
  }
}

WifiCapability DataChannelMessages::parse_capability(const Bytes& bytes) {
  hicar7::common::ByteReader r(bytes);
  WifiCapability out;
  std::vector<std::pair<int, std::int64_t>> values;
  std::optional<std::uint64_t> bitmap;
  std::optional<int> stopped_at;
  while (r.remaining() > 0) {
    const std::size_t start = r.position();
    try {
      const int tag = r.ea();
      const std::uint64_t value = read_bitmap(r);
      if (tag == TAG_CHANNEL_BITMAP) {
        bitmap = value;
      } else {
        put_value(values, tag, static_cast<std::int64_t>(value));
      }
    } catch (const hicar7::common::MalformedMessage&) {
      stopped_at = static_cast<int>(start);
      break;
    }
  }
  out.can_be_group_owner = take_flag(values, TAG_GROUP_OWNER);
  out.can_be_group_client = take_flag(values, TAG_GROUP_CLIENT);
  out.supports_2g = take_flag(values, TAG_2G);
  out.supports_5g = take_flag(values, TAG_5G);
  out.channel_bitmap = bitmap;
  out.dual_band = take_flag(values, TAG_DUAL_BAND);
  const std::optional<std::int64_t> frequency = take_value(values, TAG_CONNECTED_FREQUENCY);
  if (frequency && *frequency <= INT_MAX) {
    out.connected_frequency_mhz = static_cast<int>(*frequency);
  }
  out.other_fields = values;
  out.unparsed_from = stopped_at;
  if (stopped_at) out.incomplete_raw = bytes;
  return out;
}

DataChannelMessages::Request DataChannelMessages::parse_request(const Bytes& value) {
  hicar7::common::ByteReader r(value);
  const int data_channel = r.ea();
  const Bytes rest = r.rest();
  for (const Tlv& t : Tlv::parse_all(rest)) {
    if (t.tag() == TAG_DETAIL) {
      Request out;
      out.data_channel = data_channel;
      out.capability = parse_capability(t.value_copy());
      return out;
    }
  }
  throw hicar7::common::MalformedMessage("数据通道协商请求里没有能力串（TLV 3）");
}

Bytes DataChannelMessages::accept_payload(int data_channel, int role, int frequency_mhz) {
  if (role < 0 || role > 0xFF) {
    throw hicar7::common::RangeError("角色是 1 字节: " + std::to_string(role));
  }
  hicar7::common::ByteWriter detail(6);
  detail.u8(static_cast<std::uint32_t>(role)).ea(frequency_mhz);
  hicar7::common::ByteWriter value(12);
  value.ea(data_channel).ea(RESULT_OK);
  write_tlv(value, TAG_DETAIL, detail.to_bytes());
  return encode_tlv(CMD_RESPONSE, value.to_bytes());
}

Bytes DataChannelMessages::refuse_payload(int data_channel, DataChannelRefusal refusal) {
  hicar7::common::ByteWriter value(8);
  value.ea(data_channel).ea(static_cast<std::int32_t>(refusal));
  return encode_tlv(CMD_RESPONSE, value.to_bytes());
}

DataChannelMessages::Result DataChannelMessages::parse_result(const Bytes& value) {
  hicar7::common::ByteReader r(value);
  Result out;
  out.data_channel = r.ea();
  out.result = r.ea();
  const Bytes rest = r.rest();
  for (const Tlv& t : Tlv::parse_all(rest)) {
    if (t.tag() != TAG_DETAIL) continue;
    const Bytes detail = t.value_copy();
    hicar7::common::ByteReader d(detail);
    out.role = d.u8();
    out.frequency_mhz = d.ea();
    if (d.remaining() > 0) {
      throw hicar7::common::MalformedMessage("协商结果的 TLV 3 末尾多出 " + std::to_string(d.remaining()) +
                                            " 字节");
    }
    return out;
  }
  return out; // TLV 3 可以没有（失败时）
}

Bytes DataChannelMessages::request_value(int data_channel, const Bytes& capability) {
  hicar7::common::ByteWriter w(capability.size() + 8);
  w.ea(data_channel);
  write_tlv(w, TAG_DETAIL, capability);
  return w.to_bytes();
}

} // namespace hicar7::nearby
