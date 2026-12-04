// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/CarInfo.kt。
//
// carInfo：车机经 USB 控制传输交给手机的 91 字节结构，手机据此切成 USB 网卡，再来连车机的 IP:端口。
//
// 布局（多字节整数都是小端）：
//   "hwnearby" | u16 总长 91 | 9 字节固定头 | 之后是 TLV，tag 和长度各 1 字节（不是 EA）：
//   01 03 车型编号前 3 字节   02 01 子编号 1 字节   03 20 deviceId 32 字节
//   04 06 蓝牙地址 6 字节     06 0E 车机 IP 文本 14 字节   07 04 端口 u32
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "common/bytes.h"
#include "common/identity.h"

namespace hicar7::nearby {

class CarInfo {
public:
  static constexpr int LENGTH = 91;

  static constexpr int TAG_MODEL_ID = 1;
  static constexpr int TAG_SUB_MODEL_ID = 2;
  static constexpr int TAG_DEVICE_ID = 3;
  static constexpr int TAG_BLUETOOTH = 4;
  static constexpr int TAG_HOST_IP = 6;
  static constexpr int TAG_PORT = 7;

  static constexpr std::size_t MODEL_ID_SIZE = 3;
  static constexpr std::size_t DEVICE_ID_SIZE = 32;
  static constexpr std::size_t BLUETOOTH_SIZE = 6;
  static constexpr std::size_t HOST_IP_LENGTH = 14;

  CarInfo(hicar7::common::Bytes model_id, int sub_model_id, hicar7::common::Bytes device_id,
          hicar7::common::Bytes bluetooth_address, std::string host_ip, int port);

  const hicar7::common::Bytes& model_id() const { return model_; }
  int sub_model_id() const { return sub_model_id_; }
  const hicar7::common::Bytes& device_id() const { return id_; }
  const hicar7::common::Bytes& bluetooth_address() const { return bt_; }
  const std::string& host_ip() const { return host_ip_; }
  int port() const { return port_; }

  hicar7::common::Bytes encode() const;

  // 自测与诊断用。布局与上面不符时抛 MalformedMessage。
  static CarInfo parse(const hicar7::common::Bytes& data);

  static CarInfo create(const hicar7::common::HostIdentity& identity,
                        const hicar7::common::Bytes& device_id,
                        const hicar7::common::Bytes& bluetooth_address, const std::string& host_ip,
                        int port);

  // 车机 IP 必须是规范的 IPv4 点分十进制（不带前导 0），而且正好 14 个字符。
  static void require_valid_host_ip(const std::string& ip);
  static void require_valid_port(int port);

  // toString：不显示标识类字段。
  std::string describe() const {
    return "CarInfo(" + host_ip_ + ":" + std::to_string(port_) + "，标识类字段不显示)";
  }

private:
  hicar7::common::Bytes model_;
  int sub_model_id_;
  hicar7::common::Bytes id_;
  hicar7::common::Bytes bt_;
  std::string host_ip_;
  int port_;
};

} // namespace hicar7::nearby
