// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/dmsdp/DeviceMessageHandler.kt。
//
// 设备消息 module 3 / type -1：数据开头是 EA 编码的命令号，后面是命令体。
//
// | 命令 | 命令体 | 处理 |
// |---|---|---|
// | 101 设备信息 | UTF-8 JSON 对象 | 第一次收到时回本机 101，之后只更新 |
// | 102 服务信息 | UTF-8 JSON 对象 | 记录，不回 |
// | 103 服务状态 | BE32 有符号动作 ‖ 服务 JSON | 不回 |
// | 104 服务请求 | BE32 服务类型掩码 | 对掩码命中的本机服务逐条回 102 |
// | 105 断开类型 | BE32 有符号整数 | 不回 |
//
// 本机 101 每条连接只发一次，避免双方互相回 101 形成回声（本地约束，不是手机规范）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "common/bytes.h"
#include "common/json.h"
#include "dmsdp/dmsdp_config.h"
#include "dmsdp/dmsdp_output.h"

namespace hicar7::dmsdp {

class DeviceMessageHandler {
public:
  constexpr static std::uint32_t MODULE_DEVICE = 3;
  constexpr static std::uint32_t MODULE_DISPLAY = 5;
  constexpr static std::int32_t TYPE_DEVICE_DATA = -1;
  constexpr static int CMD_DEVICE_INFO = 101;
  constexpr static int CMD_SERVICE_INFO = 102;
  constexpr static int CMD_SERVICE_STATUS = 103;
  constexpr static int CMD_SERVICE_REQUEST = 104;
  constexpr static int CMD_DISCONNECT_TYPE = 105;

  // module 5 里手机交付 HiSight 端口的命令号：`EA(101) ‖ EA(端口)`。
  constexpr static int CMD_DISPLAY_PORT = 101;

  // 车机在设备信息里的角色，以及设备信息里的业务号（不是业务 20）。
  constexpr static std::int64_t DEVICE_TYPE_CAR = 4;
  constexpr static std::int64_t BUSINESS_ID = 1;

  // config 按值保存（我们踩过"引用临时对象"的坑：`DeviceMessageHandler(config())` 会悬垂）。
  // speaker_profile 默认为空 → 每次取配置里的扬声器声明（上游 speakerProfile 的默认值）。
  explicit DeviceMessageHandler(DmsdpConfig config,
                                std::function<std::string()> speaker_profile = {});

  // 处理一条设备记录数据（**不含** 11 字节 `$` 记录头）。格式不对抛 MalformedMessage。
  // reply 收到的是待发的设备记录数据；事件按产生顺序追加到 out（与上游 reply/emit 回调时机一致）。
  void handle(const common::Bytes& data, const std::function<void(const common::Bytes&)>& reply,
              DmsdpOutputs& out);

  // 本机设备信息 101：字段顺序与取值都是线上格式的一部分。
  common::JsonValue local_device_object() const;

  // 本机声明的服务：显示在前，扬声器其次，麦克风再次，其余按配置顺序。
  std::vector<ServiceConfig> local_services() const;

  // 一条服务声明（102 的内容）。
  common::JsonValue service_object(const ServiceConfig& service) const;

  // module 5 / type -1：`EA(101) ‖ EA(端口)`，必须正好用完。命令不是 101 返回 nullopt
  // （交给调用方按未支持处理）；端口编码不对抛 MalformedMessage。
  static std::optional<int> parse_display_port(const common::Bytes& data);

  // EA(命令) ‖ JSON（UTF-8，紧凑、键顺序不变）。
  static common::Bytes command_with_json(int command, const common::JsonValue& json);

  struct Decoded {
    std::int32_t value = 0;
    std::size_t next = 0;
  };

  // 在一段完整数据里解 EA：缺结束位一律算格式错误（对应上游 Ea.decodeComplete）。
  static Decoded decode_complete(const std::uint8_t* data, std::size_t size, std::size_t offset,
                                 const std::string& what);
  static Decoded decode_complete(const common::Bytes& data, std::size_t offset,
                                 const std::string& what) {
    return decode_complete(data.data(), data.size(), offset, what);
  }

  bool local_info_sent() const { return local_info_sent_; }
  const std::optional<std::string>& peer_device_id() const { return peer_device_id_; }

  const DmsdpConfig& config() const { return config_; }

private:
  struct ParsedService {
    std::int64_t type = 0;
    std::string id;
    common::JsonValue json;
  };

  void on_device_info(const common::Bytes& body,
                      const std::function<void(const common::Bytes&)>& reply, DmsdpOutputs& out);

  static ParsedService parse_service(const common::Bytes& body);
  static common::JsonValue parse_object(const common::Bytes& body, const std::string& what);
  static std::string require_identity(const common::JsonValue& json, const std::string& field);
  // 取整数字段：必须是 JSON 数字且字面量是整数（"1.0"/"true"/"\"1\"" 都不算）。
  static std::int64_t require_integer(const common::JsonValue& json, const std::string& field,
                                      const std::string& missing_message);
  // kotlinx 的树解析遇到重复键取**最后一个**；我们的 JsonValue::find 取第一个 —— 这里要最后那个。
  static const common::JsonValue* last_member(const common::JsonValue& object,
                                              const std::string& key);

  DmsdpConfig config_;
  std::function<std::string()> speaker_profile_;
  std::optional<std::string> peer_device_id_;
  bool local_info_sent_ = false;
};

} // namespace hicar7::dmsdp
