// SPDX-License-Identifier: GPL-3.0-only
#include "nearby/pairing_qr_code.h"

#include <cctype>

#include "common/error.h"

namespace hicar7::nearby {
namespace {

inline constexpr char kPrefix[] = "hicar://car/connect?";
inline constexpr char kUnsafe[] = "&=#%+?";

bool is_unsafe(char c) {
  for (const char* p = kUnsafe; *p != '\0'; ++p) {
    if (*p == c) return true;
  }
  return false;
}

bool is_whitespace(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

bool is_control(char c) {
  const unsigned char value = static_cast<unsigned char>(c);
  return value < 0x20 || value == 0x7F;
}

bool all_digits(const std::string& text) {
  if (text.empty()) return false;
  for (const char c : text) {
    if (c < '0' || c > '9') return false;
  }
  return true;
}

} // namespace

std::string qr_display_name(const std::string& name) {
  /* 先去首尾空白（与上游 name.trim() 一致） */
  std::size_t begin = 0;
  std::size_t end = name.size();
  while (begin < end && is_whitespace(name[begin])) ++begin;
  while (end > begin && is_whitespace(name[end - 1])) --end;

  std::string out;
  out.reserve(end - begin);
  for (std::size_t i = begin; i < end; ++i) {
    const char c = name[i];
    out.push_back(is_unsafe(c) || is_whitespace(c) || is_control(c) ? '_' : c);
  }
  if (out.empty()) throw common::RangeError("车机名不能为空");
  return out;
}

std::string build_pairing_qr(const PairingQrInput& input) {  /* 地址：格式不对会抛 RangeError；解析后再格式化，保证大写冒号分隔 */
  const common::Bytes raw = common::BluetoothAddress::parse(input.bluetooth_address);
  const std::string address = common::BluetoothAddress::format(raw);
  if (address == common::BluetoothAddress::unavailable()) {
    throw common::RangeError("二维码里必须是车机真实的蓝牙地址（不是占位地址）");
  }
  if (input.pin.size() != 6 || !all_digits(input.pin)) {
    throw common::RangeError("连接码必须是 6 位数字");
  }
  const std::string name =
      qr_display_name(input.device_name.empty() ? input.host.device_name : input.device_name);
  const char* ability = input.supports_usb ? QR_ABILITY_WIRELESS_AND_USB : QR_ABILITY_WIRELESS;

  std::string text = kPrefix;
  text += "devicename=" + name;
  text += "&mac=" + address;
  text += "&moduleid=" + input.host.model_id;
  text += "&submoduleid=" + input.host.sub_model_id;
  text += "&pin=" + input.pin;
  text += "&ability=" + std::string(ability);
  return text;
}

PairingInfo make_pairing_info(const PairingQrInput& input) {
  PairingInfo info;
  if (input.bluetooth_address.empty()) {
    /* MGU 的 Linux 侧不暴露蓝牙控制器：这个地址只能由外部提供（见头文件与 docs/wireless-session.md） */
    info.reason = "还不知道车机的蓝牙地址（MGU 的 Linux 侧读不到它；请从车机界面读出来后用 --bluetooth 传入）";
    return info;
  }
  try {
    info.qr = build_pairing_qr(input);
    info.available = true;
  } catch (const common::RangeError& error) {
    info.reason = error.what();
  }
  return info;
}

} // namespace hicar7::nearby
