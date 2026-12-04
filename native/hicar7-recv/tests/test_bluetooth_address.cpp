// SPDX-License-Identifier: GPL-3.0-only
// `BluetoothAddress::is_valid` 的用例：它是"服务把坏值当没给"的依据（systemd 变量没展开时
// 会原样传进来，甚至传空串），所以必须对这几类输入给出确定的判断。
#include "common/identity.h"

#include "check.h"

#include <string>

using hicar7::common::BluetoothAddress;

HICAR7_TEST(bluetooth_address_is_valid_accepts_real_addresses) {
  CHECK_TRUE(BluetoothAddress::is_valid("AA:BB:CC:DD:EE:FF"));
  CHECK_TRUE(BluetoothAddress::is_valid("aa:bb:cc:dd:ee:ff"));   // 小写也行
  CHECK_TRUE(BluetoothAddress::is_valid("AA-BB-CC-DD-EE-FF"));   // 连字符也行（全程一致）
}

HICAR7_TEST(bluetooth_address_is_valid_rejects_what_a_bad_unit_gives) {
  CHECK_TRUE(!BluetoothAddress::is_valid(""));                    // 空串（变量展开成空）
  CHECK_TRUE(!BluetoothAddress::is_valid("${HICAR7_BLUETOOTH}")); // 变量**没展开**
  CHECK_TRUE(!BluetoothAddress::is_valid("xyz"));
  CHECK_TRUE(!BluetoothAddress::is_valid("AA:BB:CC:DD:EE"));      // 段数不对
  CHECK_TRUE(!BluetoothAddress::is_valid("AA:BB:CC:DD:EE:FF:00"));
  CHECK_TRUE(!BluetoothAddress::is_valid("AA:BB:CC:DD:EE:GG"));   // 非十六进制
}
