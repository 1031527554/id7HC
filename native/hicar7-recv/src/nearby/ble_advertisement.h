// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/BleAdvertisement.kt。
//
// 车机的 BLE 广播：没配对的手机靠它弹「发现车机」，配对过的手机靠它回连——两种情况发的是**同一份**广播。
//
// 广播数据里只有一段 Service Data，挂在 16 位服务 UUID `FDEE` 下，载荷按 `[tag][值]` 顺序拼接：
//
// | 偏移 | 内容 |
// |---|---|
// | 0 | 版本 `01` |
// | 1 | `01` |
// | 2 | 能力：`01`；声明「本机用随机地址广播」时 `0F` |
// | 3 | tag `03`，后跟车型编号前 6 位转成的 3 字节 |
// | 7 | tag `04`，后跟车型编号后 2 位转成的 1 字节 |
// | 9 | tag `10`，后跟 1 字节序列号 |
// | （可选） | tag `11`，后跟 1 字节有符号发射功率（dBm） |
// | （可选，最后） | `FF 01`：声明随机地址时追加 |
//
// **载荷里没有任何和配对关系、单车身份有关的字段**：手机拿到的车机地址是这条广播的发送地址，
// 与车型编号一起算「车机 ID」去查它自己的信任表——查得到就免码回连，查不到就当新车。
// 所以发送地址必须是车机经典蓝牙的公共地址（系统蓝牙栈开了 LE 隐私就会失败，见 docs/nearby-ble.md）。
//
// 无状态、线程安全（纯函数）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include "common/bytes.h"
#include "common/error.h"
#include "common/identity.h"

namespace hicar7::nearby {

class BleAdvertisement {
public:
  /** Service Data 所在的服务 UUID（16 位 `FDEE`）。 */
  static constexpr std::uint16_t SERVICE_DATA_UUID16 = 0xFDEE;

  static constexpr std::uint8_t VERSION = 0x01;
  static constexpr std::uint8_t TAG_MODEL_ID = 0x03;
  static constexpr std::uint8_t TAG_SUB_MODEL_ID = 0x04;
  static constexpr std::uint8_t TAG_SEQUENCE = 0x10;
  static constexpr std::uint8_t TAG_TX_POWER = 0x11;
  /** 声明随机地址时追加在末尾的一项：tag `FF`、值 `01`。 */
  static constexpr std::uint8_t TAG_RANDOM_ADDRESS = 0xFF;

  static constexpr std::uint8_t ABILITY_DEFAULT = 0x01;
  static constexpr std::uint8_t ABILITY_RANDOM_ADDRESS = 0x0F;

  /** 默认载荷长度（不带可选项）。 */
  static constexpr std::size_t PAYLOAD_LENGTH = 11;
  /** 传统广播数据的上限（字节）。 */
  static constexpr std::size_t MAX_LEGACY_DATA = 31;

  /** 广播载荷的可选项。构造即校验（对应上游 `Options` 的 `init { require(...) }`）。 */
  struct Options {
    bool declare_random_address;
    std::optional<int> tx_power_dbm;

    // 全部定义放在 .cpp：嵌套类里写默认成员初始化器会让编译器在**外层类还不完整**时求值
    // 构造函数的异常规格（曾编译报错 "default member initializer ... needed within definition"）
    Options();
    Options(bool declare_random_address_in, std::optional<int> tx_power_dbm_in);

    /** 只声明随机地址（读起来比 `Options(true, std::nullopt)` 清楚）。 */
    static Options with_random_address();
    static Options with_tx_power(int dbm);
  };

  /** 拼 Service Data 载荷。序列号必须在 0..255（否则抛 RangeError）。 */
  static common::Bytes payload(const common::HostIdentity& host, int sequence,
                               Options options = Options());

  /** 下一个序列号（加 1，模 256）。 */
  static int next_sequence(int current) { return (current + 1) & 0xFF; }

  /**
   * 系统蓝牙栈按 `payload` 实际发出的传统广播数据：
   * `02 01 02`（Flags：一般可发现）+ `长度 16 EE FD`（16 位 UUID 的 Service Data，UUID 小端）+ 载荷。
   * 只用来记日志、核对；交给平台层的只有 Service Data 本身。
   */
  static common::Bytes legacy_advertising_data(const common::Bytes& payload);
};

} // namespace hicar7::nearby
