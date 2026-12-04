# M1 黄金向量 Oracle 报告（JVM 侧）

- 日期：2026-11-26
- 对象：OpenHC **0.3.0**（`versionCode = 300`，`app/build.gradle.kts:48-49`）
- 上游 checkout：`hicar-id7/src/OpenHC`（**只读，未改动**，见 §7）
- 工作区：`hicar-id7/oracle/`（JDK、scratch 副本、生成器、向量、脚本）
- 执行：`oracle-builder`（lead 委派，task-7）

> **历史记录：`oracle/` 不入库。** 本报告记录的是当时的取证过程与结论；`oracle/` 工作区
> （JDK、scratch 副本、生成器、向量、脚本，约 342 MB，其中含打包进来的 Eclipse Temurin JDK 17.0.21.1+2）
> **不随本仓库发布**。需要重建时按 [`publishing.md`](publishing.md) 的说明做。

## 1. 结论速览

| 项 | 结果 |
|---|---|
| JDK 获取方式 | **免安装**：Temurin 17.0.21.1+2 tarball 解到 `oracle/jdk/`；**未使用 apt / 未改系统包管理器** |
| Gradle | 上游自带 wrapper **8.13**（`distributionSha256Sum` 由 wrapper 校验） |
| `:core:common:test` | **BUILD SUCCESSFUL**，69 tests / 0 failed / 0 error / 0 skipped |
| `:core:nearby:test` | **BUILD SUCCESSFUL**，127 tests / 0 failed / 0 error / 0 skipped |
| 其余 core 模块 | `auth` 58、`hisight` 66、`dmsdp` 192、`session` 129 —— 全绿；**六模块合计 641 tests，0 失败** |
| 向量产物 | **12 个 suite、177 条**，落在 `hicar-id7/oracle/vectors/`，另有 `index.json` |
| 与上游常量交叉核对 | **0 处不一致**（每条 `matches_reference: true`） |
| 上游源码改动 | **无**（`git status --porcelain` 为空；`core/` 目录与上游零差异） |
| 未覆盖 | 完整 PAKE/STS 交互、hisight 控制面、dmsdp/session、BLE/GATT、ADB（见 §8，均给出替代方案） |

## 2. 环境与版本

| 组件 | 版本 | 来源 |
|---|---|---|
| JDK | Temurin **17.0.21.1+2**（OpenJDK 17.0.21.1） | `https://api.adoptium.net/v3/binary/latest/17/ga/linux/x64/jdk/hotspot/normal/eclipse` → 解压到 `oracle/jdk/jdk-17.0.21.1+2` |
| Gradle | **8.13** | 上游 `gradle/wrapper/gradle-wrapper.properties`（`services.gradle.org`） |
| Kotlin 编译器插件 | **2.1.20** | 上游 `gradle/libs.versions.toml`（pin，未改） |
| kotlinx-serialization-json | 1.8.1 | 同上（`core:common` 的 `api` 依赖） |
| BouncyCastle | bcprov-jdk18on 1.79 | 同上（`core:auth` 的 X25519/Ed25519） |
| JUnit | 4.13.2 | 同上 |
| animal sniffer | 2.0.1 + `android-api-level-23:6.0_r3` | 同上（core 主代码的 API 23 签名检查，保持不动） |
| 系统包管理器 | **未使用** | 免安装路线成功，未执行任何 apt 安装 |

依赖与 Gradle 发行版下载到 WSL 的 `~/.gradle`，不写入仓库。WSL 侧无需 gcc/cmake/java 系统包。

## 3. 命令与结果

```sh
# 1) 建工作区（scratch 副本 + 目录）
wsl -d Ubuntu-22.04 -- bash hicar-id7/oracle/scripts/00-setup-scratch.sh
# 2) 基线：core:common 与 core:nearby 的现有测试
#    （含资源复制、并顺带跑其余 core 模块与向量生成）
wsl -d Ubuntu-22.04 -- bash hicar-id7/oracle/scripts/02-generate-vectors.sh
```

关键输出：

| 命令 | 结果 |
|---|---|
| `./gradlew :core:common:test :core:nearby:test --console=plain` | `BUILD SUCCESSFUL in 4m 20s`（首次运行，含 Gradle 发行版与依赖下载） |
| `./gradlew :core:auth:test :core:hisight:test :core:dmsdp:test :core:session:test` | `BUILD SUCCESSFUL in 2m 47s` |
| `./gradlew :tools:gen-oracle:genOracle` | `ORACLE: suites=12 cases=177 mismatches=0`，`BUILD SUCCESSFUL in 23s` |

逐模块测试计数（取自 `build/test-results/test/TEST-*.xml`）：

| 模块 | tests | failures | errors | skipped |
|---|---|---|---|---|
| core:common | 69 | 0 | 0 | 0 |
| core:nearby | 127 | 0 | 0 | 0 |
| core:auth | 58 | 0 | 0 | 0 |
| core:hisight | 66 | 0 | 0 | 0 |
| core:dmsdp | 192 | 0 | 0 | 0 |
| core:session | 129 | 0 | 0 | 0 |
| **合计** | **641** | **0** | **0** | **0** |

逐 suite 生成结果（`mismatches` = 与上游测试常量不一致的条数）：

| suite | 条数 | mismatches |
|---|---|---|
| common/ea | 35 | 0 |
| common/crc16 | 5 | 0 |
| common/hex | 5 | 0 |
| common/base64 | 20 | 0 |
| common/byteio | 4 | 0 |
| common/json | 4 | 0 |
| nearby/carinfo | 7 | 0 |
| nearby/tlv | 10 | 0 |
| nearby/frame | 16 | 0 |
| nearby/cipher | 18 | 0 |
| hisight/depacketizer | 33 | 0 |
| auth/crypto | 20 | 0 |
| **合计** | **177** | **0** |

## 4. 交付物清单

全部在 `hicar-id7/oracle/vectors/`（sha256 为前 16 位）：

| 文件 | 条数 | 字节 | sha256(16) |
|---|---|---|---|
| `index.json` | — | 3471 | `79d2fade8be934a4` |
| `common-ea.json` | 35 | 11418 | `ac84b229966557c8` |
| `common-crc16.json` | 5 | 2196 | `d6f32452f43f84c1` |
| `common-hex.json` | 5 | 1709 | `daaaf43410e39632` |
| `common-base64.json` | 20 | 6542 | `a0458349a5f325b4` |
| `common-byteio.json` | 4 | 1641 | `cb50f11257e295a3` |
| `common-json.json` | 4 | 1917 | `a00a826a32003867` |
| `nearby-carinfo.json` | 7 | 3681 | `b2eef3ba0cb59927` |
| `nearby-tlv.json` | 10 | 3525 | `c626b642c53b2ce3` |
| `nearby-frame.json` | 16 | 8409 | `ad8e3260c89e271f` |
| `nearby-cipher.json` | 18 | 8501 | `66e5e314a1fbfd8d` |
| `hisight-depacketizer.json` | 33 | 147040 | `34b7755feb6041c0` |
| `auth-crypto.json` | 20 | 9381 | `4e906a37cde4de53` |
| `reference/auth-accessory-vectors.json` | 上游参考向量（原样留档） | 56826 | — |

顶层 `index.json` 汇总每个 suite 的文件名、条数与 mismatches；`total_cases` = 177。

## 5. 向量格式

**文件级**（每个 suite 一个文件）：

```json
{
  "schema": 1,
  "suite": "common/crc16",
  "openhc_version": "0.3.0 (versionCode 300)",
  "generator": "hicar-id7/oracle tools/gen-oracle：把 core:common/nearby/auth/hisight 的 main 源码一并编译进本模块，直接调用其实现（含 internal API）",
  "source_ref": "core/common/src/main/kotlin/io/github/gcbond/openhc/core/common/codec/Crc16Arc.kt",
  "case_count": 5,
  "mismatches_against_upstream_constants": ["…"],   // 仅在不为空时出现
  "cases": [ … ]
}
```

**条目级**，字段按用途分三种约定：

| 字段 | 含义 |
|---|---|
| `case` | 用例名（同一 suite 内唯一，名字里带参数） |
| `input_hex` | 喂进去的字节（十六进制，小写无分隔）。**少数用例这里放的是场景描述而非字节输入**，见下面第 3 条 |
| `input_value` | 数值型输入（仅 `common/ea` 的编码用例、`auth/crypto` 的 modpow 用例） |
| `expected_hex` | 期望输出字节（字节进、字节出） |
| `expected_value` | 期望的非字节结果：十进制整数、`true`/`false`、或异常类名（如 `MalformedMessageException`） |
| `reference` | 上游测试/文档里的常量，用于交叉核对 |
| `matches_reference` | 本次实现输出是否与 `reference` 一致（**全部为 true**） |
| `note` | 出处与算法说明，含 `文件:行` |

约定说明：
1. **字节进字节出**用 `input_hex` + `expected_hex`（帧、TLV、CarInfo、CFB、AES-GCM、HKDF、X25519、Ed25519、分帧器）。
2. **值/异常**用 `expected_value`：异常只记类名，不记中文消息（消息在实现里会变，类名稳定）。
3. 两个例外：`common/ea` 的编码用例把数值放在 `input_value`（`input_hex` 为空串）；`auth/crypto` 的 `modp-modpow-3072` 用 `input_hex` 存场景文本 `"<base>^<exp> mod P3072"`。**这是本次 schema 的已知不足**，C++ 侧按 suite 解释即可。
4. `hisight/depacketizer` 额外带 `expected_frames` 数组，每帧含 `es`、`es_sha256`、`rtp_timestamp`、`seq_start`、`seq_end`、`pts90k`、`nal_types`；`expected_hex` 是所有帧 ES 的拼接，便于快速比对整体。

示例（`common-crc16.json`）：

```json
{
  "suite": "common/crc16",
  "case": "ascii-123456789",
  "input_hex": "313233343536373839",
  "expected_value": "0xBB3D",
  "reference": "0xBB3D",
  "matches_reference": true,
  "note": "Crc16Arc.compute(\"123456789\")；Crc16Arc.kt:19-26（文档给 0xBB3D）"
}
```

## 6. 一条命令重跑

Windows（PowerShell）里：

```powershell
wsl -d Ubuntu-22.04 -- bash /mnt/c/Users/<本机用户目录>/Documents/deepseek-harness/default-workspace/hicar-id7/oracle/scripts/02-generate-vectors.sh
```

WSL 里等价：`bash /mnt/c/.../hicar-id7/oracle/scripts/02-generate-vectors.sh`

该脚本做的事（全部幂等）：复制 `hisight-vectors.json` 到生成器 resources → 留档 auth 参考向量 → 跑 `:core:common:test`+`:core:nearby:test` → 跑其余四个 core 模块测试 → `./gradlew :tools:gen-oracle:genOracle`。

只重生成、不跑测试：`.../oracle/scripts/05-generate-only.sh`。
输出目录由 `ORACLE_OUT` 控制（默认 `hicar-id7/oracle/vectors`）。

## 7. 上游是否被改 / scratch 的差异（如实记录）

- 上游 `hicar-id7/src/OpenHC`：`git status --porcelain` **无输出**；`diff -rq src/OpenHC/core oracle/scratch/OpenHC/core --exclude=build` **无差异**（core 的源码与测试**一行未动**）。
- scratch 副本 `hicar-id7/oracle/scratch/OpenHC` 与上游只有三处不同：
  1. `settings.gradle.kts`：去掉 `:platform`、`:app`、`:tools:desktop`、`:tools:btprobe`（需要 Android SDK），加上 `:tools:gen-oracle`；其余（pluginManagement / repositories / 六个 core 模块）保持原样。
  2. `build.gradle.kts`（根）：去掉 `com.android.application`、`com.android.library`、`kotlin.android`、`kotlin.compose` 四个 plugin alias 与 `kotlin.android` 配置块（`apply false` 也会拉 AGP）；保留 Java 11 目标、JUnit、animal sniffer 的 API 23 签名检查。
  3. 新增 `tools/gen-oracle/`（本次唯一新增模块）。
- **技术记录（值得留档）**：跨模块访问 `internal` 的常规做法 `-Xfriend-paths` / KGP 的 `friendPaths` 在本工程 **Kotlin 2.1.20（K2）下未生效**——参数确实传给了编译器（已用 `printFriends` 任务打印确认），但编译仍报 `Cannot access ... it is internal`。改用**把 core 四个模块的 `src/main/kotlin` 作为 `tools/gen-oracle` 的额外源码根**（同模块可见性），一次通过。这只改 gen 模块的构建配置，代价是 core 源码在该模块里被重复编译一次（约 13 秒）。

## 8. 未覆盖 / 失败项（含原因、替代方案与可信度）

| # | 项 | 状态 | 原因 | 替代方案 | 可信度 |
|---|---|---|---|---|---|
| 1 | 完整 **PAKE / STS 交互**（`PakeServer`/`StsServer`/`ExchangeServer` 的请求-应答字节流） | 未机器导出 | 需要模拟手机侧：按 PIN+salt 生成合法 `epk`、算出 `kcf`、签 Ed25519；这部分逻辑只存在于 core 的测试 helper 里，搬进生成器等于复制测试代码 | ① 其**底层原语**已在 `auth/crypto` 覆盖（HKDF、HMAC-SHA256、AES-GCM、X25519、Ed25519、MODP 3072、GCM 载荷封装、`padded16`）② 上游参考向量 `reference/auth-accessory-vectors.json`（56,826 B，含 `random`/`pin`/`pair`/`sts`/`wrongPin`/`probes`/`envelope`）**原样留档**，可直接作为交互层对照 | 原语=机器导出（高）；交互=上游参考数据（中：非本次运行导出） |
| 2 | hisight **控制面**（`capabilities`/`control`/`parser`/`requestLines`/`dates`/`remote` 六段） | 未导出 | 本次优先交付 `video` 分帧器（移植风险最高） | `core/hisight/src/test/resources/hisight-vectors.json` 的其余 section 就是参考实现的输入/输出对，扩展生成器即可导出（估 0.5 天） | 上游参考数据（中高） |
| 3 | **dmsdp / session** 层 | 未覆盖 | 需要编排器 + 假层实现（上游测试用 `FakeLayers`）；用例是事件序列而非单次字节转换 | 上游 192+129 个测试本身仍是 oracle；后续可导出"输入字节 → 动作/事件序列"的向量 | — |
| 4 | **BLE 广播 / GATT / 配对二维码** | 未覆盖 | 与已选无线路线（车机自带热点 + 经典蓝牙控制）不直接相关，优先级低 | `core:nearby` 测试内有载荷常量，按需补 | — |
| 5 | **common/adb**（ADB 协议族） | 未覆盖 | 与移植主链路无关 | — | — |
| 6 | video 分帧：只回放了**逐字节切分**一种 split | 部分 | 上游每个用例还有数组切分（含错误时机 `errorAt`）；本次为控制体积只取第一种 | 生成器可扩展为每 split 一条 | — |
| 7 | 生成器初版有 **3 处我写错的期望值**（已修正并重跑为 0 不一致） | 已解决 | ① connectId 帧 CRC 参考值应为 **0xAC4A**（帧尾 `4a ac` 小端），我原写 0xAAC4；② 24 字节材料下 SEED_A 的明文是 **pattern(40,13,0x55)**，我原写 pattern(100)；③ hisight `loss-between-frames` 属于上游 `GAP_CASES`，上游刻不对照 | 生成器的 `matches_reference` 交叉核对正是为了暴露这类错误 | 高（0 mismatches 即为证据） |

## 9. 给 C++ 移植的接入建议

- 回放顺序即依赖顺序：`common/*` → `nearby/*` → `hisight/depacketizer` → `auth/crypto`。
- 每条的判定方式：
  - 有 `expected_hex`：C++ 输出与它逐字节比对。
  - 有 `expected_value` 且是「异常类名」：C++ 对应路径必须返回错误（不要比对错误文本）。
  - 有 `expected_value` 且是数值/布尔：按整数或布尔比对；`common/ea` 的编码用例读 `input_value`。
- `hisight-depacketizer.json` 的条目可直接驱动 C++ 分帧器断言：`es`（Annex-B 帧字节）、`es_sha256`、`rtp_timestamp`、`seq_start`/`seq_end`、`pts90k`、`nal_types`。断档用例（`loss`、`duplicate`、`wrap-65536`、`loss-between-frames`）的期望值来自 **OpenHC 实现本身**，与上游参考实现刻意不同，移植时按 OpenHC 行为对齐。
- 177 条里带 `reference` 的全部 `matches_reference: true`，可以直接当作"Kotlin 实现 = 上游常量"的等价证据用于回归。

## 10. 脚本清单（`hicar-id7/oracle/scripts/`）

| 脚本 | 作用 |
|---|---|
| `00-setup-scratch.sh` | 建 scratch 副本与目录（`tar` 排除 `.git`/`build`/`.gradle`） |
| `01-baseline-tests.sh` | 打印 JDK/Gradle 版本 + 跑 `:core:common:test :core:nearby:test` |
| `02-generate-vectors.sh` | **一条命令重跑**：资源复制 + 全部 core 测试 + 生成向量 |
| `03-debug-friend.sh` | 排查 friend-paths 是否生效（本次调试用） |
| `04-print-friends.sh` | 打印 `compileKotlin` 的 `friendPaths` / `freeCompilerArgs` |
| `05-generate-only.sh` | 只生成向量（跳过测试） |
| `06-facts.sh` | 收集 JDK/Gradle/测试计数/向量哈希/上游 git 状态等事实 |
