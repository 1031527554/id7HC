// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/dmsdp/DeviceMessageHandler.kt。
#include "dmsdp/device_message_handler.h"

#include <cerrno>
#include <cstdlib>
#include <string>
#include <utility>

#include "common/ea.h"
#include "common/error.h"
#include "common/utf8.h"
#include "dmsdp/framing.h"

namespace hicar7::dmsdp {
namespace {

common::JsonValue number(int value) {
  return common::JsonValue::make_number(std::to_string(value));
}

common::JsonValue text(const std::string& value) {
  return common::JsonValue::make_string(value);
}

// JSON 数字字面量必须是整数：`1.0`、`true`、`"1"` 都不算（对应上游 JsonPrimitive.longOrNull）。
std::int64_t integer_literal(const std::string& literal, const std::string& message) {
  if (literal.empty()) throw common::MalformedMessage(message);
  std::size_t index = 0;
  if (literal[0] == '-') index = 1;
  if (index >= literal.size()) throw common::MalformedMessage(message);
  for (std::size_t i = index; i < literal.size(); ++i) {
    if (literal[i] < '0' || literal[i] > '9') throw common::MalformedMessage(message);
  }
  errno = 0;
  const long long parsed = std::strtoll(literal.c_str(), nullptr, 10);
  if (errno == ERANGE) throw common::MalformedMessage(message);
  return static_cast<std::int64_t>(parsed);
}

} // namespace

DeviceMessageHandler::DeviceMessageHandler(DmsdpConfig config,
                                           std::function<std::string()> speaker_profile)
    : config_(std::move(config)), speaker_profile_(std::move(speaker_profile)) {
  if (!speaker_profile_) {
    speaker_profile_ = [this] {
      return config_.speaker().has_value() ? config_.speaker()->audio_profile() : std::string();
    };
  }
}

DeviceMessageHandler::Decoded DeviceMessageHandler::decode_complete(const std::uint8_t* data,
                                                                    std::size_t size,
                                                                    std::size_t offset,
                                                                    const std::string& what) {
  const std::int64_t packed = common::Ea::decode(data, size, offset, size);
  if (packed == common::Ea::NEED_MORE) throw common::MalformedMessage(what + " 的 EA 不完整");
  if (packed == common::Ea::UNTERMINATED) {
    throw common::MalformedMessage("EA 连续 4 字节都没有结束位");
  }
  Decoded decoded;
  decoded.value = common::Ea::value_of(packed);
  decoded.next = offset + static_cast<std::size_t>(common::Ea::size_of(packed));
  return decoded;
}

common::Bytes DeviceMessageHandler::command_with_json(int command, const common::JsonValue& json) {
  common::Bytes out = common::Ea::encode(command);
  const common::Bytes body = common::JsonCodec::encode_to_utf8(json);
  out.insert(out.end(), body.begin(), body.end());
  return out;
}

const common::JsonValue* DeviceMessageHandler::last_member(const common::JsonValue& object,
                                                           const std::string& key) {
  if (!object.is_object()) return nullptr;
  const auto& members = object.members();
  for (auto it = members.rbegin(); it != members.rend(); ++it) {
    if (it->first == key) return &it->second;
  }
  return nullptr;
}

common::JsonValue DeviceMessageHandler::parse_object(const common::Bytes& body,
                                                     const std::string& what) {
  const std::string utf8 = strict_utf8(body, what);
  return common::JsonCodec::parse_object(utf8, what);
}

std::string DeviceMessageHandler::require_identity(const common::JsonValue& json,
                                                   const std::string& field) {
  const common::JsonValue* value = last_member(json, field);
  if (value == nullptr || !value->is_string() || value->text().empty()) {
    throw common::MalformedMessage("JSON 缺少有效的 " + field);
  }
  return value->text();
}

std::int64_t DeviceMessageHandler::require_integer(const common::JsonValue& json,
                                                   const std::string& field,
                                                   const std::string& missing_message) {
  const common::JsonValue* value = last_member(json, field);
  if (value == nullptr || !value->is_number()) throw common::MalformedMessage(missing_message);
  return integer_literal(value->text(), missing_message);
}

// ── 本机设备信息与服务声明

common::JsonValue DeviceMessageHandler::local_device_object() const {
  common::JsonValue device = common::JsonValue::make_object();
  device.put("deviceId", text(config_.device_id()));
  device.put("deviceName", text(config_.host().device_name));
  device.put("deviceType", number(static_cast<int>(DEVICE_TYPE_CAR)));
  device.put("bluetoothMac", text(config_.bluetooth_mac()));
  device.put("btName", text(config_.host().device_name));
  device.put("localIp", text(config_.local_ip()));
  device.put("remoteIp", text(config_.phone_ip()));
  device.put("port", common::JsonValue::make_number("-1"));
  device.put("businessId", number(static_cast<int>(BUSINESS_ID)));

  common::JsonValue properties = common::JsonValue::make_object();
  if (config_.display().has_value()) {
    const DisplayConfig& display = *config_.display();
    properties.put("1005", number(display.video_width()));
    properties.put("1006", number(display.video_height()));
    properties.put("1012", number(display.width()));
    properties.put("1013", number(display.height()));
    properties.put("1011", number(display.dpi()));
    properties.put("1015", number(display.fps()));
    properties.put("1014", number(display.codec()));
    if (display.gop().has_value()) properties.put("1016", number(*display.gop()));
    if (display.bitrate().has_value()) properties.put("1017", number(*display.bitrate()));
  }
  properties.put("2003", text(config_.full_model()));
  device.put("properties", std::move(properties));
  return device;
}

std::vector<ServiceConfig> DeviceMessageHandler::local_services() const {
  std::vector<ServiceConfig> services;
  if (config_.display().has_value()) {
    const DisplayConfig& display = *config_.display();
    common::JsonValue properties = common::JsonValue::make_object();
    properties.put("4001", common::JsonValue::make_number(format_density(display.density())));
    properties.put("1009", number(display.width()));
    properties.put("1010", number(display.height()));
    services.emplace_back(SERVICE_TYPE_DISPLAY, DISPLAY_SERVICE_ID, std::move(properties));
  }
  if (config_.speaker().has_value()) {
    // 键的顺序是线上格式的一部分；2102 是字符串，里面的 JSON 序列化后带转义引号。
    common::JsonValue properties = common::JsonValue::make_object();
    properties.put("2005", text(""));
    properties.put("2004", text(""));
    properties.put("2003", text(""));
    properties.put("2102", text(speaker_profile_()));
    services.emplace_back(SERVICE_TYPE_SPEAKER, SPEAKER_SERVICE_ID, std::move(properties));
  }
  if (config_.mic().has_value()) {
    // 与扬声器同样的三个空串属性；2102 只在给了能力时才挂。
    common::JsonValue properties = common::JsonValue::make_object();
    properties.put("2005", text(""));
    properties.put("2004", text(""));
    properties.put("2003", text(""));
    if (config_.mic()->profile().has_value()) {
      properties.put("2102", text(*config_.mic()->profile()));
    }
    services.emplace_back(SERVICE_TYPE_MIC, MIC_SERVICE_ID, std::move(properties));
  }
  for (const ServiceConfig& extra : config_.additional_services()) services.push_back(extra);
  return services;
}

common::JsonValue DeviceMessageHandler::service_object(const ServiceConfig& service) const {
  common::JsonValue object = common::JsonValue::make_object();
  object.put("deviceId", text(config_.device_id()));
  object.put("deviceName", text(config_.host().device_name));
  object.put("serviceType", number(service.service_type));
  object.put("serviceId", text(service.service_id));
  object.put("properties", service.properties);
  object.put("status", service.status);
  return object;
}

// ── 设备命令分派

void DeviceMessageHandler::handle(const common::Bytes& data,
                                  const std::function<void(const common::Bytes&)>& reply,
                                  DmsdpOutputs& out) {
  if (data.empty()) throw common::MalformedMessage("设备命令为空");
  const Decoded command = decode_complete(data, 0, "设备命令");
  const common::Bytes body(data.begin() + static_cast<std::ptrdiff_t>(command.next), data.end());

  switch (command.value) {
    case CMD_DEVICE_INFO:
      on_device_info(body, reply, out);
      return;
    case CMD_SERVICE_INFO: {
      const ParsedService service = parse_service(body);
      out.push_back(PeerServiceInfoEvent{service.type, service.id, service.json});
      return;
    }
    case CMD_SERVICE_STATUS: {
      if (body.size() <= 4) throw common::MalformedMessage("服务状态 103 缺少动作或服务 JSON");
      const std::int32_t action = read_s32_be(body.data(), 0);
      const common::Bytes service_body(body.begin() + 4, body.end());
      const ParsedService service = parse_service(service_body);
      if (last_member(service.json, "deviceName") == nullptr) {
        throw common::MalformedMessage("服务状态 103 缺少 deviceName");
      }
      out.push_back(ServiceStatusChangedEvent{action, service.type, service.id, service.json});
      return;
    }
    case CMD_SERVICE_REQUEST: {
      if (body.size() != 4) throw common::MalformedMessage("服务请求 104 必须是 4 字节掩码");
      const std::uint32_t mask = static_cast<std::uint32_t>(read_s32_be(body.data(), 0));
      std::vector<std::string> answered;
      for (const ServiceConfig& service : local_services()) {
        if ((mask & static_cast<std::uint32_t>(service.service_type)) != 0) {
          reply(command_with_json(CMD_SERVICE_INFO, service_object(service)));
          answered.push_back(service.service_id);
        }
      }
      out.push_back(ServicesRequestedEvent{mask, std::move(answered)});
      return;
    }
    case CMD_DISCONNECT_TYPE: {
      if (body.size() != 4) throw common::MalformedMessage("断开类型 105 必须是 4 字节整数");
      out.push_back(DisconnectTypeNotifiedEvent{read_s32_be(body.data(), 0)});
      return;
    }
    default:
      out.push_back(UnsupportedDeviceCommandEvent{MODULE_DEVICE, command.value, body});
      return;
  }
}

void DeviceMessageHandler::on_device_info(const common::Bytes& body,
                                          const std::function<void(const common::Bytes&)>& reply,
                                          DmsdpOutputs& out) {
  const common::JsonValue device = parse_object(body, "设备信息 101");
  const std::string device_id = require_identity(device, "deviceId");
  const std::int64_t device_type =
      require_integer(device, "deviceType", "设备信息 101 缺少整数 deviceType");
  const common::JsonValue* properties = last_member(device, "properties");
  if (properties != nullptr && !properties->is_object()) {
    throw common::MalformedMessage("设备信息 101 的 properties 不是对象");
  }
  if (peer_device_id_.has_value() && *peer_device_id_ != device_id) {
    throw common::MalformedMessage("同一连接里手机的设备 ID 变了");
  }
  peer_device_id_ = device_id;
  if (!local_info_sent_) {
    reply(command_with_json(CMD_DEVICE_INFO, local_device_object()));
    local_info_sent_ = true;
  }
  out.push_back(PeerDeviceInfoEvent{device_id, device_type, device});
}

DeviceMessageHandler::ParsedService DeviceMessageHandler::parse_service(const common::Bytes& body) {
  const common::JsonValue service = parse_object(body, "服务 JSON");
  require_identity(service, "deviceId");
  const std::string id = require_identity(service, "serviceId");
  const std::int64_t type =
      require_integer(service, "serviceType", "服务 JSON 缺少整数 serviceType");
  for (const char* field : {"properties", "status"}) {
    const common::JsonValue* value = last_member(service, field);
    if (value != nullptr && !value->is_object()) {
      throw common::MalformedMessage(std::string("服务 JSON 的 ") + field + " 不是对象");
    }
  }
  ParsedService parsed;
  parsed.type = type;
  parsed.id = id;
  parsed.json = service;
  return parsed;
}

std::optional<int> DeviceMessageHandler::parse_display_port(const common::Bytes& data) {
  if (data.empty()) throw common::MalformedMessage("显示消息为空");
  const Decoded command = decode_complete(data, 0, "显示命令");
  if (command.value != CMD_DISPLAY_PORT) return std::nullopt;
  const Decoded port = decode_complete(data, command.next, "显示端口");
  if (port.next != data.size() || port.value < 1 || port.value > 0xFFFF) {
    throw common::MalformedMessage("显示端口 EA 有多余数据或超出范围");
  }
  return port.value;
}

} // namespace hicar7::dmsdp
