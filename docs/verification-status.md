# 验证状态一览（hicar-id7）

> 这份文件回答一个问题：**哪一部分被验证过、用什么方式验证的、哪一部分还没有**。
> 凡是"没验过"的，这里都写明为什么现在验不了、以及怎么才能验。**不把没验过的写成"应该没问题"。**
>
> 更新方式：每次改动后重跑下面列出的命令；数字与产物哈希以 `catalog.json` 为准。

## 0. 一句话状态

离车侧**协议/通路/打包/验证四层都已完备**，并有三条"**让真正的消费者跑一遍**"的验证链；三处需要车机实测结论的部分（B 帧/场编码等 H.264 特例、无线起网的真实网卡取值、音频三通道实写）**代码已落、用例已守，只等上车实测** ✓（2026-12-10 更正：本条以前写"三处适配器…代码未落" ✗ —— 那早已过期）。

## 1. 怎么复验（全部命令）

| 检查 | 命令 | 期望 |
|---|---|---|
| C++ 单元测试 + 向量 | `wsl -d Ubuntu-22.04 -- bash -lc 'EXCLUDE="" TEST_EXCLUDE="" sh /mnt/c/.../tools/build/isolated.sh'` | `25106 checks, 0 failures, 686 cases`；`316` 向量；0 告警；`MAX_GLIBC=2.25` |
| 装机干跑（上游装机程序） | `node tools/build/install-dryrun.js`（Linux/WSL） | 全绿（2026-12-10 起还含"**单元引用的每条 `/var/opt/…` 路径都在落位树里**"） |
| 应用构建（上游 OAP 链接器） | `node tools/build/app-link-dryrun.js` | `13 of 13 checks ok` |
| 应用清单（与上游实例对照） | `node tools/app/check-app-manifest.js` | `29 checks, 0 failures`（12-10：21→29，加了 `permissions.json` 与四处版本一致） |
| 服务端到端（TCP 基线） | `powershell -File tools/build/regression-serve.ps1` | 与 `tools/build/serve-baseline.json` **完全一致** |
| 真实传输（unix socket） | `node tools/app/regression-unix.js` | `8 of 8 checks ok` |
| 常驻/会话（`--relisten`） | `node tools/app/regression-relisten.js` | `30 of 30 checks ok` |
| 服务冒烟 + 损坏信任库 | `powershell -File tools/build/smoke-serve.ps1` | `11 checks`；损坏信任库=启动失败且不清空 |
| 长跑（两种） | `powershell -File tools/build/soak-serve.ps1 -Seconds 20 [-Waiting]` | 100% 回包；RSS 增长 < 8 MiB；`-Waiting` 另要求 0 个 `ended` |
| App 单元测试 | `node tools/app/run-tests.js` | `457 checks, 0 failures` |
| RHMI | `cd apps/hicar7_app && node tools/test_rhmi.js` | `219 checks`（37 locale） |
| Node 8 兼容闸门 | `node tools/app/check-node8.js` | `0 violations` |
| 发布一致性 | `node tools/pack/validate-catalog.js` | `catalog 与产物一致：OK` |
| 身份文件形状 | `node tools/app/check-identity.js <openhc-identity.json>` | `12 of 12 checks ok`（**不打印密钥**） |
| 服务读真身份 | 用真身份跑 `--serve`（见 runbook §2.2） | 能 `serving on` 即通过 |

**判据是退出码，不是日志里某一行**（见 §5 的一条教训）。

## 2. 已验证（有证据）

| 范围 | 证据 |
|---|---|
| 协议核心（nearby/auth/EA/AES/SHA256/信任库/dmsdp/M2 控制面） | 镜像上游用例 + **316 条 oracle 向量**；**全量 25106 checks / 686 用例 / 0 诊断**（本表按切片列出，全量见 `docs/handoff.md` §0 基线） |
| 有线编排器与无线编排器 | 有线 24 步关键流 + 15 条异常路径；无线 51 例（tail 复用有线，靠 3 处纯增量改动） |
| BLE 载荷与 GATT 应答 | 19 例（载荷逐字节、服务布局、读/写/分段写/CCCD 隔离） |
| 音频拆帧与焦点消息 | 44 例（8 候选分帧、两层解密、路号分路、焦点消息边界） |
| M3 视频通路（除解码器） | 汇点接线 5 例；`decoder=absent` 由端到端脚本断言；逐帧通知与应用回执 |
| 输入通路 | 归一化坐标、`cancel` 丢弃并回原因；应用侧字段校验 |
| 服务外部行为 | 行为基线（8 条 op → 事件序列 + 计数器逐字段）；真实 unix socket；常驻语义；两种长跑 |
| 装机 | **上游装机程序**认可产物（落位/权限/unit/enable/recmgr/status/卸载全清 + **单元路径对照落位树**）；计数以 `install-dryrun` 实际打印为准 ✓ |
| 应用构建 | **上游 OAP 链接器** `13/13`（清单、模块、bundle 含我们的代码、产物含 RHMI） |
| 应用界面数据 | RHMI 与**上游已上线应用**逐项对照 + 图标 140×140 RGBA + 37 locale 覆盖 |
| 打包发布 | `catalog` 校验；app 源码包逐字节可重复；tool kit 每次发布重算哈希 |
| 解析器健壮性 | 模糊测试 +6146 checks（只抛约定异常、缓冲有界、同种子可重放） |
| **身份文件（官方真件）** | 从官方 APK v0.3.0 取出（sha256 与官方公布值一致）；`check-identity` **12/12**；**服务用它 `--serve` 能起来**（`IdentityAssets.parse` 对真件通过） |

## 3. 未验证（写明原因与验证方式）

| 项 | 为什么现在验不了 | 怎么才能验 |
|---|---|---|
| ~~真解码器（硬解）~~ | **已解决（2026-11-27 实测）**：VA-API `libva 1.9900` + Intel `iHD_drv_video.so` + `renderD128` 均在 → 走 VA-API | 见 [`m0-findings.md`](m0-findings.md) §2；实现 `media::VideoDecoder`（`dlopen` libva） |
| ~~音频通路~~ | **已解决**：无 PulseAudio，声卡 `aplmgu` + `libasound.so.2` → 走 ALSA | 见 §3；实现 `AudioSink`（`dlopen` libasound） |
| ~~无线是否需要蓝牙~~ | **已解决：蓝牙完全不存在**（无 HCI、无 btusb、无 BlueZ）→ 放弃蓝牙路线，改**二维码 + Wi-Fi** | 见 §4/§5 |
| ~~mgu-render 是否需升级~~ | **已解决**：车上 **mgu-render 0.6.26** —— 满足我们的**功能门槛**（NV12 ≥0.6.24、整屏 `touch_area` ≥0.6.25、多指 ≥0.6.21、`grab` 部件 ≥0.6.22、`alive()` ≥0.6.26），**不需要升级** ✓。⚠️ 2026-12-10 更正：本行以前跟在"≥0.6.25"后面还引了一句"上游 0.6.29 才加 `mguProvides: renderer`" ✗ —— 那是**浅克隆**造成的误读（全量历史里 0.3.0 起就有该声明，见 [`handoff.md`](handoff.md) §11.4） | 见 §8；交付侧一致性由 `probe-readonly.sh` 的「前置能力 · renderer」段判 ✓ |
| **实机装/更/卸** | 需要真车 | `m0-probe.sh` + `openhc-identity.json` → 按 `runbook-mgu.md` |
| **触摸命中率/坐标原点** | 需要真车屏幕标定 | 实机联动后按 §M4 判据（命中率 ≥90%、≤8 px） |
| **真机帧率与画面** | 无解码器、无手机 | 解码器落地后带手机实测 |
| **Store 目录/UI 上架** | 需要真车 Store | 安装后看磁贴、更新、卸载表现 |

## 4. 三处 M0 门 → 要做什么

| 探测节 | 结论决定什么 | 要写的代码 | 验证方式 |
|---|---|---|---|
| §5b 硬解 | 用哪个解码接口 | `media::VideoDecoder` 实现（唯一入口：`--serve` 里 `/*decoder=*/nullptr`） | 现有汇点用例 + 真机帧 |
| §9b/§9c 无线 | 蓝牙栈怎么用、广播地址是否公共 | `BluetoothNearbyLayer`/`BleTransport` 平台实现 | 无线编排器已有 51 例；补平台适配后走同一套断言 |
| §7b 音频 | PulseAudio 还是直写 ALSA | `AudioSink` 实现 | 音频 44 例 + 真机出声 |

**共同点**：动作序列、载荷/拆帧、限流与错误处理**都已实现并测试**，剩下的是"把平台调用填进已定型的接缝"。

## 5. 几条代价换来的教训（都写进了 `porting-notes.md` §4）

1. **"能被真消费者跑一遍"的地方，就没有一处是干净的**：装机程序、OAP 链接器、真实的 unix socket、上游应用对照——每一处都抓出过"装不上/装上不跑/连不上/次序错/构建失败"。
2. **断言要读声明，不要复述我以为的样子**：`install-dryrun` 里硬编码的路径/target 曾三次误报。
3. **socket 权限来自 umask**：root 下 0755 ⇒ 另一个 uid 的应用**永远连不上**，而服务日志毫无异常。
4. **`status` 不能只靠 `ended`**：常驻时它长期是 false，必须再加 `peer`/`phase` 才能区分"在等手机"和"手机已连上"。
5. **"我看到 OK 这行"≠"这一步通过了"**：`soak-serve.ps1` 曾因把数组喂给 `-notmatch` 而**每次都在失败**，我却当成通过——判据只认退出码。
6. **计数器别同时表达两件事**：`sessions` 与 `sessions_completed` 拆开后，"服务过几次"和"现在在干什么"才都说得清。
