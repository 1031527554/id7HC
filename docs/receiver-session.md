# ReceiverSession 编排器（有线路径）

- 派生自 OpenHC (GPL-3.0-only) `core/session/{ReceiverSession.kt(960), Layers.kt(204), ReceiverConfig.kt(225), ControlLink.kt}`
- 日期：2026-11-26 ｜ 对应里程碑：M2 的最后一块拼图（把三层接成一条真实会话）
- 实测：**11363 checks / 0 failures / 319 cases**（本切片 +124 checks / **+41 用例**），向量 **316 / 0**，0 告警，`repeat-tests.sh` **10/10**，服务 556 KB、**MAX_GLIBC=2.17 ≤ 2.27**

## 1. 分层关系

```
                    session::SessionLogic（冻结契约：7 动作 + 14 事件 + 10 结束原因）
                                    ▲
                                    │ 实现
                        ┌───────────┴────────────┐
                        │   ReceiverSession      │  只做编排，不做 I/O；所有方法在同一线程串行
                        │   （本文件）            │
                        └───────────┬────────────┘
                                    │ 借用（Layers 工厂持有，必须活得比会话久）
              ┌─────────────┬───────┴───────┬──────────────┐
              │             │               │              │
        NearbyLayer     AuthLayer      DmsdpLayer     HiSightLayer
        （nearby）      （auth）        （dmsdp）      （hisight）
              │             │               │              │
     NearbyAdapter    HiCarAuthSession  DmsdpSession   UnavailableHiSightLayer
     + NearbySession                                    （**已移植** ✓：session/nearby_session.*）
                                    │
                    同一进程里由 io::SocketRunner 执行动作、回调事件
```

**交接顺序**（谁连谁、什么时候开监听、什么时候回端口）：

1. 控制端口开监听 → `ControlListening`（之后才能发 carInfo）；
2. 手机连上控制通道 → nearby 发 connectId、握手；
3. 请求业务 19 → 在本机地址开认证监听，**开好之后**才把端口回给手机；手机连上后交给 auth；
4. 请求业务 20：认证握手之前**拒绝**、认证进行中**先留着**、认证成功后开监听回端口（重复请求回同一个端口）；
5. 手机连上业务 20 → 用会话密钥建 dmsdp；首轮协商要求另开控制监听，开好后把端口写回业务 20；
6. 手机连上控制监听 → 明文 OPTIONS → 手机选加密与保活（UDP 时车机去连手机给的端口）；
7. 手机通告投屏端口 → 用同一个会话密钥建 hisight，车机去连；SETUP 后先连视频、再连回控，两条都连上才 PLAY。

**结束**（任何原因）：先让投屏层收尾（释放输入、发 TEARDOWN）→ 结束设备会话 → 由上到下关闭全部资源
（投屏控制/视频/回控 → UDP 保活、设备控制连接与监听、业务 20 连接与监听 → 认证连接与监听 → 控制通道与监听）→ 输出 `Ended`。

## 2. 与上游的差异（8 条）

| # | 差异 | 原因 / 影响 |
|---|---|---|
| 1 | `HiSightEndReason` 枚举 → 字符串（`PEER_TEARDOWN`、`VIDEO_CLOSED`…） | hisight **已移植** ✓（`src/hisight/`），`Ended` 文案与上游一致 |
| 2 | `Layers::nearby/auth/dmsdp/hisight` 返回**裸指针** | 上游靠 GC，C++ 里层由 `Layers` 实现持有（`ProductionLayers` 用 vector 存住）；编排器只借用 |
| 3 | `HiSightLayer` 没有 `sendInput`，`DmsdpLayer` 没有音频/麦克风钩子 | 本轮范围（输入与音频是 M4/M0 之后的事）；相关上游用例未镜像 |
| 4 | 会话层的 `AuthMode`/`KeepAliveMode` 与 auth/dmsdp 各自的枚举**不同名**，需要显式转换 | 两层各自定义枚举，编排器是唯一知道两边的地方 |
| 5 | 存在两个 `RandomSource`（`auth::RandomSource` 与 `common::RandomSource`）→ 加 `RandomBridge` 转发 | dmsdp 层用的是 `common::`（`common/aes_ctr.h`），auth 用的是 `auth/`（`auth/random.h`）；注入的序列两边共用 |
| 6 | 认证成功后的密钥：编排器清零**自己那份**；认证器返回的那份是 `const Bytes`，不能原地清零 | 上游会把认证器的数组清零；C++ 里它随返回的临时 `vector` 一起销毁，编排器用 `session_key_cleared()` 可断言 |
| 7 | `DmsdpLayer::next_tick_at_millis()` 按值返回 | `DmsdpSession` 本身按值返回，返回引用会悬垂（编译期 `-Wreturn-stack-address` 抓到了） |
| 8 | `SessionLayer` 的名字按 Kotlin 枚举名**大写**（`DMSDP`、`HISIGHT`…） | 上游 `EndReason`/诊断文案用的是枚举名；改了 `session_types.cpp` 的 `layer_name`，并同步更新 `test_session_types.cpp` 与 `docs/service-smoke.md` 的示例输出 |

## 3. 镜像的上游用例（41 个）

- **完整顺序**：`wiredFlowFollowsPrototypeOrder`（逐条比对 24 步的动作/事件文案 **+ 各层被调用的完整顺序**）、`localStopTearsDownTopLayerFirst`、`controlListenerBoundToLocalIpHasNoFilter`、`localFilterCanBeTurnedOff`、`startTwiceIsRejected`
- **建 socket 请求**：`repeatedAuthRequestsGetTheSamePort`、`dmsdpRequestBeforeAuthHandshakeIsRejected`、`dmsdpRequestsDuringAuthAreAnsweredAfterSuccess`、`unknownBusinessIsRejected`
- **认证**：`authFailureEndsAndClosesEverything`、`authConnectionClosedBeforeSuccessIsAuthFailure`、`authConnectionClosedAfterSuccessIsNormal`、`displayServicePauseIsReportedAndTheSessionGoesOn`、`sessionKeyIsHandedToDmsdpAndHiSightThenWiped`
- **连接被手机关闭**：控制通道（认证前/认证后/设备会话已开始）、业务 20（协商前/协商后）、设备控制（未投屏/投屏中）、协商收尾时的不完整帧 → 协议错误
- **投屏**：控制连接在推流中被关仍继续收视频、PLAY 之前被关即结束、`peerTeardownEndsWholeSession`、没有回控端口时不连回控、重复通告同一/不同投屏端口、视频连接出错、回控入站数据是协议错误、回控被关、视频回调抛异常、投屏层已结束时不再 `shutdown`
- **保活与定时**：UDP 保活数据报与超时、坏数据报即协议错误、`nextTickAtMillis` 取两层最早、控制通道握手超时、控制监听出错、层抛异常 → 内部错误、未知/已关闭连接的数据被忽略、文件分享请求被忽略（已禁用）
- **本切片新增**：`session_unavailable_hisight_reports_ended_honestly`（**兜底层**被要求投屏时**诚实结束**，不假装成功 ✓ —— 生产路径用真的 `HiSightReceiver` ✓）

## 4. 本轮明确没做（都要等后续切片/实机）

| 没做 | 原因 / 影响 |
|---|---|
| `WirelessReceiverSession` / `WirelessLayers` / `WirelessOutput` / `WirelessRunnerBridge`（约 1400 行 + 测试） | 无线只是在有线前面加"蓝牙握手 + WiFi 建链"阶段，之后的设备会话与投屏完全相同；而 WiFi 阶段的具体做法要等 M0 实测（车机热点、频段、数据业务）。先把有线做扎实 |
| hisight 真实现（RTSP 协商、视频拆包、回控编码） | **已完成** ✓（`src/hisight/`：`rtsp.cpp` / `video_depacketizer.cpp` / `uibc_encoder.cpp` / `capabilities.cpp` / `hisight_receiver.cpp` ✓）；`UnavailableHiSightLayer` 退化为**测试替身/兜底** ✓ |
| 音频 / 麦克风 / 文件分享 | 设计文档标为实验性；音频注入链路等 M0 音频实测 |
| `sendInput` / `sendMicAudio` / `sendAudioFocus` | 依赖 hisight 回控与 dmsdp 音频钩子 |
| 服务侧默认跑这个编排器 | `src/service/` 的 `--serve` 模式（把编排器接到 `SocketRunner` 上）建议下一轮随 hisight 一起做；现在服务仍用 `--selfcheck`/`--smoke-*` |
| 真机端到端 | 等 M0 探测与 `openhc-identity.json` |

## 5. 怎么重跑

```sh
# Windows 侧（一条命令：构建全部 + 跑单元测试 + 回放向量）
wsl -d Ubuntu-22.04 -- bash -lc 'EXCLUDE="" TEST_EXCLUDE="" sh /mnt/c/Users/<本机用户目录>/Documents/deepseek-harness/default-workspace/hicar-id7/tools/build/isolated.sh'

# 查并发/时序类偶发失败（10 遍）
wsl -d Ubuntu-22.04 -- bash -lc 'RUNS=10 sh /mnt/c/Users/<本机用户目录>/Documents/deepseek-harness/default-workspace/hicar-id7/tools/build/repeat-tests.sh'

# 服务二进制 + 目标兼容性（MAX_GLIBC ≤ 2.27）
wsl -d Ubuntu-22.04 -- bash -lc 'ZIG_ROOT=$HOME/.cache/hicar7-zig-lead sh /mnt/c/.../native/hicar7-recv/build-service-zig.sh'
```
