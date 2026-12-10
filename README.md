# hicar7：BMW iDrive 7（MGU）上的 HiCar 车机端

## 🧪 BETA / 测试版 —— 验收还没走完

> **这是一个还没完成验收的测试版** ✗：请按"能跑一部分、但没在真车上验收过"来对待它。
> 已经验证的范围与**还没验证的范围**都列在下面；上车前请按
> [`docs/on-car-runbook.md`](docs/on-car-runbook.md) 一条条走（那里写了每项的判据、以及"什么算假通过"）。

| | 范围 |
|---|---|
| ✅ **已经验证** | **离车全套自检**：C++ 单测 + 协议向量回放、应用套件，全部 0 失败；装机与链接都有干跑（命令见下面"离车快速验证"）<br>**真车只读核对**：2026-11-27 / 2026-11-30 / 2026-12-04 三轮，在真车 iDrive 7 / MGU 上只读探测了环境、防火墙、VA-API、音频通路、无线占用与 CarPlay 占用，**没有改动车机** —— 证据见 [`docs/handoff.md`](docs/handoff.md) §0/§10 与 [`docs/porting-notes.md`](docs/porting-notes.md) |
| ✗ **还没验证** | **在真车上安装**：tool 组件 + 身份文件落盘、systemd 单元、放行规则<br>**投屏**：真 H.264 解码出画、`nft` 计数器、自动重连<br>**音频出声明**：`smartx:<Sink>` 三通道实写<br>**无线起网**：hostapd 真起热点、手机真加入<br>画质档 `--video 1920 720 60` |

把 **HiCar 车机端**做到能装进 iDrive 7（MGU）：车机侧一个 **root tool service**（协议/媒体/输入/音频/无线）
＋ 一个 **OAP 应用**（画面、连接码、配对二维码），用 **mgu-store 的打包与安装体系**（`mgu-repo.json` /
`catalog.json` / `component.json`）交付。协议与行为**参考 OpenHC**（GPL-3.0-only，Kotlin 车机端实现）移植。

- 目标车机：MGU，固件 `P18_23w40.4-1-4`，内核 `4.14.198-apl`，glibc 2.27，应用跑在 **Node 8.16.2** 的 OAP 里。
- 许可：本项目**派生自 OpenHC（GPL-3.0-only）**，因此同样是 **GPL-3.0-only**（`LICENSE` 为上游逐字节同文；
  两个发布包内也各带一份）。第三方来源与核对方法见 `THIRD_PARTY_NOTICES.md`；
  `apps/hicar7_app/src/qrcodegen.js` 是 Nayuki 的 MIT 实现（原样 vendor，声明留在文件头）。
  上游 `src/mgu-store`、`src/OpenHC` 作为**只读参考**，保持 0 改动。（2026-12-02 同步到最新：`mgu-store 92de68e`、`OpenHC 5acc74f`；OpenHC 作者已宣布暂停更新。同一目标的外部项目 `SleepyK911/HCX-for-iDrive-7` 只作线索参考 —— 它目前只有说明与实拍图、**没有源码**，其说法未经我们验证。）
  **`src/**` 下这 6 个上游克隆都是"上游参考，不随本仓库发布"**（各自带 `.git`、许可各不相同、
  体积也大）—— 要用时按 [`docs/publishing.md`](docs/publishing.md) 里的克隆命令，按**钉住的 commit** 取回。
- **应用内查看日志** ✓：在**车机屏幕上左上角长按 2 秒**开关日志浮层，方便定位问题；
  只保留最近 **256 行**在**内存**里（车机重启即丢，**不落盘**）。接口形状见
  [`docs/app-shell.md`](docs/app-shell.md) §3，车上判据见 [`docs/on-car-runbook.md`](docs/on-car-runbook.md) §7。

## 目录

| 路径 | 内容 |
|---|---|
| `native/hicar7-recv/` | 车机侧服务（C++17，zig 交叉编译到 `x86_64-linux-gnu.2.27`）：`src/core` `auth` `nearby` `session` `hisight` `dmsdp` `media` `net` `service` `io` |
| `apps/hicar7_app/` | OAP 应用（Node 8 兼容）：画面/连接码/二维码/状态，`mgu-app.json` 声明模块清单 |
| `tools/` | 全部 harness 与打包：`build/`（离车构建与干跑）、`app/`（应用套件与二维码/配对校验）、`pack/`（打包与 catalog 校验）、`car/`（上车预检） |
| `docs/` | 设计与结论（见文末索引），`porting-notes.md` 是逐片台账 |
| `oracle/` | 协议向量取证工作区 —— **上游参考性质，不随本仓库发布**（约 342 MB，含打包进来的 Eclipse Temurin JDK）；重建见 [`docs/publishing.md`](docs/publishing.md)，历史结论留在 [`docs/oracle-report.md`](docs/oracle-report.md) |
| `recon/` | 上游勘察与方案比较笔记（**随仓库发布**） |

## 当前状态（诚实版）

| 里程碑 | 状态 | 证据 |
|---|---|---|
| M0 车机实机探测 | ✅ | `docs/m0-findings.md`（含改动审计：仅两条运行时 nft 规则 + 随包的持久化单元；探测前后 `/tmp` 288→288、`/dev/shm` 382→382） |
| 放行持久化（端口放行随组件安装） | ✅ | `native/hicar7-recv/src/service/fw.sh` + `systemd/hicar7-recv-fw.service`；装机干跑 **52 of 52** |
| M3 硬件解码（VA-API / iHD） | ✅ | `src/media/vaapi_decoder.*`；解码器**明确拒绝不支持的特性**并给原因；降级路径已实测 |
| M6 音频（ALSA 直连 + 每路增益/焦点） | ✅ | `src/media/alsa_audio_sink.*`、`src/dmsdp/audio/*`；module-4 焦点接线；**不做采样级混音**（见限制） |
| 配对：连接码 + **二维码** | ✅ | `src/nearby/pairing_qr_code.*` + 应用 `qr_display.js`/`renderer.js`；实测 `status.pairingQr` **7/7**、位图 **14/14** |
| 无线（Wi-Fi）：协议侧 + 平台侧 | ✅ | `src/session/wireless_*`、`src/nearby/wifi.*`、`src/net/hostapd_config|ap_process|posix_ap_launcher|interface_info`；`--wireless` 入口、回灌、系统取值、plan 拼装全部接通并实测 |
| **上车实机验证** | ⏳ **未做** | 需要在车机上执行，见 `docs/on-car-runbook.md` 与下面"上车" |

**明确未做**：采样级跨路混音、DIRECT/P2P 后端、USB 有线实机、文件分享、H.264 特例（B 帧重排/场编码/加权预测——解码器会拒绝并给原因）。麦克风（车机 → 手机上行）**已实现** ✓ 但**默认关闭** ✓（`--mic` 选开；上车先用 `tools/car/probe-readonly.sh` 的 **5b** 段定采集节点，见 [`docs/audio.md`](docs/audio.md) §16）。

## 离车快速验证（一条条都能复跑）

```sh
# 1) C++ 全套：单元测试 + 协议向量回放（应当 0 失败、0 告警）
wsl -d Ubuntu-22.04 -- bash -lc 'sh tools/build/isolated.sh'          # 25106 checks / 686 用例 / 316 向量
# 2) 应用套件 + 二维码位图 + 配对状态
wsl -d Ubuntu-22.04 -- bash -lc 'node tools/app/run-tests.js'          # 457 checks, 0 failures
wsl -d Ubuntu-22.04 -- bash -lc 'node tools/app/check-qr-display.js'   # 14 of 14
wsl -d Ubuntu-22.04 -- bash -lc 'node tools/app/check-pairing-status.js <身份文件>'   # 7 of 7
wsl -d Ubuntu-22.04 -- bash -lc 'node tools/app/check-wifi-codes.js'                  # 起网短码三处一致
# 3) 产物与装机一致性
node tools/pack/validate-catalog.js                                    # 与产物一致：OK
wsl -d Ubuntu-22.04 -- bash -lc 'node tools/build/install-dryrun.js'    # 52 of 52
wsl -d Ubuntu-22.04 -- bash -lc 'node tools/build/app-link-dryrun.js'   # 13 of 13
```

判据怎么读：**退出码 / harness 自己打印的结论行**。注意两个坑（本仓库踩过）：
`wsl … bash -lc` 里 bash 的 `$?` **恒为 0**；管道会吃掉外层退出码。

## 装到车上（Store）

1. **身份文件不用手工放** ✓：它**打进 tool 包**、装机时自动落到 `/var/opt/hicar7-recv/current/openhc-identity.json`（`0600`）。
   ⚠️ **注意是 `current/` 下**（2026-12-10 更正）：mgu-deploy 把随包文件放进 `versions/<版本>/`，
   工具根目录下**只有 `current` 这一个软链**（`deploy/README.md:437`）—— 单元里的 `--identity` 也照此写 ✓。
   包里那份是**打包时**从仓库外注入的（`HICAR7_IDENTITY`，默认 `~/.config/hicar7/openhc-identity.json`；来源与发布面说明见
   `docs/runbook-mgu.md` §2.2）——**仓库里永远没有它** ✓，车主也不必 `scp`/`chmod` ✓；
2. tool 包（`hicar7-recv@0.1.2.tgz`）与 app 包（`hicar7_app@0.1.2.tgz`）由 `tools/pack/make-dist.ps1` 产出，
   `catalog.json` 里的 size/sha256 必须与产物一致（`validate-catalog` 校验）；
3. **装前确认**（缺了 Store 会直接拒绝 ✗）：`mgu-deploy ≥ 0.7.0`、一个提供 **`renderer`** 能力的工具且
   **`mgu-render ≥ 0.6.26`**（应用声明了 `mguNeeds:["renderer"]`；我们要的 NV12/整屏触摸区/多指/`alive()`
   分别在 ≥0.6.24/≥0.6.25/≥0.6.21/≥0.6.26 才有，**实车已是 0.6.26 ✓，不必升级**）；
   `tools/car/probe-readonly.sh` 会逐条给结论 ✓；
4. `component.json` 声明 systemd 单元（含 `hicar7-recv-fw.service`，把放行规则**随组件**安装并在停止时清理）；
5. **装完要重启一次车机**再查服务是否起来（新工具的单元要等 `recmgr` 在开机时读到条目；
   装完那一刻是 `inactive` 属预期）✓；
6. **无线要另配 `/etc/default/hicar7-recv`**（可选，只影响无线）：不写它 ⇒ **有线**（安全默认），
   但无线永远不会被触发；照包里的 `hicar7-recv.default.example` 抄一份即可，`probe-readonly.sh` 的
   **2b 段**会告诉你它有没有/值是否合法 ✓；
7. 装机路径与回滚见 `docs/packaging.md`、`docs/runbook-mgu.md`。

## 上车

**界面默认简体中文** ✓（2026-12-02 起）：车机端状态文案（`未连接` / `连接中` / `已停止` / `等待手机` /
`接收服务未运行` / `无线（不接管）` / `无线接管中` / `配对码`）由应用自带点阵绘制 ✓ ——
中文字模是 `tools/app/gen-cjk-glyphs.py` 从**开源字体**（文泉驿正黑，GPL-2.0 + 字体例外 ✓）生成的
**621 个字**（`src/cjk_font.js`，约 65 KB ✓）：**34 个界面用字 + 覆盖服务日志字符串字面量里出现的全部中文**
（清单见 `src/cjk_chars.json` ⇒ 屏幕上的日志才是可读的中文，而不是一串 `?`）；改文案/日志后必须重跑生成器，否则用例
`apps/hicar7_app/test/app_cjk_font.test.js` 与门禁 `tools/app/check-cjk-coverage.js` 会红 ✓。RHMI 那层（标题/提示）本来就随车机语言走 ✓，
`texts/zh_CN.json` 早就是中文 ✓。**同一行不混排** ASCII 与中文（两种字模高度不同 ⇒ 会抛 ✓），
所以服务给的短码（`WIFI BUSY` 等）单独一行显示 ✓，起网后端名只进日志 ✓。

**画质档**：默认 `1280×720@30`（保守 ✓）；要**面板整屏 60fps** 就加 `--video 1920 720 60` ✓
（需 `--video 宽 高 帧率` 三个参数；不合法当场报错退出 2 ✓）。⚠️ 该档**未实机验证** ✗ ——
1920×720@60 的 `/dev/shm` 写 + 纹理上传约 **249 MB/s**（720p30 约 83 MB/s），硬解与渲染器能否扛住要上车量 ✓；
测不过就退回默认 ✓。详见 `docs/on-car-runbook.md` §2。

> ⚠️ **不要与原生无线 CarPlay 抢 Wi-Fi。** 车机有原生的 `carplay.service`，而无线 CarPlay 与我们的无线 HiCar
> **都要车机开 AP**，车机只有**一块 Wi-Fi 芯片** ⇒ 两者不能同时跑。所以服务内置护栏：
> 目标网卡若是**桥成员**（如 `wlan_bridge`）、**当前默认上行**、**`p2p-*` 原生 P2P 组接口**，或车机上
> **已有别的 hostapd / carplay 在跑**、或**网段与上行撞车** ⇒ **拒绝开热点并给出确切原因**（宁可不做，也不破坏原有 CarPlay）。
> **服务启动时就会检查**（配置面齐了的话），拒绝时日志写明原因并**退回有线路径**。
> 先跑 `probe-readonly.sh` 的第 6b/7 节看占用情况；要开我们的热点，请挑车机不用 CarPlay、且不靠 Wi-Fi 上行的时机。

**若必须同时保留 CarPlay，就用有线（USB）** —— 这是唯一能共存的路线。当前优先级仍是"**无线优先、有线暂不做**"，
那句话的意思是**先不投入有线实测**；而一旦 Wi-Fi 被 CarPlay/上行占着，服务会**自动退回有线**（不会硬抢）。
默认配置就是这件事：没在 `/etc/default/hicar7-recv` 里写蓝牙地址时，服务走有线，Wi-Fi 一点不碰。

**优先级：无线优先（A 方案：借车机已有的 Wi-Fi 栈），有线暂不做**（2026-11-30 决定）。
⚠️ **不要再手动 `ip addr add`** ✗ —— 真车实测 **没有 `hostapd`**（方案已改成 A 方案：借 **connman** 的共享热点），
共享网的**网段与车机地址由 connman 决定**，服务起网后会**读回真实地址**并绑定监听 ✓。
完整步骤与四条验收判据见 **[`docs/on-car-runbook.md`](docs/on-car-runbook.md) §0/§4**：

```sh
# 0) 上车先跑只读核对（不改车机任何文件；退出码即判据；装机前 1 项阻塞 = 装机时才建的 41000 规则）
sh tools/car/probe-readonly.sh

# 1) 起服务（A 方案：auto 会自动选 connman；--wifi-take-radio = 你确认"现在用 HiCar，CarPlay 先停"）
./hicar7-recv --serve --wireless --port 41000 --identity <身份文件> \
  --bluetooth <车机蓝牙地址> --pin <6位连接码> \
  --wifi-ap-backend auto --wifi-take-radio \
  --wifi-interface <网卡> --wifi-ssid <SSID> --wifi-passphrase <密码> --wifi-local-ip <计划IP>
```
然后按 **`docs/on-car-runbook.md`** 逐项做（每项都写了判据与"假通过"）：起网与扫码配对、`nft` 计数器、
真 H.264 解码、真音频与计数；有线与音频两节先跳过，无线通了再回来。

## 文档索引

- 上手与交接：`docs/handoff.md`（已完成/剩余/确切文件与行号/验证命令/工程纪律）、`docs/on-car-runbook.md`
- 架构：`docs/architecture-design.md`、`docs/media-input-path.md`、`docs/dmsdp.md`
- 关键结论：`docs/m0-findings.md`、`docs/vaapi-decoder.md`、`docs/audio.md`、`docs/wireless-session.md`
- 打包与装机：`docs/packaging.md`、`docs/target-build.md`、`docs/runbook-mgu.md`
- 发布与合规：`docs/publishing.md`（发布包含/不包含什么、上游克隆命令与许可、Store 发布步骤、发布前自检清单）、`THIRD_PARTY_NOTICES.md`
- 逐片过程：`docs/porting-notes.md`（逐条台账，含每次踩坑与更正）
