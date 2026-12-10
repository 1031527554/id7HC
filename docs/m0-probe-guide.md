# M0 只读探测指南

> **上车第一步（不动车辆状态，先确认"移植在这台机器上还对不对"）**
>
> ```sh
> # ① 离车构建（Windows 侧）：WSL 里跑 native/hicar7-recv/build-service-zig.sh 得到 hicar7-recv
> # ② 传到车机（例如 /tmp），然后：
> /tmp/hicar7-recv --selfcheck      # 25 项公开向量自检，退出码 0 = 通过
> /tmp/hicar7-recv --selftest       # 协议核心轻量自检
> /tmp/hicar7-recv --smoke-video /dev/shm/mgu-video-hicar7 1280 720 300   # 合成帧写帧文件（配合 app 出画面）
> ```
>
> 装好工具与身份文件后，正式模式（离车侧已验证到"服务真的跑起编排器"这一步）：
>
> ```sh
> /var/opt/hicar7-recv/current/hicar7-recv --serve --identity /var/opt/hicar7-recv/current/openhc-identity.json \
>     --port 41000 --capture /tmp/hicar7-capture.h264
> ```
>
> `--capture` 落盘的码流用 `ffmpeg -v error -i /tmp/hicar7-capture.h264 -f null -` 验（M3 出口判据之一）。

## 探测脚本新加的两节（都是**只读查询**，不改任何状态）

| 节 | 回答什么问题 | 为什么必须上车跑一次 |
|---|---|---|
| **§5b 硬解能力实测** | `vainfo` 能列出哪些 profile、`/dev/dri` 与 `libva` 版本、是否有 `gst-inspect-1.0` | 「有没有硬解」直接决定 M3 是真解码器还是必须软件解码/外部进程——这是唯一无法离车推断的结论 |
| **§7b 音频占用与权限** | 谁占着 `/dev/snd/*`（`fuser`）、`aplay -l` 能看到哪些设备、PulseAudio socket 在哪（`XDG_RUNTIME_DIR`） | M6 的三条候选路线（PulseAudio / 直写 ALSA / 私有）**只能由占用情况与权限决定**；且这些命令都不播放、不调音量、不启停服务 |
| **§9c 蓝牙广播地址与 LE 隐私** | `btmgmt info`（当前设置里有没有 privacy）、`hciconfig -a`、BlueZ 适配器地址与 Powered | **这是无线回连的成败点**：协议要求广播用**公共地址**（手机拿"发送地址 + 车型编号"算车机 ID 查信任表）；若系统开了 **LE 隐私**（随机地址），手机会去寻呼一个不存在的地址 → **必然超时，且应用侧改不了**。全是只读查询，不开关广播 |
>
> 自检**不连手机、不写车辆配置**；它覆盖 common（CRC/EA/JSON/UTF-8/Base64）、crypto（SHA-256/HMAC/HKDF/AES-GCM/MODP/X25519/Ed25519）、nearby（carInfo/TLV/帧/消息）、dmsdp（会话帧）、media（帧文件写读）。任何一项 FAIL 都说明这台机器的环境与开发机不同（glibc/字节序/文件系统），**先解决它再谈连手机**。
（HiCar-on-MGU 决策门）

本指南配套 [`../tools/m0-probe.sh`](../tools/m0-probe.sh)（v2）。设计文档里 M0 是唯一的决策门：
在跑它之前，"无线从哪来、音频走哪条、视频怎么解、有线可不可行"都只是待证假设。

- **严格只读**：脚本不写车机文件、不启停服务、不改网络、不动 `carplay`/`aapd`/`oapcontroller`；不含任何有状态命令（不扫描 Wi-Fi、不 `p2p_find`、不 `modprobe`，只做 `modprobe -n` 干跑）。
- **前置**：车辆静止、稳定供电；root SSH 已可用（你已确认）；一次会话约 5–10 分钟。
- **隐私**：输出可能含主机名/MAC/序列号。按 mgu-setup 技能要求，日志与设备标识不要进公开仓库；车机 `/tmp` 下的中间文件用完删除。

---

## 1. 运行方式

### 方式 A（推荐，不往车机放任何文件）

用你已有的 root 私钥，把脚本从标准输入送进车机执行，stdout 直接落到本地文件：

```powershell
# Windows PowerShell，在本仓库根目录执行
$key = "$HOME\.ssh\mgu_root_key"      # 你的 root 私钥
$hu  = "172.16.222.97"                 # 车机地址：车机热点默认地址，或 ENET 下的实际地址
Get-Content .\tools\m0-probe.sh -Raw | ssh -i $key -o StrictHostKeyChecking=accept-new root@$hu 'sh -s' > .\m0-evidence.txt 2>&1
```

```sh
# macOS / Linux
ssh -i ~/.ssh/mgu_root_key root@172.16.222.97 'sh -s' < tools/m0-probe.sh > m0-evidence.txt 2>&1
```

### 方式 B（用 mgu-store 自己的连接通道）

```sh
cd <mgu-store checkout>
node deploy/hu connect --host 172.16.222.97 --identity ~/.ssh/mgu_root_key --hold 900
# 会话建立后，把 tools/m0-probe.sh 的内容整段粘贴进去
```

> 说明：mgu-store 的 AGENTS.md 要求"给车主的安装动作必须走 Store UI"，那是对**安装/更新**的规则；
> 本指南是一次**车主自己发起的只读诊断**，与 mgu-setup 技能的"只读诊断可直接检查"一致。
> 无论哪种方式，本次探测都不改变车机状态。

### 采集后自检

```sh
grep -c '^=====' m0-evidence.txt                                  # 应为 14 个分节（0–12 + 9b）
grep -n 'command failed or unsupported' m0-evidence.txt | head     # 列出本机不支持的命令，属正常
```

### 需要你人工确认的两件事（脚本探不到）

在车里（或下次上车时）看一眼，把结果填进 §3 模板：

1. **iDrive 菜单里有没有可打开的 Wi-Fi 热点**：菜单路径、是否显示 SSID/密码/频段、是否要求数据套餐或已订阅（`ConnectedDrive`/Wi-Fi 热点选项）。这决定 W1a 是否成立。
2. **车机蓝牙是否正常工作**：手机能不能正常连车机打电话（说明 BT 硬件与协议栈在工作）。第三方能否拿到 RFCOMM/SPP 服务端能力，仍以 §9b 的 D-Bus 探测为准。

---

## 2. 决策表：看完输出后要填的结论

| # | 问题 | 看哪节 | 判定依据 | 决定的路线 |
|---|---|---|---|---|
| 1 | 蓝牙栈能否被第三方使用 | §8 | 有 `bluez`/`btmgmt`/`hciattach` 等工具或 HCI 节点、且未被厂商守护独占 | **W1/W4 的蓝牙控制通道** |
| 2 | USB BT dongle 是否可行 | §8 + §9 | `/sys/module` 有 `btusb`/`bluetooth`，或 `/lib/modules/.../bluetooth` 有模块；`modprobe -n btusb` 干跑成功 | **W3 的蓝牙侧** |
| 3 | USB Wi-Fi dongle 是否可行 | §9 | `/lib/modules/.../net/wireless` 有模块、`cfg80211`/`mac80211` 干跑成功；`iw` 能列出新增 phy；`hostapd` 在 | **W3 的 Wi-Fi 侧（自建 AP/GO）** |
| 4 | **车机自带热点能否给 HiCar 用**；第三方能否自建 AP | §9 + §9b | `wlan_bridge` 有地址、`busctl` 能看到 `fi.w1.wpa_supplicant1`、nft 里热点接口存在；第三方自建 AP 预期**不可行**（芯片没有多余接口） | **W1a（首选）；W1b 排除** |
| 4b | 车机 supplicant / 蓝牙的 D-Bus 暴露 | §9b | `busctl --system list` 里有 `fi.w1.wpa_supplicant1`（Wi-Fi 已实证）、是否有 `org.bluez` | **W1a 的蓝牙一半能不能成立** |
| 5 | 音频输出走哪条 | §7 | `pactl list short sinks` 有可用 sink → PulseAudio；否则 `/dev/snd` + `libasound` → ALSA；只有私有痕迹 → 私有接口 | **M6 路线** |
| 6 | 麦克风是否可用 | §7 | `pactl list short sources` 或 `/proc/asound` 有 capture 设备 | **HiCar 语音是否可做** |
| 7 | H.264 硬解接口 | §5 | `libmfx`/`libva` + `/dev/dri/renderD*`；或 `libgst`/`libavcodec`；`vainfo` 可用 | **M3 视频上屏可行性** |
| 8 | 加密库够不够 | §6 | `libssl`/`libcrypto` 存在且有版本字符串（≥1.1.1 才有 X25519/Ed25519） | **§4.5 依赖策略（系统库 vs 自带 crypto）** |
| 9 | 有线数据面：TUN 有没有 | §3 | `/dev/net/tun` 存在 | **有线用内核栈；无则需用户态 TCP/IP（+10~20 人日）** |
| 10 | 有线：手机 USB 口能否被 claim | §9 | `lsusb -t` + `/sys/bus/usb/devices/*/driver` 的 driver 归属 | **有线是否可行** |
| 11 | 渲染器与触摸通路现状 | §4 | mgu-render 实际版本（NV12 ≥0.6.24、整屏触摸区 ≥0.6.25）；`/dev/shm/mgu-video-*`；nft 里 30567/30570 | **视频上屏是否需要先升级 renderer** |
| 12 | 输入来源 | §10 | `/dev/input` 是否存在；`/run/mgu-renderd/inputgate`；`FrontCCU` 痕迹 | **触摸/旋钮/方向盘按键可行性** |
| 13 | 运行时与工具链 | §2 | Node 版本、有无 JVM、Python、glibc | **构建与目标语言约束复核** |
| 14 | 基线信息 | §0/§1/§11 | 固件、systemd、已有工具、是否 pending restart | **基线记录与冲突排查** |

---

## 3. 结果记录模板（填好即成为 M0 验收证据）

```text
日期/时间：
车机：iDrive 7 / firmware：            Store：        mgu-render：
连接方式：ENET / 车机热点            会话方式：方式 A / 方式 B

结论（yes / no / unknown + 证据行号）
B1 车机蓝牙栈可用：        证据：
B2 USB BT dongle 可行：    证据：
B3 USB Wi-Fi dongle 可行： 证据：
N1 车机自带热点可用：      证据：          iDrive 菜单路径/是否要套餐/频段（人工）：
N2 第三方自建 AP/GO：      证据：（预期 no）
N3 车机 supplicant D-Bus： 证据：          org.bluez 是否存在：
A1 音频输出可用（路线）：  证据：
A2 麦克风可用：            证据：
V1 硬解可用（接口）：      证据：
V2 视频通道可用（版本）：  证据：
C1 加密库（名称/版本）：   证据：
U1 /dev/net/tun 存在：     证据：
U2 手机 USB 口可 claim：   证据：
I1 触摸可取回：            证据：
I2 方向盘按键事件源：      证据：
R1 运行时/工具链：         证据：

→ 据此选定：无线 W1a / W3 / W4（或"无线暂不可行"）/ 有线 L__ / 音频路线 __ / 视频路线 __
→ 需要先做的升级或采购：mgu-render ≥0.6.25 ? / USB BT·Wi-Fi dongle ? / 其他
```

---

## 4. 明确不做的事

- 不在本次探测里改任何设置、不装任何东西、不重启车机（安装与更新一律后续走 Store UI）。
- 不为"看到更多"运行会改变状态的东西：`wpa_cli p2p_find`、Wi-Fi 扫描、服务重启、`modprobe`（**加载**模块）、`mgu-deploy.js` 的任何非 `check`/`status --read-only` 子命令。
- 不把含设备标识的输出贴进公开渠道；不进公开仓库。

## 5. 探测之后

把 `m0-evidence.txt`（或填写好的 §3 模板）交给我，我会：

1. 按结果在 **A（车上跑协议栈）** 与 **B（伴随设备）** 之间给出建议，并把设计文档收窄成"选定路线 + 可测量出口判据"的实施版；
2. 或直接开始 M1（纯离车：`common` + `nearby` + 向量回归框架，不接触车辆）。
