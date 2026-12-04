# nearby 的 BLE 部分（广播载荷 + GATT 布局与应答）

- 日期：2026-11-26
- 对应里程碑：M5 无线（离线可做的那半边）
- 上游：`core/nearby/{BleAdvertisement.kt, NearbyGatt.kt, NearbyGattResponder.kt}` 与测试 `BleAdvertisementTest.kt`、`NearbyGattTest.kt`
- 代码：[`src/nearby/ble_advertisement.{h,cpp}`](../native/hicar7-recv/src/nearby/ble_advertisement.h)、[`src/nearby/gatt.{h,cpp}`](../native/hicar7-recv/src/nearby/gatt.h)、测试 [`tests/test_nearby_ble.cpp`](../native/hicar7-recv/tests/test_nearby_ble.cpp)

## 1. 已移植什么（纯逻辑，19 个用例）

| 部分 | 内容 |
|---|---|
| **广播载荷** | `BleAdvertisement::payload(host, sequence, options)` 逐字节对齐：版本/常量/能力、`03`+车型前 3 字节、`04`+子编号、`10`+序列号；可选 `11`+发射功率（有符号，`-7` → `f9`）、`ff 01`（声明随机地址）。序列号 0..255，越界抛 `RangeError`；`next_sequence` 模 256 |
| **空口数据** | `legacy_advertising_data`：`02 01 02`（Flags 一般可发现）+ `长度 16 EE FD`（16 位 UUID 小端）+ 载荷；超 31 字节抛 `RangeError`（24 字节载荷正好 31） |
| **GATT 布局** | 两个服务**按添加顺序**：`FE35`（`2A00` 读写 / `2A01` 通知+指示，CCCD 初值 `01 00` / `2A02` 只写 / `2A03` 通知+指示，CCCD 初值 `00 00`）与 `046A`（`046C` 读写）。主服务 == 蓝牙控制通道的 RFCOMM 服务 UUID（**测试里按 16 字节比对**，不是比字符串） |
| **UUID 处理** | `uuid16(v)` 在蓝牙基础 UUID 上展开；`short_uuid` 只对基础 UUID 展开出来的值短写成 `2A00`，否则给完整小写字符串（与上游 `NearbyGatt.short` 一致） |
| **应答规则** | 读 `046C` → 文本 `busy`（支持带偏移长读，越界回「偏移无效」）；读其他特征 → 「不允许读」；写已知特征 → 成功并交回完整写入；**分段写**先攒、执行时拼起来算一次写（超限 `PREPARE_QUEUE_FULL` 并清空）；写不认识的特征 → 「不允许写」；CCCD 读回当前值、写只收偏移 0 的 2 字节 |
| **CCCD 状态** | 按客户端分别记，断开即丢；`notifications_enabled` 没写过时用布局初值 |
| **日志描述** | `describe(data)` 只给长度与首字节，并在首字节是 `7F` 时提示"像 nearby 控制帧"——**不输出内容** |

线程安全：`NearbyGattResponder` 的每个方法都加锁（对应上游 `@Synchronized`；平台的 GATT 回调在别的线程上）。

## 2. `BleTransport` 端口形状（平台 BLE 不在本轮范围）

端口只表达**"我们要平台做什么"**；平台收到中心设备的请求后**调用 `NearbyGattResponder`** 拿应答再回给对端：

```cpp
class BleTransport {
  virtual void publish_services(const std::vector<GattService>& services) = 0; // 顺序敏感：串行添加
  virtual void advertise(const Bytes& service_data, std::uint16_t service_uuid16) = 0; // 传统广播，UUID=FDEE
  virtual void stop_advertising() = 0;
};
class NullBleTransport : public BleTransport { /* 记录调用次数，把广播丢在地上 */ };
```

为什么没有"收"的回调：收的那一侧就是 responder 的公开方法（`read_characteristic` / `write_characteristic` / `execute_write` / `read_descriptor` / `write_descriptor` / `connected` / `disconnected`）。这样端口保持最小，平台适配层（BlueZ D-Bus / hci）只需要把回调翻译成这些调用。

## 3. 等 M0 的清单（探测脚本 §9b 是前提）

| 要确认的 | 为什么它决定实现方式 |
|---|---|
| 蓝牙栈是什么（BlueZ 版本？bluetoothd 在不在？D-Bus 有没有 system bus？） | 决定平台适配层走 **BlueZ D-Bus GATT server API**、还是直接 `hci`/raw socket、还是根本做不了 |
| **广播发送地址是公共地址还是随机地址** | 上游明确写了：**协议要求公共地址**。手机拿广播的发送地址 + 车型编号算「车机 ID」查信任表；若是随机地址（系统开了 LE 隐私），手机去寻呼一个不存在的地址，**必然超时**。这不是应用能改的，必须在 M0 就看清 |
| 能否设置传统广播参数（可连接、间隔 ~100 ms、中档功率、空扫描响应） | 平台 API 的粒度决定我们是"一次 D-Bus 调用"还是"要自己管 HCI" |
| W1a（车机热点）路线下 BLE 的角色 | 决定 BLE 只做"发现/回连提示"还是还要承载控制通道 |
| 是否已有别的进程占着蓝牙（CarPlay/电话） | 与经典蓝牙那半边共用同一套探测结论 |

## 4. 未覆盖项（本轮明确不做）

| 未做 | 说明 |
|---|---|
| **平台 BLE 本身** | 没有 BlueZ D-Bus / hci / rfkill 的任何调用；`NullBleTransport` 只是把调用丢掉并计数 |
| 通知发送与 **MTU 切片** | 上游提到"按 MTU − 3 切片、一片发完再发下一片"是平台行为；本端目前不主动发 `2A01`/`2A03` 通知 |
| 在 GATT 上跑控制通道 | 上游车机侧**也只挂服务、只按 responder 规则回应**，不在 GATT 上跑控制通道（实测手机回连直接连经典蓝牙）；本移植与之一致 |
| 广播参数应用 | 间隔/功率/可连接性交给平台；本端只产出载荷并调用端口 |
| `BleAdvertisement.SERVICE_DATA_UUID` 的 128 位形式 | 只保留 16 位常量 `0xFDEE`（空口就是 16 位）；需要完整 UUID 时用 `NearbyGatt::uuid16(0xFDEE)` |

## 5. 如何重跑

```sh
sh tools/build/isolated.sh          # 本切片不需要任何排除；整棵树当前也是绿的
RUNS=10 sh tools/build/repeat-tests.sh
```

（开发期间 `src/dmsdp/audio/` 一度有别人正在写的半成品把整棵树打断；当时用 `EXCLUDE="dmsdp/audio/" TEST_EXCLUDE="test_dmsdp_audio"` 才能单独验证。对方修好后整棵树已恢复，**现在不需要排除任何东西**。）

本切片实测（2026-11-26）：**16976 checks / 0 failures / 433 cases**（本切片 +105 checks / **+19 用例**）、**316 向量 0 失败**、**0 告警**、重复跑 **10/10 完全一致**。基线（我的切片之前）是 16871 checks / 414 cases。
