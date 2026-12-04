// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/common/identity/：BluetoothAddress.kt、DeviceId.kt、
// IdentityAssets.kt（HostIdentity、NearbyKeyMaterial、AuthServiceIdentity、IdentityAssets.parse）。
#include "common/identity.h"

#include "common/error.h"
#include "common/json.h"
#include "common/sha256.h"

#include <cstdlib>
#include <string>

namespace hicar7::common {
namespace {

int hex_digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

const char* kAddressFormatError = "蓝牙地址格式应为 AA:BB:CC:DD:EE:FF";

bool is_upper_hex(const std::string& text, std::size_t length) {
  if (text.size() != length) return false;
  for (char c : text) {
    if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) return false;
  }
  return true;
}

Bytes hex_to_bytes_env(const std::string& text) {
  Bytes out(text.size() / 2);
  for (std::size_t i = 0; i < out.size(); ++i) {
    const int hi = hex_digit(text[i * 2]);
    const int lo = hex_digit(text[i * 2 + 1]);
    if (hi < 0 || lo < 0) throw RangeError("不是十六进制字符: 位置 " + std::to_string(i * 2));
    out[i] = static_cast<std::uint8_t>((hi << 4) | lo);
  }
  return out;
}

} // namespace

Bytes BluetoothAddress::parse(const std::string& text) {
  if (text.size() != 17) throw RangeError(kAddressFormatError);
  const char sep = text[2];
  if (sep != ':' && sep != '-') throw RangeError(kAddressFormatError);
  Bytes out(SIZE);
  for (std::size_t i = 0; i < SIZE; ++i) {
    if (i > 0 && text[i * 3 - 1] != sep) throw RangeError(kAddressFormatError);
    const int hi = hex_digit(text[i * 3]);
    const int lo = hex_digit(text[i * 3 + 1]);
    if (hi < 0 || lo < 0) throw RangeError(kAddressFormatError);
    out[i] = static_cast<std::uint8_t>((hi << 4) | lo);
  }
  return out;
}

bool BluetoothAddress::is_valid(const std::string& text) noexcept {
  try {
    (void)parse(text);
    return true;
  } catch (...) {
    return false;
  }
}

std::string BluetoothAddress::format(const Bytes& address) {
  if (address.size() != SIZE) throw RangeError("蓝牙地址应为 6 字节");
  const std::string hex = to_hex(address, true);
  std::string out;
  out.reserve(17);
  for (std::size_t i = 0; i < SIZE; ++i) {
    if (i > 0) out.push_back(':');
    out.append(hex, i * 2, 2);
  }
  return out;
}

HostIdentity HostIdentity::make(const std::string& model_id, const std::string& sub_model_id,
                                const std::string& brand, const std::string& device_name) {
  if (!is_upper_hex(model_id, 6)) throw RangeError("modelId 必须是 6 位大写十六进制");
  if (!is_upper_hex(sub_model_id, 2)) throw RangeError("subModelId 必须是 2 位大写十六进制");
  // 上游是 isNotBlank()：全空白也算空（"  " 必须被拒，见 IdentityAssetsTest 的 rejectsBadInput）
  if (IdentityAssets::is_blank(brand)) throw RangeError("brand 不能为空");
  if (IdentityAssets::is_blank(device_name)) throw RangeError("deviceName 不能为空");  HostIdentity out;
  out.model_id = model_id;
  out.sub_model_id = sub_model_id;
  out.brand = brand;
  out.device_name = device_name;
  return out;
}

Bytes HostIdentity::model_id_bytes() const {
  if (!is_upper_hex(model_id, 6)) throw RangeError("modelId 必须是 6 位大写十六进制");
  return hex_to_bytes_env(model_id);
}

int HostIdentity::sub_model_id_value() const {
  if (!is_upper_hex(sub_model_id, 2)) throw RangeError("subModelId 必须是 2 位大写十六进制");
  return hex_to_bytes_env(sub_model_id)[0];
}

Bytes DeviceId::derive(const Bytes& model_id, int sub_model_id, const Bytes& bluetooth_address) {
  if (model_id.size() != 3) throw RangeError("车型编号应为 3 字节");
  if (sub_model_id < 0 || sub_model_id > 0xFF) throw RangeError("子编号应为 1 字节");
  if (bluetooth_address.size() != BluetoothAddress::SIZE) throw RangeError("蓝牙地址应为 6 字节");

  const Bytes unavailable = {0x02, 0x00, 0x00, 0x00, 0x00, 0x00};
  const bool zeronize = bluetooth_address == unavailable;

  Bytes raw = model_id;
  raw.push_back(static_cast<std::uint8_t>(sub_model_id));
  for (std::size_t i = 0; i < BluetoothAddress::SIZE; ++i) {
    raw.push_back(zeronize ? 0 : bluetooth_address[i]);
  }
  const std::string text = to_hex(raw, true);
  return Sha256::hash(text);
}

std::string DeviceId::hex(const HostIdentity& host, const std::string* bluetooth_address) {
  Bytes address;
  if (bluetooth_address == nullptr) {
    address.assign(BluetoothAddress::SIZE, 0);
  } else {
    address = BluetoothAddress::parse(*bluetooth_address);
  }
  return to_hex(derive(host.model_id_bytes(), host.sub_model_id_value(), address), true);
}

NearbyKeyMaterial::NearbyKeyMaterial(Bytes root_key, Bytes const_a, Bytes const_b)
    : root_(std::move(root_key)), a_(std::move(const_a)), b_(std::move(const_b)) {
  if (root_.size() < MIN_LENGTH) {
    throw RangeError("rootKey 至少 " + std::to_string(MIN_LENGTH) + " 字节");
  }
  if (root_.size() != a_.size() || a_.size() != b_.size()) {
    throw RangeError("rootKey/constA/constB 长度必须相同");
  }
}

// ── AuthServiceIdentity / IdentityAssets（IdentityAssets.kt:69-152）

bool IdentityAssets::is_blank(const std::string& text) {
  for (unsigned char c : text) {
    if (c != ' ' && c != '\t' && c != '\n' && c != '\v' && c != '\f' && c != '\r') return false;
  }
  return true;
}

AuthServiceIdentity AuthServiceIdentity::make(const std::string& package_name,
                                              const std::string& service_type) {
  if (IdentityAssets::is_blank(package_name)) throw RangeError("packageName 不能为空");
  if (IdentityAssets::is_blank(service_type)) throw RangeError("serviceType 不能为空");
  AuthServiceIdentity out;
  out.package_name = package_name;
  out.service_type = service_type;
  return out;
}

namespace {

std::string upper_ascii(std::string text) {
  for (char& c : text) {
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  }
  return text;
}

const JsonValue& require_object(const JsonValue& parent, const std::string& key) {
  const JsonValue* child = parent.find(key);
  if (child == nullptr) throw RangeError("缺少 " + key);
  if (!child->is_object()) throw RangeError(key + " 必须是 JSON 对象");
  return *child;
}

std::string require_string(const JsonValue& parent, const std::string& key) {
  const JsonValue* value = parent.find(key);
  if (value == nullptr) throw RangeError("缺少 " + key);
  if (!value->is_string()) throw RangeError(key + " 必须是字符串");
  return value->text();
}

Bytes require_base64(const JsonValue& parent, const std::string& key) {
  const std::string text = require_string(parent, key);
  try {
    return base64_decode(text);
  } catch (const RangeError&) {
    throw RangeError(key + " 不是合法 Base64");
  }
}

// 上游用 JsonPrimitive.intOrNull：数字字面量可以直接取整；字符串形式也接受。
int format_value(const JsonValue& value) {
  if (value.is_number()) return std::atoi(value.text().c_str());
  if (value.is_string()) return std::atoi(value.text().c_str());
  return -1;
}

} // namespace

IdentityAssets IdentityAssets::parse(const std::string& json) {
  JsonValue root;
  try {
    root = JsonCodec::parse(json, "身份资产");
  } catch (const MalformedMessage&) {
    // 上游把解析库的异常换成不带原文的 IllegalArgumentException
    throw RangeError("身份资产不是合法 JSON");
  }
  if (!root.is_object()) throw RangeError("根节点 必须是 JSON 对象");

  const JsonValue* format = root.find("format");
  if (format == nullptr) throw RangeError("缺少 format");
  if (format_value(*format) != FORMAT) {
    throw RangeError("身份资产 format 必须是 " + std::to_string(FORMAT));
  }

  const JsonValue& host = require_object(root, "host");
  const JsonValue& keys = require_object(root, "nearbyKeys");
  const JsonValue& auth = require_object(root, "authService");

  HostIdentity host_identity = HostIdentity::make(
      upper_ascii(require_string(host, "modelId")), upper_ascii(require_string(host, "subModelId")),
      require_string(host, "brand"), require_string(host, "deviceName"));

  NearbyKeyMaterial material(require_base64(keys, "rootKey"), require_base64(keys, "constA"),
                             require_base64(keys, "constB"));

  AuthServiceIdentity service =
      AuthServiceIdentity::make(require_string(auth, "packageName"), require_string(auth, "serviceType"));

  return IdentityAssets(std::move(host_identity), std::move(material), std::move(service),
                        require_string(auth, "envelopeVersion"));
}

} // namespace hicar7::common