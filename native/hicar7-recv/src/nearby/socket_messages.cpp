// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/SocketMessages.kt。
#include "nearby/socket_messages.h"

#include "common/byte_reader.h"
#include "common/byte_writer.h"
#include "common/error.h"
#include "nearby/tlv.h"

namespace hicar7::nearby {
namespace {

// 对应上游的 lengthField：先读 EA 长度，再确认剩余字节够。
std::size_t length_field(hicar7::common::ByteReader& r, const char* name) {
  const std::int32_t len = r.ea();
  if (len < 0) throw hicar7::common::MalformedMessage(std::string(name) + " 长度为负");
  if (static_cast<std::size_t>(len) > r.remaining()) {
    throw hicar7::common::MalformedMessage(std::string(name) + " 声明 " + std::to_string(len) +
                                          " 字节，只剩 " + std::to_string(r.remaining()) + " 字节");
  }
  return static_cast<std::size_t>(len);
}

} // namespace

SocketRequest SocketMessages::parse_request(const Bytes& value) {
  hicar7::common::ByteReader r(value);
  SocketRequest out;
  out.channel = r.ea();
  out.business_id = r.ea();
  out.tag = r.bytes(length_field(r, "标签"));
  out.protocol = r.ea();
  if (r.remaining() > 0) out.uuid = r.bytes(length_field(r, "uuid"));
  if (r.remaining() > 0) {
    throw hicar7::common::MalformedMessage("建 socket 请求末尾多出 " + std::to_string(r.remaining()) +
                                          " 字节");
  }
  return out;
}

Bytes SocketMessages::encode_request(const SocketRequest& request) {
  hicar7::common::ByteWriter w;
  w.ea(request.channel).ea(request.business_id);
  w.ea(static_cast<std::int32_t>(request.tag.size())).bytes(request.tag);
  w.ea(request.protocol);
  if (request.uuid) {
    w.ea(static_cast<std::int32_t>(request.uuid->size())).bytes(*request.uuid);
  }
  return w.to_bytes();
}

Bytes SocketMessages::response_payload(int status, int port, int channel, int business_id,
                                       const Bytes& tag, int protocol,
                                       const std::optional<Bytes>& uuid) {
  if (port < 0 || port > 65535) {
    throw hicar7::common::RangeError("端口越界: " + std::to_string(port));
  }
  hicar7::common::ByteWriter w(tag.size() + 24 + (uuid ? uuid->size() : 0));
  w.ea(status).ea(port).ea(channel).ea(business_id);
  w.ea(static_cast<std::int32_t>(tag.size())).bytes(tag);
  w.ea(protocol);
  if (uuid) w.ea(static_cast<std::int32_t>(uuid->size())).bytes(*uuid);
  return encode_tlv(CMD_CREATE_RESPONSE, w.to_bytes());
}

SocketResponse SocketMessages::parse_response(const Bytes& value) {
  hicar7::common::ByteReader r(value);
  SocketResponse out;
  out.status = r.ea();
  out.port = r.ea();
  out.channel = r.ea();
  out.business_id = r.ea();
  out.tag = r.bytes(length_field(r, "标签"));
  out.protocol = r.ea();
  if (r.remaining() > 0) out.uuid = r.bytes(length_field(r, "uuid"));
  if (r.remaining() > 0) {
    throw hicar7::common::MalformedMessage("建 socket 应答末尾多出 " + std::to_string(r.remaining()) +
                                          " 字节");
  }
  return out;
}

} // namespace hicar7::nearby
