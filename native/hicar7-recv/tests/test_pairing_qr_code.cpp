// SPDX-License-Identifier: GPL-3.0-only
// 配对二维码载荷的测试：**逐字节**断言（参数顺序是线上格式的一部分），外加名称消毒与各类拒绝。
#include "nearby/pairing_qr_code.h"

#include "check.h"
#include "common/error.h"
#include "common/identity.h"

#include <string>

using hicar7::common::HostIdentity;
using hicar7::nearby::build_pairing_qr;
using hicar7::nearby::PairingQrInput;
using hicar7::nearby::qr_display_name;

namespace {

HostIdentity host() { return HostIdentity::make("A1B2C3", "4D", "BMW", "BMW MGU"); }

PairingQrInput base() {
  PairingQrInput input;
  input.host = host();
  input.bluetooth_address = "aa-bb-cc-dd-ee-ff";
  input.pin = "012345";
  input.supports_usb = false;
  return input;
}

} // namespace

HICAR7_TEST(pairing_qr_is_byte_exact_and_normalises_the_address) {
  const std::string qr = build_pairing_qr(base());
  CHECK_EQ(qr, std::string("hicar://car/connect?devicename=BMW_MGU&mac=AA:BB:CC:DD:EE:FF"
                           "&moduleid=A1B2C3&submoduleid=4D&pin=012345&ability=4"));

  /* 大小写与分隔符都归一化成大写冒号分隔 */
  PairingQrInput upper = base();
  upper.bluetooth_address = "AA:BB:CC:DD:EE:FF";
  CHECK_EQ(build_pairing_qr(upper), qr);

  PairingQrInput mixed = base();
  mixed.bluetooth_address = "Aa-Bb-Cc-Dd-Ee-Ff";
  CHECK_EQ(build_pairing_qr(mixed), qr);
}

HICAR7_TEST(pairing_qr_ability_reflects_usb_support) {
  PairingQrInput input = base();
  input.supports_usb = true;
  const std::string qr = build_pairing_qr(input);
  CHECK_TRUE(qr.find("&ability=6") != std::string::npos);

  input.supports_usb = false;
  CHECK_TRUE(build_pairing_qr(input).find("&ability=4") != std::string::npos);
}

HICAR7_TEST(pairing_qr_uses_override_name_and_falls_back_to_host_name) {
  PairingQrInput input = base();
  input.device_name = "My Car";
  CHECK_TRUE(build_pairing_qr(input).find("devicename=My_Car&") != std::string::npos);

  input.device_name = "";   // 空 = 用 host.device_name
  CHECK_TRUE(build_pairing_qr(input).find("devicename=BMW_MGU&") != std::string::npos);
}

HICAR7_TEST(pairing_qr_display_name_sanitises_and_trims) {
  CHECK_EQ(qr_display_name("BMW MGU"), std::string("BMW_MGU"));
  CHECK_EQ(qr_display_name("  BMW  "), std::string("BMW"));
  CHECK_EQ(qr_display_name("a&b=c#d%e+f?g h\ti"), std::string("a_b_c_d_e_f_g_h_i"));
  CHECK_EQ(qr_display_name("已消毒的_名字"), std::string("已消毒的_名字"));   // 非 ASCII 原样保留（建议用 ASCII）
  CHECK_THROWS(hicar7::common::RangeError, qr_display_name("   "));
  CHECK_THROWS(hicar7::common::RangeError, qr_display_name(""));
}

HICAR7_TEST(pairing_qr_rejects_bad_pin_address_and_name) {
  PairingQrInput short_pin = base();
  short_pin.pin = "12345";
  CHECK_THROWS(hicar7::common::RangeError, build_pairing_qr(short_pin));

  PairingQrInput alpha_pin = base();
  alpha_pin.pin = "12345a";
  CHECK_THROWS(hicar7::common::RangeError, build_pairing_qr(alpha_pin));

  /* 占位地址（安卓对普通应用隐藏真实地址时的取值）不能用来凑数 */
  PairingQrInput placeholder = base();
  placeholder.bluetooth_address = "02:00:00:00:00:00";
  CHECK_THROWS(hicar7::common::RangeError, build_pairing_qr(placeholder));

  PairingQrInput garbage = base();
  garbage.bluetooth_address = "zz:zz:zz:zz:zz:zz";
  CHECK_THROWS(hicar7::common::RangeError, build_pairing_qr(garbage));

  PairingQrInput no_name = base();
  no_name.device_name = "  ";
  CHECK_THROWS(hicar7::common::RangeError, build_pairing_qr(no_name));
}

HICAR7_TEST(pairing_info_says_why_when_it_cannot_build_one) {
  /* 没有蓝牙地址（MGU 的现实情况）→ 说得清"要外部提供" */
  PairingQrInput no_bt = base();
  no_bt.bluetooth_address = "";
  const hicar7::nearby::PairingInfo missing = hicar7::nearby::make_pairing_info(no_bt);
  CHECK_TRUE(!missing.available);
  CHECK_TRUE(missing.qr.empty());
  CHECK_TRUE(missing.reason.find("蓝牙地址") != std::string::npos);

  /* 有地址但格式/取值不对 → 原因来自具体校验（不抛异常） */
  PairingQrInput placeholder = base();
  placeholder.bluetooth_address = "02:00:00:00:00:00";
  const hicar7::nearby::PairingInfo bad = hicar7::nearby::make_pairing_info(placeholder);
  CHECK_TRUE(!bad.available);
  CHECK_TRUE(bad.reason.find("真实") != std::string::npos);

  PairingQrInput short_pin = base();
  short_pin.pin = "123";
  const hicar7::nearby::PairingInfo pin = hicar7::nearby::make_pairing_info(short_pin);
  CHECK_TRUE(!pin.available);
  CHECK_TRUE(pin.reason.find("6 位数字") != std::string::npos);

  /* 全都对 → 载荷与 build_pairing_qr 完全一致 */
  const hicar7::nearby::PairingInfo ok = hicar7::nearby::make_pairing_info(base());
  CHECK_TRUE(ok.available);
  CHECK_TRUE(ok.reason.empty());
  CHECK_EQ(ok.qr, build_pairing_qr(base()));
}