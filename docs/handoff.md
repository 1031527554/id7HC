# 交接说明：当前状态与剩余工作（2026-11-27）

> 任何一轮继续之前，**先读这份**：它记录"已经做完什么（含证据）"与"还差什么（含确切位置）"，避免重复实现。
> 全量验证命令与基线在文末。

## 0. 最新状态（**2026-12-10**）——**接手先读这一节，与下文冲突以本节为准**

**一句话**：**已公开发布 0.1.2** ✓（源码在 **https://github.com/1031527554/id7HC** 的 `main`；Store 源＝**tag `catalog` 的 Release**，资产已换成 0.1.2 并用**公开 URL** 端到端验过 **10/10** ✓）；**离车工作全部完成并逐项验证**（总闸退出码 0）；**ENET 已接入** ✓，**只读第一步已完成** ✓（阻塞 1 项 = 装机时才会创建的 41000 规则）。⇒ **唯一未完成项 = 在车上安装 + 按 runbook §7 验收**（**写操作，逐条单独授权**）。车主的是 **iDrive 7 + Harman Kardon**。

> 📦 **发布信息（车主照抄即可）**：车机 **Store → Add source 填 `1031527554/id7HC` → 选 `Releases`**（**别选分支**）⇒ 装 tool（`hicar7-recv` **0.1.2**）再装应用（`hicar7_app` **0.1.2**）；装前确认 **`mgu-deploy ≥0.7.0`**（实车 0.8.36 ✓）、**`mgu-render` 提供 `renderer` 能力且 ≥0.6.26**（⚠️ 更正：以前写"0.6.29 才加 `mguProvides: renderer`"**是错的** ✗ —— 全量历史里 0.3.0 起就有该声明；0.6.26 是**功能门槛**。实车 0.6.26 ✓ **不必升级**，见下方 §0.5）、**`oap-sdk` donor**（Store 自带 ✓）。**身份文件已随 tool 包**（不必手工放 ✓）。**装完要重启一次车机**再查服务 ✓。装失败时跑 `tools/car/diagnose-install.sh`（只读，一次拿齐证据 ✓），发布后验证 `node tools/pack/verify-store-source.js` ✓。**装过 0.1.0/0.1.1 的请刷新源后再装 0.1.2**（Release 说明已写明）。


> ⚠️ **判据更正（2026-12-04 实测）**：**不要用 `ping <车机IP>` 判断"接上没有"** ✗ —— 本车 nft 的 `icmp accept` 只给 `vlan73`/`wlan_bridge`，**`socnet0`（169.254.x）上 ping 本来就不会通**；实测 **`ping` 4/4 超时、但 `TCP 22` 通**（`arp` 里车机 MAC `<车机MAC>` **Reachable**）⇒ 正确判据是 **TCP 22 可达**（或直接 `ssh` 一次）。

> 🚨 **2026-12-08 车上实测：两个组件都失败过 → 都已定位并修** ✗→✓
> **(1) tool `hicar7-recv`**：check 报 `…/current/hicar7-recv: not found` —— 真因是二进制 **`.interp` 写死
> `/lib64/ld-linux-x86-64.so.2`，而车机只有 `/lib/ld-linux-x86-64.so.2`**（m0 实测；Yocto 系布局）⇒ 内核找不到
> 加载器就 ENOENT，shell 报 `not found` ✗（**不是**权限、**不是**文件缺失）。修：构建默认
> `-Wl,--dynamic-linker,/lib/ld-linux-x86-64.so.2` ✓、`check.sh` 改成**自证式**（打印 rc 与"它要哪个加载器"✓）、
> `tools/target-build/verify-elf.sh` 现在**断言**解释器（以前只打印 ✗）、tool 升 **0.1.1**。
> **(2) app `hicar7_app`**：报 `the app manager could not install hicar7_app 0.1.0: **No manifest.json found**.
> Abort installation; nothing is installed` —— 真因是缺 **`package/manifest.json`**（车机 AppManager 的硬要求；
> 真应用都有、`oap_link.js:853-865` 按 `oapAppSettings.someipManifest` 读它），而我们**只有** `package.json`/`rhmiData` ✗。
> **当年的误判记档**：第 44 轮按"链接器 `unknown: null`"判过"不需要它" —— **离车干跑用的是链接器、车上却是 AppManager** ✗
> （教训：**干跑覆盖谁，就只能证明谁**）。修法：镜像同类 app 的可用基准（`robertn_waze_cluster`，MIT；多列的接口在车上
> 不存在时 deploy 会**自动剔除** ⇒ 超集安全 ✓）+ `files[]`/`someipManifest` 声明 + app 升 **0.1.1**；
> 门禁 `check-app-manifest.js` 13→**21 checks**（含"覆盖参照 app 的接口集合"）✓。
> ⇒ **请重装**：Store 里**刷新源** → 装 **tool `hicar7-recv` 0.1.2 → app `hicar7_app` 0.1.2**（app 的 `requires`
> 已升到 `hicar7-recv 0.1.2`）→ **重启一次车机**再查服务（见 §11）。再失败就贴 `tools/car/diagnose-install.sh` 的输出
> （§8 直接给"能不能跑起来"的判据 ✓）。

### 0.5 🚨 2026-12-10 完整性审计：又修掉 3 个"只有装到车上才暴露"的缺口（tool/app 升 0.1.2）

> 三个都是**离车门禁全绿时**存在、上车必然绊倒的缺口；每个都补了门禁。细节见 §11。

| # | 缺口 | 为什么必然出事 | 修法 + 门禁 |
|---|---|---|---|
| 1 | **单元 `--identity` 指向工具根目录**（`/var/opt/hicar7-recv/openhc-identity.json`） | mgu-deploy 把随包文件都放进 `versions/<版本>/`，**根目录只有 `current` 软链** ⇒ 车机上必然 ENOENT ⇒ 服务退出 2、`Restart=always` 反复重启 ✗（**假根安装已实测复现**） | 改成 `current/openhc-identity.json`（单元 / `serve.h` 默认 / `main.cpp` 用法 / 6 份文档）；**新门禁**：`install-dryrun` 从**装上去的 unit** 里抠出每条 `/var/opt/…` 路径，逐条对照落位树（根目录的随包文件 = FAIL） |
| 2 | **缺 `package/permissions.json`** | 真应用树里都有它；`oap_link.js:822-824` 明说 aclManager 两张 ACL 表缺一张就**拒绝安装**。而补齐它的 `completePermissions()` 只在 **module 模式**与 **iDrive 8** 被调用 ⇒ 我们这条 **ID7 + build:unit** 的路**不会替我们补** ✗ | 镜像参照 app 的那份（与上游两份**逐字节相同**）并加进 `files[]`；**门禁**：`check-app-manifest` 21→**29 checks**（文件在/在 `files[]`/两张表/与参照一致/四个版本字段齐全） |
| 3 | **装完不启动、也不做健康检查**，且**无线静态配置没人创建** | 单元要等 recmgr 开机读表才起 ⇒ 装完那一刻 `inactive` 属预期，但旧 runbook 直接写"服务起来了 = `active (running)`" ⇒ 会误判成故障；`/etc/default/hicar7-recv` 也没有任何工具/README 步骤去建，无线**永远不会被触发** | runbook §1 写明"**装完必须重启一次**"；README 装机步骤加第 6 步（`/etc/default/hicar7-recv`）；`probe-readonly.sh` 新增 **2b 段**（只读核对它）+ **2 段**加"`current/` 下的身份文件真的在" |

**基线（`sh tools/build/preflight-release.sh` 一键复现 ✓）**

| 项 | 值 |
|---|---|
| C++ 单测 | **25106 checks / 686 用例 / 0 失败 / 0 诊断** |
| 应用套件 | **457 checks / 0 失败**（含中文点阵覆盖用例 ✓）|
| 应用清单门禁（与上游对照） | **29 项 / 0 失败**（12-10：21→29；加了 `permissions.json` 与四处版本一致） |
| 装机干跑 | **52 of 52** ✓（12-10：47→52，新增 5 条 = 3 条 `current/…` 落位断言 + 2 条运行期状态白名单）|
| 文档与代码一致 | 29 checks / 0 失败 |
| 车机上机脚本语法 | 5 个：`probe-readonly` / **`probe-audio-path`** / `preflight-wireless` / `try-connman-tether` / `diagnose-install` |
| 门禁新增防线 | **产物二进制 = 构建产物（逐字节 cmp）** ✓（12-02 踩过"打进旧二进制" ✗）；**单元引用的每条路径都在落位树里** ✓（12-10）；**`mgu-repo.json` 条目/依赖/unit 三方一致** ✓（12-10，6 checks + 5 个反向用例）|
| 产物 | `dist/hicar7-recv@0.1.2.tgz` / `dist/hicar7_app@0.1.2.tgz`（打包后由 `validate-catalog` 给出 size/sha256 ✓）|
| 上游 | mgu-store / OpenHC **零改动** ✓ |
| 渲染器 | 车机 **mgu-render 0.6.26** —— **满足我们的功能门槛，不需要升级** ✓（更正旧文档的"≥0.6.29"，见 §11）|

**12-01 之后新增了什么**（细节见 `docs/porting-notes.md` 台账 **189–195** 行）

1. **画质档 `--video 1920 720 60`** ✓（默认仍是 `1280 720 30` ✓；顺带修掉"旗标设了**不生效**"的真 bug ✗→✓，`layers.cpp` 里原来硬编码封顶 ✗）
2. **界面默认简体中文** ✓（自带点阵 **621 字 16×16 中文模**：34 个界面用字 + 服务日志字面量里出现的全部中文 ⇒ 日志浮层也是可读中文而不是一串 `?` ✓；来源**开源字体**文泉驿正黑（GPL-2.0+字体例外）✓；`tools/app/gen-cjk-glyphs.py` 生成 ✓，覆盖由门禁 `tools/app/check-cjk-coverage.js` 守住 ✓；**同一行不混排** ASCII 与中文 ✓，缺字模**如实抛** ✓）
3. **音频出口（SmartX）查清** ✓：MGU 上第三方应用出声只有厂商插件 **SmartX**（`plug:smartx:<Sink>` ✓）；**本车证据**：`/usr/lib/alsa-lib/libasound_module_{pcm,rate}_smartx.so` ✓、**`/usr/lib/libCarLifeMedia.so`** ✓、**Harman 音频 DSP 控制 SOME/IP 库** ✓（`libcom.harman.infotainment.entertainment.audio.dsp.dspcontrol.*` ✓）。新增**只读**取证脚本 `tools/car/probe-audio-path.sh` ✓（列 `smartx:<Sink>` 全名单 / 车机 CarPlay·CarLife 进程与库 / 焦点机制 ✓）。**2026-12-04 真车实测补充** ✓：**24 个 `smartx:<Sink>` 全名单**已拿到 ⇒ **三通道各有专名**（media `CarLifeMedia_CF_48_STEREO` / 导航 `CarLifeNavigation_CF_24_MONO` / 语音 `CarLifeSpeech_CF_24_MONO`），焦点接口在 `/etc/oap/someip/someip-interfaces.json`（`DynamicMediaPlayer` / `getAudioFocus` ✓）且 **vsomeipd 在 32501–32504 LISTEN** ✓（见 runbook §3、台账 #195）
4. **面向车机 sink 的三项能力** ✓（`--audio-channels N` / `--audio-fill-pairs` / `--audio-prefill-ms N`；**默认全关 ⇒ 行为与以前一致** ✓；摘要新增 `audio_device_channels`/`audio_source_channels`/`audio_upmixed_packets`/`audio_prefill_bytes` ✓）
5. **修掉"打包打进旧二进制"的真 bug** ✗→✓ 并补**逐字节**门禁检查 ✓（根因：`build-zig.sh` 只出测试二进制，**服务**要 `build-service-zig.sh` ✓）
6. `docs/images/` 4 张示意 + 可复现生成器 ✓（图中明确标注"**合成图，非屏摄**" ✗）

**剩下只有一件事：上车**（ENET **已接入** ✓ 2026-12-04；①② 已完成，**从 ③ 起都是写操作，逐条单独授权**）

0. **连接判据** = **TCP 22 可达**（`ssh` 通即算接上）✓ —— **不是 `ping`** ✗（见上面 §0 的判据更正）；脚本喂入用 `ssh "sh -s"`、**临时 known_hosts**、车机上**不落文件** ✓；
1. ~~`mgu-setup` 核环境与回滚前提~~ **已完成** ✓（2026-12-04 实测：`BMW MGU` / `P18_23w40.4-1-4` / `4.14.198-apl` / root ✓；**`mgu-deploy 0.8.36`** ✓ 满足硬前提；`recmgr` ✓；主机密钥又变了（第 4 个值）⇒ 用临时 known_hosts + 已登记私钥（指纹与基线 `boqf5v7X…` 一致 ✓）连的，**没改永久信任** ✓）；
2. ~~**只读**：`probe-readonly.sh` + `probe-audio-path.sh`~~ **已完成** ✓（阻塞 **1 项** = 41000 放行规则，**装机时由 `fw.sh` 创建**、装机前必然如此；音频 **24 个 sink 全名单** ⇒ 三通道各有专名，见 runbook §3 与台账 #195）；
3. **装机**（写操作，需授权）：tool 组件 + 身份文件落 `0600`；
4. 按 `docs/on-car-runbook.md` **§7** 逐项验收（二维码/PIN、端口、**真帧**、音频、输入、自动重连、卸载 ✓）；
5. 音频**逐条单独授权**试写：① **media** `plug:smartx:CarLifeMedia_CF_48_STEREO`（48k/立体声，外部 iD7 成功先例 ✓）→（可选）**导航** `CarLifeNavigation_CF_24_MONO` / **语音** `CarLifeSpeech_CF_24_MONO` → ② 8 声道组合（`--audio-channels 8 --audio-fill-pairs --audio-prefill-ms 120` ✓，iD8+HK 先例 ✓）；
6. 硬约束：**不碰 `carplay`/`aapd`** ✓；无线接管与原生 CarPlay **互斥可接受，但必须能回来** ✓；试写失败要能一键回滚 ✓；**无线要挑时机**（本车 `carplay` active、`wlan0` 正给手机当客户端 ⇒ 护栏会拒，属预期 ✓）。

**⏸ 暂停点（2026-12-04）**：车主准备断开车机 ⇒ **暂停一切车机操作**（**写操作一条都没做** ✓）。恢复时从这里接：

- **连接**（判据 = **TCP 22 可达**，不是 ping ✓；脚本经 stdin 喂入、不在车机落文件 ✓）：
  ```powershell
  ssh -i <密钥路径>\data\enrollments\<VIN>\id_rsa -o IdentitiesOnly=yes `
      -o PubkeyAcceptedAlgorithms=+ssh-rsa -o HostKeyAlgorithms=+ssh-rsa `
      -o UserKnownHostsFile="$env:TEMP\hicar7-known_hosts-tmp" -o StrictHostKeyChecking=accept-new `
      root@<车机IP> "sh -s" < tools/car/probe-readonly.sh
  ```
  **主机密钥在这台车机上会变**（11-07 那轮自己就记了 3 个值，2026-12-04 是第 4 个）⇒ 一直用**临时 known_hosts**、**别写进永久信任** ✓；私钥指纹应与台账基线 `boqf5v7X…` 一致 ✓。探针输出请落到**仓库外**（如 `C:\Users\<本机用户目录>\.config\hicar7\`）✓。
- **"车上零改动"的撤离核对**（2026-12-04 断开前只读）：无 `/var/opt/hicar7-recv` ✓、无 `/run/hicar7-recv` ✓、无 hicar7 systemd 单元 ✓、`41000` 规则 **0** 条 ✓、车机 `/tmp` 里**没有**我们的文件 ✓（`/tmp/smartx_threads.txt` **不是我们写的** —— 全仓 grep 无此路径 ✓）；本机**永久 `known_hosts` 未被改**（时间戳仍是 11-07 ✓）。
- **装机前提（2026-12-04 复核更正）**：**Store 在车机上** ✓ —— 11-07 那轮装好的实例在 **`/var/opt/public/oap/oap_12235/`**（`source/package.json`: `name=robertn_store`、`version=0.9.28`、owner/group `12201:12235`），Store 那次是**在车机上用它自带的 SDK 从源码构建**的（oap-sdk 取自 `ts_diagnostic_service@4.20.2`）。⚠️ 我上一轮说"没找到 Store"✗ 是因为只看了 `/var/opt` **顶层**与 `hdshare/oap/hu` —— 应用其实在 **`/var/opt/public/oap/`** 下面（该目录 11-07 记录与车机实测都有 ✓）。⇒ 安装路径就按 `publishing.md` 的 **Store 加源**走 ✓；`mgu-deploy 0.8.36` 仍在车上（也可作为官方部署工具的后备）。**应用**装之前还要确认车上有能提供 `oap-sdk` 的 **donor**（Store 自身就带；`probe-readonly.sh` 的 **「装机前提 · OAP 生态」** 段会列出来，具体由车机 updater 选）✓。
- **下一步写操作（未授权，恢复后逐条批）**：① ~~身份文件 → `/var/opt/hicar7-recv/openhc-identity.json`~~ **不再需要** —— 它**随 tool 包**落到 `/var/opt/hicar7-recv/current/openhc-identity.json`（`0600`；⚠️ 在 `current/` 下，2026-12-10 更正路径，见 §11）② 装 tool 组件（建 systemd 单元 + `fw.sh` 插入 41000 放行 + **重启一次车机**让 recmgr 读到条目后起服务）。

**新对话接手提示词（整段复制过去即可）**

> 工作区 `C:\Users\<本机用户目录>\Documents\deepseek-harness\default-workspace\hicar-id7`（BMW iDrive 7 / MGU 的 HiCar 车机端：基于 mgu-store 的打包/安装体系 + 参考 OpenHC 的 GPL-3.0 Kotlin 实现）。
> 请**先读** `docs/handoff.md` **§0（最新状态）**、`README.md`、`docs/on-car-runbook.md`；证据链台账是 `docs/porting-notes.md`（**最后几行是最新**）。
> 当前状态：**离车工作全部完成**，`sh tools/build/preflight-release.sh` 退出 0（C++ 25106 checks / 686 用例 / 0 告警；应用 457 checks）。**ENET 已接入** ✓（判据是 **TCP 22 可达**，不是 ping —— 本车 socnet0 上 ping 本来就不通 ✗）；**只读第一步已完成**（阻塞 1 项 = 装机时才创建的 41000 规则）。**唯一未完成项 = 装机 + 实车验收**（写操作逐条单独授权）。
> 我的车是 **iDrive 7 + Harman Kardon**。
> 纪律（务必遵守）：改行为必须**补用例并复跑总闸**；**不做未验证的假设**；**不碰 `carplay`/`aapd`**；上车**先只读**、写操作逐条单独授权；文档必须与代码一致（有门禁检查 ✓）。
> 现在请：<写你要做的事>


## 1. 已完成（都有测试/报告）

| 里程碑 | 关键证据 |
|---|---|
| **M0 实机探测** | `docs/m0-findings.md`（含车机改动审计：仅两条运行时 nft 规则 + 随包的持久化单元）；探测前后 `/tmp` 288→288、`/dev/shm` 382→382 |
| **放行持久化** | `fw.sh` + `hicar7-recv-fw.service`（幂等插入 + 每 15 s 复查 + 停止清理）；装机干跑 **52 of 52** |
| **M3 硬解** | `media/h264_nal`（Annex-B/SPS）+ `media/va_api`（dlopen 可注入）+ `media/vaapi_decoder` + `--serve --decode`；降级路径已实测 |
| **M6 音频** | `media/alsa_api` + `media/alsa_audio_sink`（每路增益/静音/焦点）+ `dmsdp/audio/audio_session`（状态机/消息层/参数）+ module 4 焦点接线 + `--serve --audio`；摘要字段已实测 |
| **二维码配对** | `nearby/pairing_qr_code`（载荷）+ `serve` 的 `status.pairingQr/pairingQrReason`（实测 7/7）+ 应用 `qr_display`/`renderer`/`app.js`（应用套件 457 checks）|
| **无线协议侧** | `session/wireless_session`（含 `connection_info` → `send_connection_info`）+ `nearby/wifi`（连接串/信道）+ `nearby/nearby_session` — **全部早就完成** |
| **无线平台侧（离车件）** | `net/hostapd_config`（配置）+ `net/ap_process`（先写后拉/幂等/失败如实）+ `net/posix_ap_launcher`（spawn/回收/优雅终止）+ `session/wifi_network_platform`（起网适配器）+ `session/wireless_platform_driver`（动作→起网→回调）|
| **上车路径** | `docs/on-car-runbook.md`（每步判据 + 假通过） |

## 2. 还差的（按可直接开工的顺序）

> ⚠️ **本节已在 2026-12-10 复核并部分作废** ✗：下面第 1 条（`serve --wireless` 入口）**早已做完**（第 76–95 轮，
> 现在就在 `serve.cpp` 的会话循环里：起网/收网 → `WirelessPlatformDriver`、回灌 → `bridge.deliver`、系统取值现读、
> 单元已带 `--wireless`）。**它的详细接线草图与"踩过的两个障碍"已删除**，因为照着一份过期计划动手正是本仓库反复记档的坑 ✗。
> 想核实现状就读代码（`serve.cpp:536` 起的 `for(;;)`）与 §5（那里是本节的权威版本 ✓）。

**真正还差的（一条不少）**

1. **上车实证**：按 [`on-car-runbook.md`](on-car-runbook.md) 逐项做（装机、真 H.264 解码、真音频与计数、起网与配对、`nft` 计数器、
   重启一次后服务在跑、卸载后放行规则不在）。**这是唯一的大项**，且全是写操作 ⇒ 逐条单独授权 ✓。
2. **车上真实取值读取**（需上车）：本网段可用地址、热点网卡 BSSID（`/sys/class/net/<if>/address`）、实际中心频率/信道 →
   填进 `WifiNetworkPlan`（`--wifi-local-ip` / `--wifi-frequency` / 网卡名；`--check-radio` 可先只读问一句 ✓）。
3. **明确未做**（不是"还差"，是**有意不做**）：跨路混音（采样级）、DIRECT/P2P 后端、USB 有线实机、文件分享、
   H.264 特例（B 帧重排/场编码/加权预测 —— 解码器**明确拒绝并给原因** ✓）。

## 3. 验证命令与当前基线（2026-11-27）

```sh
# C++（25106 checks / 686 用例 / 316 向量 / 0 告警）
wsl -d Ubuntu-22.04 -- bash -lc 'sh tools/build/isolated.sh'
# 应用（457 checks / 0 失败）+ 二维码位图（14/14）+ 配对状态（7/7）
wsl -d Ubuntu-22.04 -- bash -lc 'node tools/app/run-tests.js; node tools/app/check-qr-display.js; node tools/app/check-pairing-status.js <身份文件>'
# 产物与装机
node tools/pack/validate-catalog.js        # OK
wsl -d Ubuntu-22.04 -- bash -lc 'node tools/build/install-dryrun.js'   # 52 of 52
wsl -d Ubuntu-22.04 -- bash -lc 'node tools/build/app-link-dryrun.js'  # 13/13
```
| 项 | 值（**2026-12-10 实测**） |
|---|---|
| 服务二进制 | **2,116,496 B**（`file` 报 stripped；MAX_GLIBC=GLIBC_2.25；解释器 `/lib/ld-linux-x86-64.so.2`） |
| tool 包 | **940,775 B** / `sha256 2ef7458e…` |
| app 包 | **127,718 B** / `sha256 9599c06b…` |
| 上游 `mgu-store` / `OpenHC` | **0 改动** |

## 4. 两条必须记住的工程纪律

1. **先搜再写**：进入任何一层之前先搜 `src/` 与 `tests/` 的类名/函数名——我连续三轮把"已完成的层"当成"待做"（`wifi.*`、`wireless_session`、`StartWifiNetwork` 的消费者），其中一次靠链接器 duplicate symbol 才拦住。
2. **退出码**：在我的 WSL 调用里 bash 的 `$?` **恒为 0**（`false; echo $?` 也是 0），且**管道会吃掉外层退出码**。判据要读 harness 自己打印的结论行，或**不带管道**时的外层退出码。

## 5. 无线路径：**离车部分已全部完成**（第 76-83 轮）

**已完成**（都在 `serve.cpp` 的会话循环里，与有线共用同一套泵）：
- `--wireless` 入口：缺 `--bluetooth`/`--pin` 明确拒绝；给全参数则跑无线会话；**SIGTERM/-relisten 后收网**（"无线会话结束，热点已收"）；**摘要 JSON 正常写出**（第 77 轮修的：以前是 `return 0` 跳过了摘要，改成 `break`）。
- 起网绑定：桥的平台回调里，`StartWifiNetwork`/`StopWifiNetwork` → `WirelessPlatformDriver::apply(...)`；其余动作由桥给执行器。
- **回灌已接通**（第 80 轮）：`WirelessRunnerBridge::deliver(WirelessOutputs)`（公开入口，内部委托私有 `route`，顺序/背压由桥负责；**注意**：加声明时要用桥独有的锚点（如 `attach(Submit)`）——`stop(...)` 在两个类里都有，第 79 轮就是因此加错了类）；`serve.cpp` 起网成功后调 `bridge_ptr->deliver(applied.outputs)`。
- **系统真实取值**（第 81-83 轮）：`net/interface_info.{h,cpp}`（网卡 MAC 小写归一 / `getifaddrs` 取 IPv4，读不到**不编值**）；`session/wifi_network_platform.*` 的 `build_wifi_network_plan(inputs, &plan, &reason)`（配置面先静态校验 → 系统面现读）；`serve` 新增 `--wifi-interface/--wifi-ssid/--wifi-passphrase/--wifi-frequency`。

**实测（离车）**：缺 `--wifi-ssid` → `--wireless 起网参数不可用：网络名不能为空`；给全参数（用 `lo` 做系统面）→ plan 拼好、会话跑完、摘要 330 B。

**只剩上车才能做的两件**：
1. 用**真网卡/真 SSID/真密码/真频率**跑一次（`--wifi-interface wlan0 --wifi-ssid … --wifi-passphrase … --wifi-frequency 2412`），确认 hostapd 真起网、手机真加入；
2. 按 `docs/on-car-runbook.md` 做全部实机验证（真 H.264 解码、真音频与计数、扫码配对、`nft` 计数器）。

## 6. 第 86-90 轮的关键结论（接手必读，**都能离车复验**）

开机先跑这三条，任何一条不过都别上车：

```sh
wsl -d Ubuntu-22.04 -- bash -lc 'sh tools/build/isolated.sh'            # C++ 25106 checks / 686 用例 / 0 告警
wsl -d Ubuntu-22.04 -- bash -lc 'node tools/app/run-tests.js'            # 应用 457 checks
wsl -d Ubuntu-22.04 -- bash -lc 'sh tools/car/preflight-wireless.sh <身份> <蓝牙地址> <PIN> lo HiCar-1 12345678 2412 192.168.66.1'   # 10/10
```

### 无线链路：六个"必须一致"的点（都已查证）

| 点 | 结论 | 依据 |
|---|---|---|
| 车机 IP | **由我们指定**（`--wifi-local-ip`）；起网前网卡没地址，现读必然失败 | `WifiPlanInputs::local_ip` 优先；非法 IP 直接拒 |
| BSSID | 现读网卡 MAC，读不到就失败、**不编值** | `net/interface_info.*` |
| 手机要连的端口 | = **`--port`**（部署 41000）= 放行端口；上游是"系统分配"，**会被防火墙挡掉** | `ControlLink::wifi(..., port)` |
| 监听绑的地址 | 就是 `local_ip` ⇒ 网卡上**必须先有**这个地址 | `ControlLink::wifi` 的 `bind_host` |
| 数据面 | 无线**内嵌复用有线编排器**（"有线暂不做"只是不做插线实测） | `wireless_session.cpp:793-801` |
| 认证 | 会话密钥经 `ControlLink` 注入 ⇒ 手机**不必**再发业务 19 | `receiver_session.cpp:34-35,134-137` |
| 身份 | 二维码 `moduleid/submoduleid`、`deviceId`、蓝牙载荷**同一来源** | `identity_.host()`；`DeviceId::derive` |
| 收尾 | 桥保证 TEARDOWN 先于关热点；`StopWifiNetwork` 幂等停网 | `wireless_session.h:224` |

### 打包与合规（第 90 轮补齐）

- 两个包**各带 `LICENSE` + `NOTICE`**；根有 `LICENSE`（与派生源 OpenHC **逐字节同文**，SHA256 `3972DC97…`）与 `THIRD_PARTY_NOTICES.md`。
- `component.json` 的 `files` 含 `LICENSE`/`NOTICE` ⇒ **装机干跑 52 of 52**（比 45 多的两项就是它俩，12-10 起再 +5 条 = 3 条「单元引用的 `current/…` 路径在落位树里」+ 2 条「根目录运行期状态白名单」，见 §11.1）。
- 卸载覆盖（干跑逐条断言）：文件不在、unit 不在、recmgr 清掉（`tools/build/install-dryrun.js:294-304`）。
- **只能上车确认的一条**：卸载后 `nft list chain ip filter input` 里我们的放行规则**应当不在**
  （它由 `ExecStop=… fw.sh remove` 清理；若还在，说明卸载时 unit 没被 stop）。

## 7. 单元进无线模式：**第 94 轮发现、第 95-96 轮已解决**（本节留作记录）

> ⚠️ **标题与首段是"当时的问题"，已修好** ✗→✓：单元现在是
> `--serve --relisten --wireless --bluetooth "${HICAR7_BLUETOOTH}" …`（`EnvironmentFile=-/etc/default/hicar7-recv`
> 给了空默认值，文件不存在也能起 ✓）。下面保留当时的分析，因为**它解释了为什么单元里要有那几行** ✓。

`systemd/hicar7-recv.service` 的 `ExecStart` 当时是：

```
/var/opt/hicar7-recv/current/hicar7-recv --serve --relisten --identity … --trust … --port 41000
```

**没有 `--wireless`、没有 `--bluetooth`、没有 `--pin`** ⇒ 照当时那版装到车上，服务只会跑有线路径，无线永远不会被触发。
而控制通道的 op 只有 `stop` / `status` / `input` / `start`（应用另发 `frameShown`），**没有运行时配对入口**。

| 要补的 | 状态 | 说明 |
|---|---|---|
| **连接码的来源** | ✅ **第 95 轮已解决** | `--wireless` 且未给 `--pin` 时，**服务自己生成** 6 位码（`nearby/pairing_code.*`）：写进二维码、随 `status.pin` 下发、应用用既有连接码机制上屏；码**不打日志**。缺 `--bluetooth` 时**明确说明并退回有线**（不再退出 2，避免装错就空转） |
| 单元命令行 | ✅ **第 96 轮已解决** | 单元改为 `--wireless --bluetooth "${HICAR7_BLUETOOTH}"`，并用 `EnvironmentFile=-/etc/default/hicar7-recv` + `Environment=HICAR7_BLUETOOTH=`（**给了空默认值**，所以变量一定会展开；文件不存在也能起）。地址由**安装方**写进 `/etc/default/hicar7-recv`：`HICAR7_BLUETOOTH=AA:BB:CC:DD:EE:FF` |

**现状（第 96 轮后）**：单元已能进无线模式；地址缺失/为空/写错（含 systemd 变量没展开这种写法）都会**明确说明并退回有线**，不会空转也不会抛异常。
⇒ **离车可做的软件工作到此全部做完**，只等车上验证。

## 8. 交付体检基线（2026-11-30）

```sh
wsl -d Ubuntu-22.04 -- bash -lc 'sh tools/build/isolated.sh'                     # C++ 25106 checks / 686 用例
wsl -d Ubuntu-22.04 -- bash -lc 'node tools/app/run-tests.js'                     # 应用
wsl -d Ubuntu-22.04 -- bash -lc 'node tools/app/check-qr-display.js'              # 二维码位图
wsl -d Ubuntu-22.04 -- bash -lc 'node tools/app/check-pairing-status.js <身份>'    # 配对载荷
wsl -d Ubuntu-22.04 -- bash -lc 'node tools/app/check-identity.js <身份>'          # 身份文件
wsl -d Ubuntu-22.04 -- bash -lc 'node tools/app/check-wifi-codes.js'               # 起网短码三处一致（native ↔ 应用 ↔ 文档）
wsl -d Ubuntu-22.04 -- bash -lc 'cd apps/hicar7_app && node tools/test_rhmi.js'    # RHMI
wsl -d Ubuntu-22.04 -- bash -lc 'node tools/build/install-dryrun.js'               # 装机 + 卸载
wsl -d Ubuntu-22.04 -- bash -lc 'node tools/build/app-link-dryrun.js'              # 应用链接
node tools/pack/validate-catalog.js                                                # 产物 ↔ catalog
wsl -d Ubuntu-22.04 -- bash -lc 'sh tools/car/preflight-wireless.sh <身份> <蓝牙地址> 123456 lo HiCar-1 12345678 2412 192.168.66.1'
```

| 项 | 基线 |
|---|---|
| C++ | **25106 checks / 686 用例 / 316 向量 / 0 失败 / 0 诊断** |
| 应用 / 二维码 / 配对 / 身份 | 457 checks·0 失败 / 14 of 14 / 7 of 7 / OK |
| RHMI | **219 checks pass**（1 state、6 ids、37 locales） |
| 装机干跑 / 链接干跑 | OK（52 of 52）/ OK（13 of 13） |
| 无线预检 | **33 of 33 OK**（离车侧；车机上 **34 of 34**：机器上有 `connmanctl` 时会多一项"tether 当前状态"）。含四份一致性自检（第 7 节）、"起网失败⇒转有线不空转"（第 8 节）、`--selftest`（第 9 节）、自动重连连接码稳定（第 10 节）、有线筛选只在显式 `--local-ip` 时开（第 11 节）、`fw.sh` 坏端口立刻失败 + 失败会认输（第 12 节）、快照落盘完整 + 对照判据（第 13 节）、**探针含蓝牙线索/装机版本两段 + 试验脚本默认空跑且真跑有 trap 收网**（第 14 节）；各自只占预检里**一行**（括号里的数字是它们**内部**项数）|
| 起网短码一致性 | **5 checks / 0 failures**（native ↔ 应用 ↔ 文档）|
| 只读探针 | 语法 OK（含 6b CarPlay 占用节）；非 BMW 环境如实报阻塞 |
| catalog ↔ 产物 | OK（app **127,718 B**、tool **940,775 B**） |
| 上游 | `mgu-store` **0 改动**、`OpenHC` **0 改动** |

> 本节的数字是**当前基线**。其它文档里"本切片实测 N checks"是**当时的**历史记录，**不要据此判断现状**。

## 9. ⚠️ 硬约束：**不能破坏原生无线 CarPlay**（第 97 轮加入护栏）

车机有原生 `carplay.service`（M0 实测；`recmgr` 白名单里 `carplay`、`aapd` 旁写着"不要碰"）。
无线 CarPlay 与我们的无线 HiCar **都要车机开 AP**，而车机只有**一块 Wi-Fi 芯片** ⇒ **两者不能同时跑**。

`net/wifi_radio_guard.{h,cpp}` 在**碰网卡前**（`WifiNetworkPlatform::start()`）过闸，规则顺序固定，
命中即拒绝并给确切原因，**拒绝时绝不拉起 hostapd**：

| 顺序 | 命中条件 | 拒绝理由 |
|---|---|---|
| 1 | 网卡不存在/没指定 | 网卡不存在 |
| 2 | **桥的成员**（`/sys/class/net/<if>/brport`） | 车机 Wi-Fi 栈在用，会拆掉原生联网 |
| 3 | **当前默认上行** | 会把车机自己的网弄断 |
| 4 | **`p2p-*` 原生 P2P 组接口**（车上实测有 `p2p-wlan0-0/1`） | 属于车机 Wi-Fi 栈，默认不碰（要用 DIRECT 模式须显式放开并确认 CarPlay 不用）|
| 5 | **已有别的 hostapd 在跑** | 可能是原生 CarPlay 热点，不抢 |
| 6 | **有 carplay 进程** | 不能共用一块无线电 |
| 7 | 网段与上行**撞车** | 会抢路由，请换网段 |

**两处触发点（第 98-99 轮）**：① **服务启动时**（配置面齐了就检）——这样"Wi-Fi 被 CarPlay 占着"在**手机来之前**就说明并退回有线，
运维不用等手机连上才知道；② 手机请求热点时（`WifiNetworkPlatform::start()`，防御性再检一遍）。
启动被拒时日志是 `无线起网被护栏拒绝（<短码>）：<中文原因>；本次退回有线路径`。

判据全是只读事实（`/proc/net/route`、`/sys/class/net/*/brport`、`/proc/*/comm`）且**可注入** ⇒
`test_wifi_radio_guard.cpp` 8 例 + `test_wifi_network_platform.cpp` 2 例（拒绝不拉起 / 允许才起）。
`probe-readonly.sh` 的 **6b 节**先让你看清占用。**产品口径**：无线 HiCar 与无线 CarPlay **互斥**；
要同时用只能走有线（USB），或确认 CarPlay 不在用时再开我们的热点。

**上车前先问一句**（第 102 轮加的只读诊断，**不起服务、不需要身份文件**）：

```sh
/var/opt/hicar7-recv/current/hicar7-recv --check-radio --wifi-interface <网卡> --wifi-local-ip <车机IP>
# 退出码 0 = 可以开热点；3 = 被护栏拒绝（打印中文原因 + 短码）
```
它与服务**共用同一份护栏逻辑**，所以不会出现"诊断说行、服务却拒绝"；`probe-readonly.sh` 的 6b 节也会调它。

**受阻原因也会上屏**（第 98 轮）：服务把失败原因归成短 ASCII 码放进 `status.wirelessErrorCode`，
应用用既有状态提示位图显示（屏幕字体只有 ASCII，**详细中文原因在 journal**）：

| 短码 | 含义 | 归因规则（`net::wifi_start_error_code`） |
|---|---|---|
| `WIFI BUSY` | 无线电被别人占着 | 原因里含 桥/默认上行/hostapd/**carplay**（注意小写！） |
| `WIFI SUBNET` | 网段与上行撞车 | 含"撞车" |
| `WIFI IFACE` | 网卡不存在/没指定 | 含"网卡不存在"或"没指定" |
| `WIFI CONFIG` | 参数不合法 | 含 网络名/密码/频率/端口 |
| `WIFI FAILED` | 其它 | 兜底 |

（写这段时被自己的用例抓到一次真错：映射只匹配了 `CarPlay`，而护栏文案是小写 `carplay` ⇒ 真实场景会归错类。已修。）

**这道一致性现在是自动守着的**（第 100 轮）：
- C++ 侧 `every_guard_refusal_is_recognized_by_the_code_mapping` 把**护栏真实产出的拒绝原因**喂给映射，逐条断言"不得落到兜底码 `WIFI FAILED`、且等于预期短码" ⇒ **加了新护栏规则却忘了同步映射，会在离车构建时立刻失败**；
- `tools/app/check-wifi-codes.js` 核对**三处一致**：native 的短码集合 == 应用的 `WIFI_CODES`，且文档里提到的短码都必须真实存在（退出码即结论）。
- `tools/app/check-wireless-status.js` 核对**无线三态一致**（第 112 轮）：`serve.cpp` 真的发 `status.wirelessMode`（`wired`/`wireless`/`takeover`）与 `status.wirelessBackend`（`hostapd`/`connmanctl`/`busctl`），应用真的读它们、只认服务端会发的取值、**短码优先于三态文案**、且后端名会拼进状态文本（退出码即结论）。
- `tools/app/check-app-manifest.js` 把 `apps/hicar7_app/mgu-app.json` 与**上游权威实例**（`src/mgu-store/apps/robertn_store/mgu-app.json`，Store 自己那份、一定能装上车）对照（第 121 轮，**13 项**）：顶层字段不许自造 ✓、必填字段齐全 ✓、`schema` 一致（1）✓、`tree` 指向**已存在目录且里面有 `package.json`** ✓、`modules[]` 每个路径都存在 ✓、`sdk[]` 每一项都在上游出现过 ✓、`id` 与目录名一致且 `version` 形如 `x.y.z` ✓。
  **同时记录一条"别照着改错"的判据**：上游 `deploy/test/run.js` 里 `robertn_demo` 的 `tree` 写成 `<id>@<version>`，那只是它造**源码包**的暂存目录名 —— `tree` 是**包内**目录名，`"package"` 与 `<id>@<version>` 都合法 ✓（Store 自己的清单就用 `"package"` ✓）。
- `tools/pack/check-repo-layout.js` 守住**发布布局**：上游发布器（`release/publish.js`）对 `dir:<路径>` 目标的定义是"**catalog.json、图标与产物并排**" ✓、catalog `schema` **1 或 2** 都接受 ✓、条目必须指名自己的产物且按 **size+sha256** 校验 ✓ ⇒ 检查 `schema∈{1,2}` ✓、条目字段齐全 ✓、**`artifact.url` 两种受支持形态二选一**（**就地文件名** → dir/U 盘/HTTPS 源；**文件名与 `name` 一致的 https 绝对 URL** → GitHub 仓库源 + Store 里选 Releases，2026-12-04 扩的）✓、产物在 `dist/` 且 size/sha256 与 catalog 一致 ✓、产物名不与 `catalog.json` 冲突 ✓。另有两个发布工具：`set-release-urls.js`（两种 url 形态互切）与 `stage-release.js`（备齐 Release 资产并逐项核对）✓。
  **发布成源时**：把 `dist/` 里的产物与 `catalog.json` 放进**同一个目录** ✓（否则拿任一边当源都会缺东西 ✗）。上游 `deploy/test/run.js` 里那个 `mgu-repo/local/catalog.json` 只是**它自己 U 盘目录**的名字 ✗，`local/` 不是必须的通道层 ✓。
- `tools/build/check-component-manifest.js` 守住**工具清单与产物**（第 122 轮，**22 项**）：字段只允许上游真实实例出现过的 ✓、内部引用（`files[].from`/`units[].from`/`enable[].unit`）自洽 ✓、包内 `component.json` **每文件带 sha256** 且**不残留 `from`** ✓、清单列的文件在归档 `files/<path>`、unit 在 `units/<name>` ✓。

## 10. 首次上车只读核对（2026-11-30，真车实测）

连接方式：ENET，`root@<车机IP>`，密钥 `<密钥路径>\data\enrollments\<VIN>\id_rsa`，
临时 known_hosts（`%TEMP%\hicar7-verify\known_hosts`，**没有改永久信任**）。
探针从 stdin 直接喂给车机 `sh`（`ssh … 'sh -s' < tools/car/probe-readonly.sh`），**不落任何文件**；
完整输出存在 `C:\Users\<本机用户目录>\.config\hicar7\probe-20261130.out`（仓库外）。

| 项 | 实测 | 结论 |
|---|---|---|
| 环境 | `Linux mgu 4.14.198-apl`、`BMW MGU P18_23w40.4-1-4`、node `v8.16.2` | 与 M0 一致 ✓ |
| 我们的组件 | `hicar7-recv.service` **不存在** | **尚未安装**（阶段 2 待授权）|
| 防火墙 | input 链 `policy accept` + `iifname "wlan_bridge"` 白名单 + 尾部若干 drop/`jump logblocked`；**没有 41000** | 规则随组件安装 ✓ 预期 |
| VA-API | `libva.so.1` ✓、`/dev/dri/renderD128` ✓、`/usr/lib/dri/` 里 **i965 与 iHD 都在**；**`/usr/include/va/` 为空** | 硬解可行；**车上无头文件**（我们自带结构体定义是必需的）|
| 音频 | 声卡 `aplmgu`；`pcmC0D0p/1p/2c/3c`；ALSA 插件 `libasound_module_{pcm,rate}_smartx.so` | 与 M0 一致 ✓ |
| 无线 | **`hostapd` 不存在** ✗；`wpa_supplicant`+`connmand` active；`wlan0` **dormant**；`p2p-wlan0-0/1`、`vlan67` 是 **`wlan_bridge` 成员** | **没有空闲 Wi-Fi 接口** ⇒ "车机开 AP"的无线路线在本车**实际不可用** |
| CarPlay | **`carplay.service` active** | 原生无线 CarPlay 正占无线电；护栏会拒绝我们开热点 ✓（设计被真车验证）|
| 上行 | 默认路由走 `vlan77`（<车机上行网段> 后端 VLAN），**不是 Wi-Fi** | 早前"上行也是 Wi-Fi"的担心不成立 |
| 探针自身 | 修掉一个 bug（`say()` 返回非零导致 `ok … \|\| bad …` 两个都打印）| 阻塞项从 3 → 2（41000 未放行=预期；**hostapd 缺失=真阻断**）|

**需要你（车主）决定的一件事**：无线路线怎么走（见 `docs/wireless-session.md` 的"真车复核"节）——
(a) 改造为经 `wpa_supplicant`/`connman` D-Bus 建 AP（工作量大，且仍需独占同一块无线电，与 CarPlay 互斥）；
(b) **走有线 USB**（不碰 Wi-Fi，与 CarPlay 共存；代码路径已存在，只是还没上车实测）；
(c) 外接一块独立 Wi-Fi 网卡（硬件）。
在决定前，护栏保证我们**不会**去抢无线电（会说明并退回有线）。

**另一处待确认**：本次观察到的 SSH 主机密钥（ED25519 `SHA256:<主机密钥指纹>`）与工具链登记值
（`boqf5v7X…`）、M0 记录值（`LorKJkMx…`）**都不同**；请确认是否同一台车/是否重新登记过（我只写了临时 known_hosts，未改永久信任）。

## 11. 2026-12-10 完整性审计与修复（tool/app 升 **0.1.2**）

> 一次"检查项目完整性"的审计（只读取证 + 在上游全量历史上核对 + 用上游真安装器在假根里实测）。
> 结论：离车门禁当时**全绿**，但存在 3 处**只有装到车上才会暴露**的缺口 —— 全部已修，并各自补了门禁。
> 台账见 `docs/porting-notes.md`（最后几行）。

### 11.1 缺口 1：单元 `--identity` 指向了**工具根目录**（必然 ENOENT）✗→✓

- **实证**（用上游真安装器、`MGU_DEPLOY_FAKE_ROOT=1` 在我们自己的产物上跑 `install`）：
  ```
  ==== /var/opt/hicar7-recv ====
  current -> versions/0.1.2
  versions/0.1.2/{hicar7-recv, check.sh, fw.sh, openhc-identity.json, …}
  unit --identity path (/var/opt/hicar7-recv/openhc-identity.json) exists? false   ← 车机上服务会 ENOENT
  current/openhc-identity.json exists? true
  ```
  依据：`src/mgu-store/deploy/unit/mgu-deploy.js` 的 `installTool`/`placeVersion` 把 `files[]` 逐个放进
  `versions/<版本>/`（`deploy/README.md:437` 同述），根目录下只有 `current` 这一个软链。
- **旧门禁为什么没拦住**：`tools/build/install-dryrun.js` 当时**只按 `current/` 查文件在不在**，
  **从不检查单元真的会去哪个路径找** ⇒ "干跑证明文件在 `current/` 下"完全掩盖了"单元根本不去 `current/` 找" ✗。
- **修法**：单元 → `--identity /var/opt/hicar7-recv/current/openhc-identity.json`；`serve.h:21` 默认值、
  `main.cpp` 用法文本、以及 6 份文档（README / on-car-runbook / runbook-mgu / serve / m0-probe-guide / publishing）同步。
  `--trust` / `--pin-file` **保持根目录** ✓ —— 它们是**运行期自己创建**的可写状态（不是随包文件），工具根目录一定存在。
- **新门禁**（`install-dryrun`，install 后）：从**装上去的 unit** 里抠出每条 `/var/opt/<id>/…` 路径，逐条对照落位树：
  ① `current/…` 必须存在；② 根目录下的**随包文件** = 直接 FAIL（正是本 bug 的形态）；③ 根目录下的其它路径
  只允许白名单（`trust.bin` / `pin`，各写明理由）。**反向验证**：修之前跑 → `FAIL … openhc-identity.json`（50/52，装的是当时那份 0.1.1 包）。

### 11.2 缺口 2：缺 `package/permissions.json`（与 `manifest.json` 同一类）✗→✓

- 真应用树里都有它：`src/mgu-store/apps/robertn_store/package/permissions.json` 与
  `src/idrive-apps/apps/robertn_waze_cluster/package/permissions.json` —— 两份**逐字节相同**（sha256 `257629fa…`）。
- **它会被校验**：`src/mgu-store/tools/oap_link.js:822-824`「MainApp's aclManager.js reads both tables of an
  app's permissions.json **and fails the install when either is missing**」；`deploy/README.md:518`、
  `deploy/CHANGELOG.md:431` 也把它列进"装之前必须补齐"。
- **而这条路上没人替我们补**：`completePermissions()` 只在 ① module 模式（`oap_link.js:970`）与
  ② **iDrive 8**（`mgu-deploy.js:6680`）被调用；我们是 **ID7 + build:unit** ⇒ `validateSource → prepare:'build'`
  （`mgu-deploy.js:3106-3112, 3226-3244`）→ `oap_link.js:749-750` **只补 certification 与剔除本机没有的接口** ✗。
- **修法**：把参照 app 那份**逐字节**复制进来（`apps/hicar7_app/package/permissions.json`，3,115 B，LF）+
  **加进 `files[]`**（`oap_pack.js:29-33` 只打包 `files[]` 点名的东西 ⇒ 文件在但没列 = 静默不随包 ✗）。
- **新门禁**：`tools/app/check-app-manifest.js` 21→**29 checks**：`permissions.json` 在 / `files[]` 列了 / 可解析 /
  有 `masterAccessTable` / 有 `masterRegistrationTable` / **与参照 app 的那份一致** / `npm-shrinkwrap.json` 与
  `rhmiData/application.json` 的 version 也与 `mgu-app.json` 一致（清掉 0.1.0 的历史漂移）。

### 11.3 缺口 3：装完不启动（静默）+ 无线静态配置没人建 ✗→✓

- 我们的 `component.json` 没有 `restart` 键，且**新工具的单元要等 `recmgr` 在开机时读到条目才起**
  （`mgu-deploy.js` 的 `applyRestarts`/`recmgrLoaded`）⇒ 装完那一刻 `systemctl status` 是 `inactive` **属预期**，
  但旧 runbook §1 直接写"服务起来了 = `active (running)`" ⇒ 会把预期当故障、也可能反过来把真故障当预期 ✓。
  **修法**：runbook §1 与判据表都写明"**装完必须重启一次车机**再查"（README 装机步骤也加了这一步）。
- `/etc/default/hicar7-recv`（无线唯一入口）此前**没有任何工具或 README 步骤去创建**（`grep` 全仓为空 ✗）：
  不写它就一定走有线（安全默认 ✓），但**无线永远不会被触发** ✗。**修法**：README 装机步骤加第 6 步；
  `probe-readonly.sh` 新增 **2b 段**（只读：文件在不在 / `HICAR7_BLUETOOTH` 是否合法），**2 段**加一条
  "`current/openhc-identity.json` 真的在"。**2b 段是 `warn` 不 `bad`**（不写它只是不做无线，不是装不上 ✓）。

### 11.4 更正 3 处文档错结论（不涉及行为）

| 旧说法 | 实际（在上游**全量**历史里核过） |
|---|---|
| "上游在 **mgu-render 0.6.29** 才加 `mguProvides: renderer`，更旧会被 Store 拒绝" ✗ | `native/mgu-render/component.json` 从**仓库第一个提交**（`e9da2bd`，`0.3.0`，2026-10-27）就有 `mguProvides: "renderer"`，0.6.12/0.6.25/0.6.26 全都有 ✓。当初引的 `37702a8` 只是**浅克隆**里该文件首次出现的位置 ✗。配套的**安装端**支持是 **mgu-deploy/mgu-updater 0.4.0**（`deploy/CHANGELOG.md`），实车 0.8.36 ✓。⇒ **渲染器不需要为"能力声明"升级**；车机 0.6.26 已满足我们**功能**门槛（NV12 ≥0.6.24 / touch_area ≥0.6.25 / 多指 ≥0.6.21 / grab 部件 ≥0.6.22 / `alive()` ≥0.6.26）✓，且我们 vendored 的 `mgu_render_client.js` 与 0.6.26 版**逐字节相同**（`56aa80be…`）✓ |
| `mgu-repo.json` 的 app `requires` 还写着 `hicar7-recv 0.1.0`，且**没有任何门禁**盯它 ✗ | 已升 **0.1.2**；并**新增专门门禁** `tools/pack/check-repo-manifest.js`（6 checks，已挂进总闸）：① 可解析 ② `schema === 1` ③ `components[]` 非空 ④ 每条目的 `id`/`version` 与它自己那份清单（`component.json` / `mgu-app.json`）一致 ⑤ app 的 `requires` 对我们的组件**必须相等**（对 `mgu-deploy` 这类系统组件只比 semver）⑥ tool 的 `service` 块 ↔ 随包 unit 的 `User`/`RuntimeDirectory`/`WantedBy`/`exec` 及 **`After=` 两向集合相等**（单向比较被我自己的反向验证抓出过假绿 ✗，见 `porting-notes.md` 第 204 行） |
| `docs/target-build.md` 的 NEEDED 列表（旧构建日志）**缺 `libm.so.6`** | 当前产物实测 NEEDED = `libm / libc / ld-linux / libpthread / libdl`（`tools/target-build/verify-elf.sh`）；`libm` 随 glibc 2.27 走，属低风险，但**车机上没有只读证据**（M0 没探共享库清单）⇒ 已加进文档并在 `probe-readonly.sh` 的加载器段一并列出 ✓ |

### 11.5 本轮验证（全部实跑）

| 项 | 结果 |
|---|---|
| `node tools/app/check-app-manifest.js` | **29 checks / 0 failures** ✓ |
| `node tools/build/install-dryrun.js`（WSL） | **52 of 52** ✓（新增 **5** 条断言：3 条 `current/…` 落位 + 2 条运行期状态白名单）|
| `node tools/pack/check-repo-manifest.js` | **6 checks / 0 failures** ✓（另跑 5 个反向用例，全部按预期变红）|
| `node tools/docs/check-doc-consistency.js` | **29 checks / 0 failures** ✓ |
| `sh tools/build/preflight-release.sh` | **`全部就绪 ✓` / 退出码 0** ✓ |
| 假根实测"装完能不能起" | 见下（实测，不是推断）|

**假根实测"装完能不能起"**（`HICAR7_KEEP_DRYRUN=1` 保留假根，再用**单元里那条路径**把服务起一次）：

```
/var/opt/hicar7-recv/            →  current -> versions/0.1.2        （根目录只有软链）
/var/opt/hicar7-recv/current/    →  hicar7-recv, check.sh, fw.sh, openhc-identity.json(0600), …
根目录 openhc-identity.json 存在?  NO

① --identity current/openhc-identity.json（单元现在写的）→ 过了身份加载，继续起监听（rc=3 = 假根没 chroot，停在与身份无关的 /run bind）
② --identity 根目录/openhc-identity.json（旧写法）      → `读不到身份文件：… No such file or directory`，rc=**2**
```

⇒ 旧写法在**真车上就是**"退出 2 + `Restart=always` 反复重启"，现在这条路已经不存在了 ✓。

### 11.6 2026-12-10 后续复核：又清掉 5 处"文档说反了 / 假证据" ✗→✓

> 起因：车主问"目前还有明显 bug 缺陷吗"。离车**代码**这一轮只动了一处**文案**（`main.cpp` 的头部注释与无参兜底那句话，
> 旧句写着 `protocol service not implemented yet (M2); idling` ✗ —— 会让人以为服务还是骨架），其余全是**文档**修正。
> 每一条都是"照它去做会做错"的那种：

| # | 旧文档说法 ✗ | 实际（本轮实测） | 文件 |
|---|---|---|---|
| 1 | `packaging.md` §2 的原始输出抄的是 `97bfbe69…`、文件清单是 223,608 B 的旧二进制 ✗ | 那个 hash 是**仓库里 `tools/pack/out/hicar7-recv@0.1.0.tgz` 旧包**的；已重跑上游打包器抄**真实**输出（`2ef7458e…` / 10 个成员含 `units/` 与 `files/openhc-identity.json` ✓） | `packaging.md` §2 |
| 2 | `packaging.md` 开头"**现在不要把 hicar7-recv 装到车上**（服务只是骨架）" ✗ | 服务早就有 `--serve`（协议/媒体/输入/音频/无线）；**当前门槛是"没在真车验收"**，不是"没功能" ✓ | `packaging.md` 开头 |
| 3 | `packaging.md` §4 的"还缺什么"有 6 项其实**早就补齐**（`uiDescriptions` / `texts` / `units[]` / `catalog` / `shrinkwrap` / 服务真功能）✗；§6.3 又说"UI 描述未产出" ✗ | 逐条按磁盘实测改成状态列；只剩"实机确认 `insertionStateId`"真开着 ✓ | `packaging.md` §4、§6.3 |
| 4 | `packaging.md` §5.1 落位摘要写"enable 到 `multi-user.target.wants`" ✗ | 假根实测：两个 unit 都在 **`oapcontroller.service.wants/`**（`multi-user.target.wants` 里只有上游自己的 `mgu-deploy-safe-mode.service`）✓ | `packaging.md` §6.1b |
| 5 | `handoff.md` §2 还挂着"`serve --wireless` 入口**待做**"的整段接线草图 ✗；§7 标题"单元进不了无线模式（**还差一件事**）"✗ | 第 76–96 轮就做完了（`serve.cpp` 会话循环 + 单元已带 `--wireless`）；已删草图、改写标题为"已解决（留作记录）" ✓；顺带把 §3 的旧尺寸表（`1,539,840`/`690,884`/`63,941`）换成实测值 ✓ | `handoff.md` §2/§3/§7 |
| 6 | `app-shell.md` §6 说"界面只有生命周期骨架 / 服务侧 socket 未实现 / UI 描述待 M7 产出" ✗；`service-smoke.md` §5 说"下一步：把默认模式改成跑 `ReceiverSession`" ✗ | 三者都已完成（应用 457 checks、`app_link` + `src/session/` 编排器、`gen_rhmi.js` 生成 + 219 checks）；已加状态列/改成历史记录 ✓ | `app-shell.md` §6、`service-smoke.md` §5 |
| 7 | `architecture-design.md` 三处仍建议"**mgu-render 升到 ≥0.6.29**" ✗ | 车机 **0.6.26** 已满足全部功能门槛；那是浅克隆误读。三处（含风险表 R13）已更正，R13 直接标**已关闭** ✓ | `architecture-design.md` |

**顺带**：`main.cpp` 头部注释与无参兜底文案改写（`--help` 也已改成列出 `--serve/--check-radio` 等真实模式）⇒ **重建二进制**
（**2,116,496 B**，`file` 报 stripped，解释器 `/lib/ld-linux-x86-64.so.2`，MAX_GLIBC=GLIBC_2.25）⇒ **重打包** 并 `sync-catalog`：
tool **940,775 B** `2ef7458e…`、app **127,718 B** `9599c06b…`；`validate-catalog` **OK** ✓、文档一致 **29/0** ✓、行尾 **488/0** ✓、总闸 **退出码 0** ✓。

**这一节的教训（与本仓库既有教训同源）**：**干跑覆盖谁，就只能证明谁** ✗ —— 旧的 `install-dryrun` 覆盖了
"文件落在 `current/` 下"，却**没有覆盖"单元是否去 `current/` 找"**；两条都绿才叫绿。
**文档也一样**：**文档写的和代码做的是两件事，只有门禁覆盖到的部分才真的被守住** ✓ —— 本轮 §11.6 那 7 条过期/假证据，
`check-doc-consistency.js` 一条都拦不住（它只查禁用词与几处计数/尺寸）⇒ 过期的"施工计划"会一直被当成"待做清单" ✗。
