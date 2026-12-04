# 认证会话与 PAKE（core/auth 移植）

- 日期：2026-11-26
- 对应里程碑：M2 的"能跟真手机握手"关键路径
- 上游：`src/OpenHC/core/auth/`（含 OpenHarmony `security_device_auth` 的 Apache-2.0 移植部分）
- 交叉核对向量：`oracle/vectors/reference/auth-accessory-vectors.json`（56 KB，由认证库车机角色在注入确定性随机数后产出）

## 1. 移植了什么

| 上游 Kotlin | 本仓库 C++ | 说明 |
|---|---|---|
| `hichain/JsonValues.kt` | `src/auth/json_values.{h,cpp}` | 字段名不区分大小写、数值截断/饱和、十六进制字段、紧凑 JSON（对齐 `json.dumps(ensure_ascii=False, separators=(",",":"))`） |
| `hichain/HiChainMessages.kt`、`HcError.kt` | `src/auth/hichain_messages.{h,cpp}` | 消息类型号、字段上限、版本解析（含负数/溢出语义）、请求解析与应答拼装（大写十六进制、空白与原库一致） |
| `hichain/KeyAgreement.kt` | `src/auth/key_agreement.{h,cpp}` | PAKE（3072 位 SPEKE）服务端、长期身份交换（Ed25519 + AES-GCM）、STS（X25519）服务端 |
| `TrustStore.kt`、`TrustStoreCodec.kt` | `src/auth/trust_store.{h,cpp}` | `ServiceId`（SHA-256(packageName‖serviceType)）、本机身份、信任对端、内存实现、`OHTS` 版本化编解码 |
| `KotlinAccessoryAuthenticator.kt` | `src/auth/accessory_authenticator.{h,cpp}` | 车机角色状态机：收包 → 消息分发 → 状态/操作码检查 → 子对象互斥 → 处理 → 结果码 |
| `AccessoryAuthenticator.kt`、`HiCarAuthSession.kt`、`AuthJsonFramer.kt` | `src/auth/hicar_auth_session.{h,cpp}` | 认证器接口/动作/失败原因、外层 `oper_type` 会话（分帧 + 握手 + `oper_type=3` 封装）、连接码 |

## 2. 怎么验证的（一条命令可重跑）

```sh
EXCLUDE="" TEST_EXCLUDE="" sh tools/build/isolated.sh      # 全部单元测试 + 向量回放
```

实测（2026-11-26）：

| 项 | 结果 |
|---|---|
| 全部单元测试 | **6273 checks，0 failures，203 cases** |
| 机器向量 | **316 条，0 failures**（未回归） |
| 认证切片自身 | 13 个用例，含 **38 个探针全部通过** |
| 编译告警 | **0**（`-Wall -Wextra -Wpedantic`） |
| 目标兼容 | 测试二进制与 **服务二进制** 均 `MAX_GLIBC=GLIBC_2.17 ≤ 2.27`；服务 392 KB、`--selftest` ok |
| 上游 | `src/OpenHC` `git status` 0 改动（本切片全程只读） |

**逐字节对照的三组场景**（车机侧发出的每条消息、每个结果码、会话密钥都必须与参考实现相同）：

| 场景 | 车机输出 | 结果码 | 会话密钥 |
|---|---|---|---|
| `pair`（首次 PIN 配对：PAKE + 身份交换） | 3 条，**逐字节一致** | 2,3,0 | `4aaa3341…` 一致 |
| `sts`（重启后免码回连，信任库经编解码往返） | 2 条，**逐字节一致** | 2,0 | `1670f56a…` 一致 |
| `wrongPin`（连接码不符） | 3 条，**逐字节一致** | 2,1（`VERIFY_PROOF_FAILED`=17） | 失败且**不改动存储** |

另外：配对用例还核对了**随机数取用顺序与总量**（长期身份 32 + salt 16 + 挑战 16 + 私有指数 32 + nonce 12 = 108 字节），以及配对成功后信任库里恰好一条本机身份 + 一条对端记录（对端 `userType=1`、`pairType=0`）。

**外层会话**（`HiCarAuthSession`）单独核对了 `envelope.handshakeWithPin`（含 `pin_code`，与配置一致）与 `envelope.wrapped.pair` 三条外层应答，同样逐字节一致；分帧还覆盖了"半条消息留到下次"、"不是 `{` 开头即抛且会话结束"、"连接方式不符 → `UnsupportedConnection`"、"无信任记录 → `NotTrusted`"。

**38 个探针**覆盖了错误路径与字段规则，全部通过，例如：缺少 payload（错误码 9）、未知消息码、`operationCode` 非法、版本不兼容、`epk` 非法、篡改的交换/确认消息、PAKE 无连接码、STS 无信任、乱序消息、短 `kcf`、`message` 非整数（抛 `MalformedMessage`）、对端 `0x8080` 通知（不回包、按 `Peer(code)` 结束）、以及**字段大小写规则**（`message` 大小写不敏感取首个匹配、`payload` 在库消息里大小写不敏感、而 `0x8080` 分支的 `payload`/`errorCode` 区分大小写）。

## 3. 性能实测（3072 位 MODP）

`Modp::mod_pow` 目前是**逐位长除法取模**（正确性优先，见 porting-notes §4）：

| 指数长度 | 单次耗时 |
|---|---|
| 32 字节（配对场景实际使用） | **60 ms** |
| 384 字节（满长） | **734 ms** |

配对一次 3 次 modPow ≈ **180 ms**；STS 用 X25519，可忽略。→ 握手时延在 M2 可接受；若日后要更快再换 Barrett/Montgomery，**不要改语义**。

## 4. 与上游的差异（如实记录）

| # | 差异 | 原因 / 影响 |
|---|---|---|
| 1 | sealed class → `std::variant`；`null` → `std::optional` | 语言差异，语义不变 |
| 2 | 连接码随机：上游 `SecureRandom.nextInt(1_000_000)`；本实现从注入随机源取 4 字节再取模 | 分布不同，但连接码不参与任何向量比对；`PinCodes::is_valid` 与非数字/长度校验一致 |
| 3 | `PakeServer`/`StsServer` 以 `std::unique_ptr` 持有；`identity_` 由调用方持有（`StsServer` 持引用） | 与上游生命周期一致，避免悬垂 |
| 4 | 解密辅助函数叫 `decrypt_payload_strict`（内部） | `aes_gcm.h` 已有同名 `decrypt_payload` 且允许空明文，语义略宽；上游要求明文非空，故另起一个名字 |
| 5 | 探针里的"input 错误"以抛 `common::MalformedMessage` 表现（上游同样抛 `MalformedMessageException`） | 一致 |

## 5. 没做 / 边界

- **没有真手机流量**：全部验证来自参考向量（由原库车机角色产出），实机握手仍待 M0 之后的真机联调。
- **`IdentityAssets.parse`**（`openhc-identity.json` 的 JSON/Base64 结构）仍缺（属切片 4）；本切片的身份由调用方以 `AuthServiceIdentity` + selfAuthId 传入。
- **上游 `CryptoTest`/`RoundTripTest`/`WirelessHandshakeTest`** 的期望值大部分已被"逐字节对照"覆盖（更强）；`CryptoTest` 的原语部分由上一片的 NIST/RFC 向量覆盖（AES-GCM/HKDF/曲线/MODP）。
- **`AccessoryAuthConfig.pin` 的 toString 脱敏**：本实现没有 `toString`，日志里不要打印 config。
- 未做侧信道/恒定时间审计（曲线实现同此，见 [`auth-curves.md`](auth-curves.md)）。

## 6. 给下一步的接口

`ReceiverSession`（`src/session/`）接线时要做的：
1. 手机在控制通道上请求业务 19（`hicarAuth`）→ 车机开监听并回端口 → 手机连入；
2. 这条连接上的字节喂给 `HiCarAuthSession::feed()`，把返回的 `HiCarAuthSend` 原样写回；
3. `HiCarAuthSucceeded.session_key`（16 字节）交给设备会话（dmsdp）用，用完清零；
4. `HiCarAuthFailed` 按失败结束连接；`HiCarAuthHandshakeAnswered.pin_code` 显示到屏幕上（**不要写日志**）。

## 7. 信任库落盘（`src/auth/trust_store_file.*`）

免码回连靠它：不落盘的话**每次服务重启都要用户重新配对手机**。存储接口与编解码沿用已有实现（`TrustStore` / `TrustStoreSnapshot` / `TrustStoreCodec`，见 [`trust_store.h`](../native/hicar7-recv/src/auth/trust_store.h) 顶部注释里的文件格式），这一层只负责"文件"。

```cpp
auth::FileTrustStore store(auth::FileTrustStore::Options{
    "/var/opt/hicar7-recv/trust.bin", /*fsync=*/true, /*sync_directory=*/true});
store.commit_pairing(local_identity, peer);   // 变更即原子落盘；失败抛异常且旧文件不动
```

### 7.1 三条语义（都有用例锁住）

| 语义 | 行为 | 为什么 |
|---|---|---|
| 文件不存在 | **空库**（首次运行，不是错误） | 首次安装时不该报错 |
| 文件损坏 / 版本不认识 | **抛 `MalformedMessage`**，且**文件原样保留** | 静默当成空库会悄悄让用户重新配对——最难排查的一类问题 |
| 变更后写盘 | 同目录临时文件 → `fsync` → `rename`（原子替换） | 掉电/磁盘满时**旧文件必须仍然可用**，不能出现半个文件 |
| 写盘失败 | 抛异常，**内存里的改动也回滚** | 避免"内存记得、磁盘没有"的信任关系骗过后续逻辑 |
| 文件权限 | `0600` | 里面有本机 Ed25519 私钥种子 |

`fsync` 的取舍：默认文件与目录都同步（`sync_directory`），因为"用户刚配对成功就熄火"是真实场景；文件系统不支持目录 `fsync` 时忽略（尽力而为）。**单写者**假设：本服务一个进程写这个文件（临时文件名带 pid，多进程并发不在设计范围内）。

### 7.2 怎么重跑

```sh
EXCLUDE="" TEST_EXCLUDE="" sh tools/build/isolated.sh
```
10 个用例：空路径、重启后往返（模拟免码回连）、损坏文件报错**且不清空**、版本不认识报错**且不清空**、多次变更只保留最新、**写盘失败旧文件一字未动**（把临时文件位置放成目录来构造 `EISDIR`）、权限 0600、与 `InMemoryTrustStore` 的快照编码**逐字节一致**（防止"落盘"与"内存"两个世界分叉）、删除并落盘、空路径拒绝。

实测：**16588 checks / 0 failures / 363 cases**（本切片 +40 checks / +10 用例），10 遍重复跑全绿，0 告警，`MAX_GLIBC=GLIBC_2.25 ≤ 2.27`。

### 7.3 过程中被编译器抓到的一个真问题

`FileTrustStore::snapshot()` 一开始写成返回 `const TrustStoreSnapshot&`，而 `InMemoryTrustStore::snapshot()` **按值返回** → 返回了指向临时对象的引用（`-Wreturn-stack-address`）。后果是三个用例同时失败，且现场很像"编解码不一致"。**接口按值返回时，包装层也必须按值返回**——这类悬垂在我们这个项目里已经出现过多次（`next_tick_at_millis`、`Capabilities`、`*临时 optional`）。
