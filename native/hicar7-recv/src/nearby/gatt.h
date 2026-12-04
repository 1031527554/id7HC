// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/nearby/{NearbyGatt.kt, NearbyGattResponder.kt}。
//
// 车机 GATT 服务端的布局（BLE 上的协议事实）与**回应规则**。两个主服务：
//
// | 服务 | 特征 | 属性 | 读 / 写 | CCCD 初值 |
// |---|---|---|---|---|
// | `FE35` | `2A00`（交换） | 读、写 | 可读可写 | — |
// | | `2A01`（通知） | 通知、指示 | 可读可写 | 开（`01 00`） |
// | | `2A02`（协同接收） | 写 | 只写 | — |
// | | `2A03`（协同通知） | 通知、指示 | 可读可写 | 关（`00 00`） |
// | `046A`（老版本） | `046C`（老版本交换） | 读、写 | 可读可写 | — |
//
// 两个服务必须**串行**添加（平台侧同一时间只接受一个待加的服务）。回应规则：
//
// | 请求 | 回应 |
// |---|---|
// | 读 `046C` | 文本 `busy`（车机没有老版本的组网地址），支持带偏移的长读；偏移超出长度回「偏移无效」 |
// | 读其他特征 | 「不允许读」，不带数据 |
// | 写布局里的特征 | 成功（要回应时把原值带回去）；分段写先攒着，执行写时拼起来算一次写 |
// | 写不认识的特征 | 「不允许写」 |
// | 读、写 `2A01`/`2A03` 的 CCCD | 读回当前值；写只收偏移 0 的 2 字节并记下来 |
//
// **本文件只做纯逻辑**：平台 BLE（BlueZ D-Bus / hci / rfkill）由 `BleTransport` 端口表达。
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "common/bytes.h"
#include "common/error.h"

namespace hicar7::nearby {

using common::Bytes;

/** UUID 用 16 字节大端（蓝牙线序）表示——与 src/nearby 里既有的 service uuid 表示一致。 */
using Uuid = Bytes;

struct GattCharacteristic {
  Uuid uuid;
  std::uint8_t properties = 0;
  bool readable = false;
  bool writable = false;
  std::optional<Bytes> client_config; // CCCD 初值；没有 CCCD 为 nullopt

  bool has_client_config() const { return client_config.has_value(); }
};

struct GattService {
  Uuid uuid;
  std::vector<GattCharacteristic> characteristics;
};

class NearbyGatt {
public:
  /** 特征属性位（蓝牙核心规范的取值）。 */
  static constexpr std::uint8_t PROPERTY_READ = 0x02;
  static constexpr std::uint8_t PROPERTY_WRITE = 0x08;
  static constexpr std::uint8_t PROPERTY_NOTIFY = 0x10;
  static constexpr std::uint8_t PROPERTY_INDICATE = 0x20;

  /** 16 位 UUID 展开成 128 位（`0000xxxx-0000-1000-8000-00805F9B34FB`）。参数是 `uint16_t`，越界在类型上就不可能。 */
  static Uuid uuid16(std::uint16_t value);

  /** 主服务（与蓝牙控制通道的 RFCOMM 服务 UUID 相同，`NearbySession::BLUETOOTH_SERVICE_UUID`）。 */
  static const Uuid& service();
  static const Uuid& legacy_service();     // 046A
  static const Uuid& exchange();           // 2A00：客户端写
  static const Uuid& notification();       // 2A01：车机通知
  static const Uuid& synergy_receive();    // 2A02：协同业务客户端写
  static const Uuid& synergy_notify();     // 2A03：协同业务车机通知
  static const Uuid& legacy_exchange();    // 046C：老版本组网地址交换
  static const Uuid& client_config();      // 2902：CCCD

  /** CCCD 的「开通知」「关」两个值（小端 16 位）。 */
  static const Bytes& notifications_enabled();
  static const Bytes& notifications_disabled();

  /** 老版本交换特征上「没有可用的组网地址」的回答：文本 `busy`。 */
  static const Bytes& legacy_busy();

  /** 按添加顺序排好的两个服务。 */
  static const std::vector<GattService>& services();

  /** 布局里的特征；不认识返回 nullptr。 */
  static const GattCharacteristic* characteristic(const Uuid& uuid);

  /**
   * 16 位 UUID 的短写（`2A00`）——**只**当这个 UUID 正好是基础 UUID 展开出来时才短写，
   * 否则给出完整的小写 UUID 字符串（对应上游 `NearbyGatt.short`）。
   */
  static std::string short_uuid(const Uuid& uuid);
};

// ── 平台端口：只表达"我们要平台做什么"
//
// 平台收到中心设备的请求后，**调用 `NearbyGattResponder`** 拿应答再回给对端——所以这个端口
// 只有"往外做"的动作，没有"往里收"的回调（收的那一侧就是 responder 的公开方法）。
class BleTransport {
public:
  virtual ~BleTransport() = default;

  /** 挂出 GATT 布局。顺序敏感：平台必须串行添加（前一个完成再加下一个）。 */
  virtual void publish_services(const std::vector<GattService>& services) = 0;

  /**
   * 传统广播：一段 Service Data（挂在 16 位 UUID `FDEE` 下）。平台负责 Flags、可连接、间隔、
   * 中档发射功率、空扫描响应；**发送地址必须是公共地址**（开了 LE 隐私就必然失败）。
   */
  virtual void advertise(const Bytes& service_data, std::uint16_t service_uuid16) = 0;

  virtual void stop_advertising() = 0;
};

/** 什么都不做的实现：没有平台 BLE 时用它（服务照常跑，只是没人能通过 BLE 发现车机）。 */
class NullBleTransport : public BleTransport {
public:
  void publish_services(const std::vector<GattService>& services) override {
    published = services.size();
  }
  void advertise(const Bytes& service_data, std::uint16_t service_uuid16) override {
    ++advertised;
    last_size = service_data.size();
    last_uuid = service_uuid16;
  }
  void stop_advertising() override { ++stopped; }

  std::size_t published = 0;
  std::uint64_t advertised = 0;
  std::uint64_t stopped = 0;
  std::size_t last_size = 0;
  std::uint16_t last_uuid = 0;
};

// ── GATT 服务端的回应规则（纯状态机；方法都加锁，对应上游 @Synchronized）
class NearbyGattResponder {
public:
  /** ATT 错误码（平台回应时原样使用）。 */
  static constexpr std::uint8_t STATUS_SUCCESS = 0x00;
  static constexpr std::uint8_t STATUS_READ_NOT_PERMITTED = 0x02;
  static constexpr std::uint8_t STATUS_WRITE_NOT_PERMITTED = 0x03;
  static constexpr std::uint8_t STATUS_INVALID_OFFSET = 0x07;
  static constexpr std::uint8_t STATUS_PREPARE_QUEUE_FULL = 0x09;
  static constexpr std::uint8_t STATUS_INVALID_ATTRIBUTE_LENGTH = 0x0D;

  static constexpr int DEFAULT_MAX_PREPARED_BYTES = 4096;

  struct Reply {
    std::uint8_t status = STATUS_SUCCESS;
    std::optional<Bytes> value;
  };

  /** 写请求的回应，以及这次凑成的完整写入（分段写还没执行时为 nullopt）。 */
  struct WriteResult {
    Reply reply;
    std::optional<Uuid> characteristic;
    std::optional<Bytes> received;
  };

  explicit NearbyGattResponder(int max_prepared_bytes = DEFAULT_MAX_PREPARED_BYTES);

  void connected(const std::string& client);
  void disconnected(const std::string& client);
  std::size_t connected_count() const;

  Reply read_characteristic(const std::string& client, const Uuid& characteristic, int offset);

  WriteResult write_characteristic(const std::string& client, const Uuid& characteristic, bool prepared,
                                   int offset, const std::optional<Bytes>& value);

  /** 执行（execute = true）或取消分段写。 */
  WriteResult execute_write(const std::string& client, bool execute);

  Reply read_descriptor(const std::string& client, const Uuid& characteristic, const Uuid& descriptor,
                        int offset);

  Reply write_descriptor(const std::string& client, const Uuid& characteristic, const Uuid& descriptor,
                         int offset, const std::optional<Bytes>& value);

  /** 客户端有没有开 `characteristic` 的通知（没写过 CCCD 时按初值）。 */
  bool notifications_enabled(const std::string& client, const Uuid& characteristic) const;

  /** 一段写入的日志描述：长度，以及看起来是不是 nearby 控制帧。**不输出内容**。 */
  static std::string describe(const Bytes& data);

private:
  struct Client {
    std::map<std::string, Bytes> client_config; // 以 UUID 的十六进制串为键（Bytes 不能直接做 map 键的比较语义）
    std::optional<Uuid> prepared_for;
    Bytes prepared;
    void reset() {
      prepared_for.reset();
      prepared.clear();
    }
  };

  const Bytes* client_config_initial(const Uuid& characteristic, const Uuid& descriptor) const;
  Client& client_or_create(const std::string& client);

  mutable std::mutex mutex_;
  int max_prepared_bytes_;
  std::map<std::string, Client> clients_;
};

} // namespace hicar7::nearby
