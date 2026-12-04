// SPDX-License-Identifier: GPL-3.0-only
// 扫码配对的二维码内容（派生自 OpenHC GPL-3.0-only core/nearby/PairingQrCode.kt）。
//
// 一条深链接，参数顺序固定，**不做 URL 编码**：
//   hicar://car/connect?devicename=<名称>&mac=<车机蓝牙地址>&moduleid=<车型编号前 6 位>&submoduleid=<后 2 位>&pin=<连接码>&ability=<能力>
//
// · `mac`：车机**经典蓝牙公共地址**，大写、冒号分隔。手机按它连车机蓝牙，也用它和车型编号算「车机 ID」
//   决定要不要输码 —— 所以必须是**真实地址**，且与握手里 deviceId 用的是同一个。
// · `moduleid`/`submoduleid`：车型编号拆成 6+2 位，与 deviceId、认证里的车型同源。
// · `pin`：本次首次配对用的 6 位连接码（保留前导 0），与屏上显示的是同一个。
// · `ability`：只支持无线填 `4`，同时支持 USB 填 `6`（逐位含义未查明）。
//
// **本机现实约束（M0 实测）**：MGU 的 Linux 侧不暴露蓝牙控制器（无 HCI/BlueZ），
// 所以这个地址**取不到**，必须由外部提供（车主从车机界面/BMW 工具读到后给 `--bluetooth`）。
// 拿不到真实地址时**不能**用占位地址凑数：那样手机算出的车机 ID 与握手不一致。
#pragma once

#include <string>

#include "common/identity.h"

namespace hicar7::nearby {

/** 只支持无线连接时 `ability` 的取值。 */
inline constexpr char QR_ABILITY_WIRELESS[] = "4";
/** 同时支持 USB 时 `ability` 的取值。 */
inline constexpr char QR_ABILITY_WIRELESS_AND_USB[] = "6";

struct PairingQrInput {
  common::HostIdentity host;              // 车型编号（6+2 位十六进制）与默认车机名
  std::string bluetooth_address;          // 车机真实蓝牙地址（大小写/`:`/`-` 都行）
  std::string pin;                        // 6 位数字连接码
  bool supports_usb = false;              // 决定 ability
  std::string device_name;                // 空 = 用 host.device_name
};

/** 车机名消毒：`&=#%+?`、空白与控制字符换成 `_`（名称只在手机上显示，建议用 ASCII）。
    先去首尾空白；结果为空则抛 RangeError（对应上游 require）。 */
std::string qr_display_name(const std::string& name);

/** 生成二维码内容。地址格式不对/是占位地址、连接码不是 6 位数字、车机名为空 → 抛 RangeError。 */
std::string build_pairing_qr(const PairingQrInput& input);

/** 能不能给出二维码，以及为什么给不出（给应用显示用；**不抛异常**）。 */
struct PairingInfo {
  bool available = false;
  std::string qr;        // available 时是完整载荷
  std::string reason;    // 不可用时的人类可读原因（可直接显示/记日志）
};

/** 把"有没有蓝牙地址 / 连接码对不对 / 名称合法吗"汇成一句话：能出就出，不能出就说清原因。
    **不抛异常**——车机上"显示不出二维码"必须变成屏幕上的一句话，而不是崩掉或静默。 */
PairingInfo make_pairing_info(const PairingQrInput& input);

} // namespace hicar7::nearby
