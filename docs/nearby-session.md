# nearby 会话状态机（M2 的连接入口）

- 日期：2026-11-26
- 上游：OpenHC `core/nearby`（`NearbySession.kt` 518 行 + `NearbyAction.kt`、`ChannelManagement.kt`、`SocketMessages.kt`、`DataChannel.kt`、`NearbyLink.kt`）
- 本切片交付：**控制通道状态机**（有线 USB / 经典蓝牙 / WiFi 三种承载）+ 通道管理、建 socket 消息、数据通道协商、WiFi 组网层消息

## 1. 两层关系（重要）

```
手机 ──(USB 网卡 / RFCOMM / WiFi TCP)──▶ 控制通道字节
                                              │ feed(bytes)
                                              ▼
                                     NearbySession（本切片）
                                       产出 NearbyAction：
                                       · SendAction（要写回控制通道的一帧）
                                       · 事件（握手完成、建 socket 请求、数据通道协商…）
                                              │
                                              ▼
                         ReceiverSession（本仓库 src/session/**，**已实现** ✓：receiver_session.* / layers.* / receiver_config.*）
                          把 nearby 的动作/事件翻译成
                          session::SessionAction（Write 到 CONTROL 通道）
                          与 session::SessionEvent（日志/界面）
                                              │
                                              ▼
                        SocketRunner（src/io/**，已实现并环回验证）
```

- **nearby 不碰 socket**：它只吃字节、只吐"要发的帧"，与上游一致（`core/nearby/README.md:3`）。
- **认证与设备会话不在控制通道上**：握手后手机请求新开一条 TCP/RFCOMM，nearby 只负责把端口/通道号回过去；那条连接上的裸字节直接交给上层的 `core:auth` / `core:dmsdp`（上游 README「与认证、设备会话的边界」）。
- **三种承载的差别**只有四处：通道号（6/2/3）、车机在握手中的角色（USB/蓝牙是应答方，WiFi 先当一次发起方）、是否报 TLV7（有线才报）、建 socket 请求的接受范围（蓝牙还接受协议 0 的 RFCOMM 子通道请求）。

## 2. 移植清单

| 上游 | 本仓库 |
|---|---|
| `NearbyLink.kt` | `src/nearby/link.h` |
| `ChannelManagement.kt` | `src/nearby/channel_management.{h,cpp}` |
| `SocketMessages.kt` | `src/nearby/socket_messages.{h,cpp}` |
| `DataChannel.kt`（`WifiCapability`、`DataChannelRefusal`、`DataChannelMessages`） | `src/nearby/data_channel.{h,cpp}` |
| `NearbyAction.kt` | `src/nearby/nearby_action.h`（+ `nearby_session.cpp` 里的 `to_string`） |
| `NearbySession.kt` | `src/nearby/nearby_session.{h,cpp}` |
| 已移植的编解码件（TLV/帧/帧加密/拆帧/连接串/信道） | `src/nearby/{tlv,frame,frame_cipher,frame_decoder,wifi,car_info}.{h,cpp}`（本切片只复用，未改） |

## 3. 一致性：四个上游测试文件**全部镜像**

`tests/test_nearby_session.cpp` 按上游期望值逐条镜像，共 **44 个用例**：

| 上游测试文件 | 用例数 | 覆盖 |
|---|---|---|
| `MessagesTest.kt` | 6 | 通道管理条目编解码与拒绝路径、connectId 范围、建 socket 请求/应答与边界、原始标签回显 |
| `NearbySessionTest.kt` | 18 | 有线完整握手（含 TLV7 与不报 TLV7 两条分支）、逐字节喂入、明文会话、拒绝响应、握手前/无 TCP 自动拒绝、地址取不到的回退、跨帧握手、握手超时、垃圾数据丢弃、坏帧只丢一帧、未知命令与外层类型、uuid 暴露、误用拒绝、**日志不含标识** |
| `WirelessMessagesTest.kt` | 9 | 能力串解析（含 >4 字节与不认识的 tag）、信道位图读写与边界、协商请求/应答/结果、MAC 归一化、带 uuid 的 RFCOMM 应答、默认子通道 UUID |
| `WirelessSessionTest.kt` | 11 | 蓝牙握手不报 TLV7、RFCOMM 子通道应答（含通道 0 当 2）、坏子通道请求自动拒绝、消息层探活、数据通道协商全流程、丢弃帧的原因文本、WiFi 组网层消息、无线专用调用守卫、WiFi 通道当发起方、双向握手 + 断开、主动断开 |

实测（`tools/build/isolated.sh`）：**6052 checks / 0 失败 / 182 cases**（含其它切片）；向量 **316 / 0 失败**；编译 **0 告警**；`MAX_GLIBC=GLIBC_2.16 ≤ 2.27`。

## 4. 与上游的差异（如实记录）

| # | 差异 | 原因 |
|---|---|---|
| 1 | 动作/事件用 `std::variant`，`kind_of()` 用小写 C++ 类型名（`Send`/`HandshakeCompleted`…） | C++ 没有 sealed class；测试里用 `kind_of()` 复现上游 `it::class.simpleName` |
| 2 | 上游 `check()`（IllegalStateException）→ `StateError`；`require()`（IllegalArgumentException）→ `RangeError` | 与 `src/common/error.h` 的四类错误分层一致 |
| 3 | `next_tick_at_millis()` **返回 const 引用** | 按值返回时，`if (f()) *f()` 会在同一表达式里悬垂解引用（本轮踩到过，见 §6） |
| 4 | 随机源是注入的 `auth::RandomSource`，测试用带 `remaining()` 的固定序列 | 上游用 `SecureRandom` 子类；注入便于确定性回放 |
| 5 | `rfcomm_service_uuid()` 返回 16 字节而不是 UUID 值类型 | 线上就是 16 字节；避免为一处引入 UUID 类型 |
| 6 | `WifiCapability::other_fields` 用 `std::vector<pair>` 保序 | 上游是 LinkedHashMap（保序）；`std::map` 会按 key 排序，诊断输出会变 |
| 7 | `handle_unknown_layer` 的"拆不开就整段交出"与上游一致；`parse_all` 为空时同样整段交出 | — |
| 8 | `request_auth_channel`（车机主动回连的认证子通道请求）已实现，但**没有端到端向量** | 上游测试也没覆盖它；仅靠守卫检查与 `on_socket_response` 的逻辑镜像 |

## 5. 未覆盖 / 未做

| 项 | 说明 |
|---|---|
| BLE 广播与 GATT（`BleAdvertisement`、`NearbyGatt`、`NearbyGattResponder`） | 上游用于"没配对的手机发现车机 / 配对过的手机回连"；**已移植** ✓（`src/nearby/ble_advertisement.*`、`gatt.*`）。**注意**：上游 README 说车机现在不在 GATT 上跑控制通道 |
| `PairingQrCode`（无线扫码深链接） | **已移植** ✓（`src/nearby/pairing_qr_code.*` + `pairing_code.*`；应用侧扫码与二维码位图检查也已就位 ✓） |
| `IdentityAssets.parse`（真实身份资产） | 仍是切片 4 的遗留；本切片的 deviceId/carInfo 用 TestSupport 的合成身份，**真实 `openhc-identity.json` 不在仓库里** |
| 认证/设备会话 | 按设计不属 nearby：上层拿裸字节走 `core:auth`/`core:dmsdp`（未实现） |
| 车机主动回连的端到端流程 | 见 §4 第 8 条 |

## 6. 开发中踩到的坑（值得上游工具链修）

**`ByteReader`/`Bytes` 不持有缓冲区**这个陷阱，本轮又踩了两次：
1. `ByteReader r(from_hex("7f83"))` —— 临时 `Bytes` 在语句结束就析构，reader 悬垂，读出垃圾值（表现为"信道位图读写全错、且该抛异常的地方没抛"）。
2. `if (s.next_tick_at_millis()) *s.next_tick_at_millis()` —— 访问器按值返回，临时 `optional` 在同表达式内析构。

**建议**（属 `src/common`，不在本切片写范围，交给 lead 决定）：
- 给 `ByteReader` 加 `ByteReader(Bytes&&) = delete;`（或提供一个持有所有权的重载）——本次两处、此前 `main.cpp` 一处，都是同一模式，**编译期拦住比文档提醒可靠**；
- 定长结果比较统一走 `to_hex(..., true)`（`Bytes` 的 `==` 先比长度，384 字节永远不会等于 1 字节）。

## 7. 怎么重跑

```sh
# 全部单元测试 + 向量回放（独立 zig 缓存，避免与并行构建互相删中间产物）
wsl -d Ubuntu-22.04 -- bash -lc 'EXCLUDE="" TEST_EXCLUDE="" \
  sh /mnt/c/Users/<本机用户目录>/Documents/deepseek-harness/default-workspace/hicar-id7/tools/build/isolated.sh'

# 只看 nearby：在脚本里加 EXCLUDE="io/" 或在二进制上过滤输出
```

## 8. 下一步

1. **`ReceiverSession`**（`src/session/`）：把本切片的事件翻译成 `session::SessionAction/Event`，串起控制通道监听 → 手机连上 → 握手 → 建 socket 请求 → 上层 auth/dmsdp。
2. `NearbyGatt`/`BleAdvertisement`/`PairingQrCode`（无线回连与扫码）。
3. 用真实 `openhc-identity.json` 跑一次真实手机的控制握手（需 M0/M2 实机）。
