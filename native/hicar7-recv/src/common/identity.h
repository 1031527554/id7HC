// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/identity/：
//   HostIdentity.kt（本文件内联在 IdentityAssets.kt 顶部）、BluetoothAddress.kt、DeviceId.kt、
//   IdentityAssets.kt 的 NearbyKeyMaterial。
//
// 注意：完整的身份资产解析（openhc-identity.json 的 JSON 结构与 Base64 字段）属于切片 4；
// 这里只移植"算 deviceId / 校验地址 / 承载 nearby 密钥材料"所需的最小部分。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "common/bytes.h"
#include "common/error.h"

namespace hicar7::common {

// 蓝牙地址：6 字节原值（按书写顺序，左边第一段是第 0 个字节）与 "AA:BB:CC:DD:EE:FF" 文本互转。
struct BluetoothAddress {
  static constexpr std::size_t SIZE = 6;

  // 安卓对普通应用隐藏真实蓝牙地址时返回的占位值。
  static const char* unavailable() { return "02:00:00:00:00:00"; }

  // 解析：大小写都行，分隔符也可以是 '-'（全程一致），只认 ASCII 十六进制数字。格式不对抛 RangeError。
  static Bytes parse(const std::string& text);

  /** 不抛异常的可用性判断（内部就是试着 parse）。空串、`${VAR}` 这类没展开的值都会判 false——
      服务用它把"坏值"当成"没给"，避免因为一个坏值起不来。 */
  static bool is_valid(const std::string& text) noexcept;

  // 格式化成大写、冒号分隔。长度不对抛 RangeError。
  static std::string format(const Bytes& address);
};

// 车机（本应用）对手机声明的身份。取值来自安装包里的 openhc-identity.json（不进仓库）。
struct HostIdentity {
  std::string model_id;     // 车型编号前 3 字节：6 位大写十六进制
  std::string sub_model_id; // 子编号 1 字节：2 位大写十六进制
  std::string brand;
  std::string device_name;

  // 校验：modelId 6 位大写十六进制、subModelId 2 位大写十六进制、brand/deviceName 非空。
  static HostIdentity make(const std::string& model_id, const std::string& sub_model_id,
                           const std::string& brand, const std::string& device_name);

  Bytes model_id_bytes() const;
  int sub_model_id_value() const;
};

// 车机的设备 ID：carInfo、控制通道握手、认证与设备会话里的本机标识都是它，几处必须同源。
//   deviceId = SHA-256(UTF-8(大写十六进制(车型编号 3B ‖ 子编号 1B ‖ 蓝牙地址 6B)))
// 退化规则：地址取不到（null）或是 02:00:00:00:00:00 时，哈希输入里改用 6 个 0 字节。
struct DeviceId {
  static constexpr std::size_t SIZE = 32;

  static Bytes derive(const Bytes& model_id, int sub_model_id, const Bytes& bluetooth_address);
  // bluetooth_address 为 nullptr 时按"取不到"处理。地址格式不对抛 RangeError。
  static std::string hex(const HostIdentity& host, const std::string* bluetooth_address);
};

// nearby 帧加密用的三段密钥材料。三段长度必须相同且不少于 5 字节（推导时按字节轮转）。
class NearbyKeyMaterial {
public:
  static constexpr std::size_t MIN_LENGTH = 5;

  NearbyKeyMaterial(Bytes root_key, Bytes const_a, Bytes const_b);

  const Bytes& root_key() const { return root_; }
  const Bytes& const_a() const { return a_; }
  const Bytes& const_b() const { return b_; }

  std::string describe() const {
    return "NearbyKeyMaterial(" + std::to_string(root_.size()) + " 字节 ×3，内容不显示)";
  }

private:
  Bytes root_;
  Bytes a_;
  Bytes b_;
};

// 配对认证时双方约定的服务身份（参与会话密钥推导，必须与手机一致）。
struct AuthServiceIdentity {
  std::string package_name;
  std::string service_type;

  // packageName/serviceType 都不能为空白。
  static AuthServiceIdentity make(const std::string& package_name, const std::string& service_type);

  bool operator==(const AuthServiceIdentity& other) const {
    return package_name == other.package_name && service_type == other.service_type;
  }
};

// 一份完整的身份资产：车机身份、nearby 密钥材料、认证服务身份。
// 取值来自安装包里的 openhc-identity.json（**不进仓库**，由车主/安装者提供）。
class IdentityAssets {
public:
  // 当前支持的文件格式版本。
  static constexpr int FORMAT = 1;
  // 打包进应用 assets / 放到 /var/opt/<id>/ 时的文件名。
  static const char* asset_file_name() { return "openhc-identity.json"; }

  IdentityAssets(HostIdentity host, NearbyKeyMaterial nearby_keys, AuthServiceIdentity auth_service,
                 std::string auth_envelope_version)
      : host_(std::move(host)),
        nearby_keys_(std::move(nearby_keys)),
        auth_service_(std::move(auth_service)),
        auth_envelope_version_(std::move(auth_envelope_version)) {
    if (is_blank(auth_envelope_version_)) {
      throw RangeError("envelopeVersion 不能为空");
    }
  }

  const HostIdentity& host() const { return host_; }
  const NearbyKeyMaterial& nearby_keys() const { return nearby_keys_; }
  const AuthServiceIdentity& auth_service() const { return auth_service_; }
  const std::string& auth_envelope_version() const { return auth_envelope_version_; }

  // 解析 openhc-identity.json 的内容。
  // 缺字段、类型不对或取值非法时抛 RangeError（对应上游的 IllegalArgumentException），
  // **错误信息不含密钥内容**。
  static IdentityAssets parse(const std::string& json);

  // 空串或全是空白（Kotlin 的 isBlank）。
  static bool is_blank(const std::string& text);

private:
  HostIdentity host_;
  NearbyKeyMaterial nearby_keys_;
  AuthServiceIdentity auth_service_;
  std::string auth_envelope_version_;
};

} // namespace hicar7::common
