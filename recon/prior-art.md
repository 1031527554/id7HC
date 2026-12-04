# MGU 投屏/外设先例调研（CarPlay / Android Auto / 原生服务 / HiCar）

> 目标车机：iDrive 7（MGU），firmware **P18_23w44.2**，已装 Store 0.9.27 / mgu-render 0.6.12 / mgu-deploy 0.8.3。
> 证据基线（本次 `git clone --depth 1` 到 `hicar-id7/src/`）：
> `idrive-apps`（robertnisipeanu）、`idrive7-apps`（cauliflowermossgrape）、`car-apps`（IterioDev）、`idrive7-system-monitor`（hexlay）。
> 只读参考：`hicar-id7/src/mgu-store`、`hicar-id7/src/OpenHC`（本次未改动）。
> 全文行号均为上述克隆仓库内的行号；标注 **UNKNOWN** 的为本次未取得证据的项。
> 说明：本环境的 `web_search` 本次不可用（provider 返回 402），第 4 节社区部分依赖仓库内已有的 `research/`、根目录调研文档与 `OpenHC` 仓库自带说明。

---

## 0. 一句话结论

MGU 上**没有任何第三方程序接管或复用「中控屏那一路 CarPlay/AA 视频」的先例**；已有先例全部是
**「借用原厂解码器 + 自己画到仪表/HUD」**或**「自己画一个悬浮/内嵌层到中控屏」**两类。
因此 HiCar 接收端的现实通路不是「复用 carplay 管线」，而是
**自建 Wayland 层（mgu-render 的视频通道）+ 自有 H.264 解码（MSDK/VAAPI）**，
外加一个「谁来做 HiCar 协议栈」的前置问题（MGU 自身不具备该协议栈，且电台/蓝牙/USB 都被原厂占用）。

---

## 1. 车机自带手机互联通路：CarPlay 与 Android Auto

### 1.1 组件身份与生命周期（有据）

| 项 | CarPlay | Android Auto |
|---|---|---|
| 主程序 | `/usr/bin/carplay` | `/usr/bin/aapd` |
| 运行 uid | `cia_13002` | `cia_13006` |
| 配置文件 | — | `/etc/aapd.conf`（JSON） |
| 已知 build | `22.28.3+gitr624+993efc1-r0.14`，3 484 912 B，build-id `5de62156…` | `22.39.3+gitrAUTOINC+d5a1db18c4-r0`（MGU P18_23w44.2-1-3），7 367 952 B，build-id `2dfb9881…` |

- uid 证据：`idrive-apps/native/waze-on-cluster/patch/PATCH.md:1714-1715`（`carplay runs as cia_13002 and aapd as cia_13006`）。
- carplay 版本/大小/SHA-256/build-id：`.../patch/PATCH.md:128`（build-id），`research/carplay-cluster-deepdive.md:41-45`（包版本与文件属性）。
- aapd 版本/build-id/大小/`aapd.conf` sha256：`.../patch/PATCH.md:1100-1115`。
- aapd 单元：`.../patch/PATCH.md:1377-1382`（`aapd.service`：`Type=simple`、`WatchdogSec=30`）。
- ⚠️ 两个服务的**异常终止会让整机重启**：CarPlay 收到 SIGTERM 会 dump core，任何非正常结束都会让车机断电重启，只有装了 `SuccessExitStatus=SIGKILL` 的 drop-in 后 SIGKILL 才算干净退出。
  证据：`.../patch/PATCH.md:1463`、`.../patch/PATCH.md:1771`，以及 README 的明文警告 `native/waze-on-cluster/README.md:84-85`
  （「**Never `systemctl stop` or `restart` carplay or aapd`**」）。同一条规则在自研服务上同样适用。
- drop-in 先例：`native/waze-on-cluster/systemd/carplay.service.d/50-waze-on-cluster.conf`、`.../aapd.service.d/50-waze-on-cluster.conf`、`.../var-opt-ro.service.d/50-waze-on-cluster.conf`。
  这说明**第三方组件给原厂服务加 drop-in 是被上游验证过的做法**，但仅限于「成功退出码」与「环境变量/LD_PRELOAD」这类**不改服务本体**的动作。

### 1.2 视频通路：**主屏**与**第二屏（仪表）是两路独立流**

- 关键事实：车载端把**仪表地图**作为 CarPlay 的**第二显示**（alternate display）单独协商与传输，
  第二路视频的接收地址是 Cinemo sink `avb://media_transport.avb_streaming.15?mime_type=video/H264`。
  证据：`native/waze-on-cluster/README.md:20-40`（四段管线）、`.../README.md:31-34`（AVB 流 15、额外接收者）、
  `research/carplay-cluster-deepdive.md:76-88`（sink URL ≤59 B @ `0x2a20b0`）。
- 编码/传输形态（真车抓包）：**RTP payload type 96，单 NAL + FU-A 分片**；解码用 **Intel Media SDK / VAAPI**，设备节点 `/dev/dri/renderD128`。
  证据：`research/carplay-cluster-deepdive.md:142-149`；ABI 存根：`native/waze-on-cluster/abi/libmfx.symbols`、`libva.symbols`、`libva-drm.symbols`、`libias_avb.symbols`。
- **整条流只有一个关键帧**：CarPlay 只在 `requestStream` 内部强制一次关键帧；错过开头的解码器永远同步不上，
  车机上没有任何机制回头去要关键帧。证据：`research/carplay-cluster-deepdive.md:151-157`。
- Android Auto 同构：**同一个 AVB stream 15**，aapd 声明给手机一块 cluster display，手机把 Google Maps 渲染成 1280×720 的流推回来。
  证据：`.../patch/PATCH.md:1059-1067`；裁剪参数 `src_crop`（AA 的地图在 1280×720 的**顶部 1280×564**）：`native/waze-on-cluster/README.md:183-184`。
- 上游把这条能力**默认关掉了**：`KI_KOMBI_VARIANT` 的转换跳转表把变体 7（`high_4_1`，测试车）映射到 `OTHER` → 过不了 accessory-feature 门，
  第二显示**从不被广告出去**。证据：`research/carplay-cluster-deepdive.md:8-14, 51-70`。
- 第二屏在协议层的形状（外部证据，用于判断盒子能力）：**独立 stream type 111 + 独立 display descriptor + 独立 TCP 端口**。
  证据：`调研-HiCar盒子中控不显示.md:54`、`调研-CarLife能否做第二画面.md:17`。

> ⚠️ 上表**没有**任何一条说明第三方程序可以直接读/画**主屏**那一路 CarPlay 画面。
> 上游改动只触及第二屏（`调研-HiCar盒子中控不显示.md:22`）；主屏 CarPlay 的合成/显示归属 **UNKNOWN**（见 §7 核对清单）。

### 1.3 屏幕 / 窗口层

- 合成器是 **winston**（Wayland），HMI（`HmiMain3D`）与各 app 的 ivi surface 由它合成。
  证据：`car-apps/tools/iteriodev-screencast/iteriodev-screencast.service`（`After=winston.service`、`XDG_RUNTIME_DIR=/run/wayland`、组 `mgu_wayland`）；
  `idrive7-apps/kit/renderd/README.md:8-13`（mgu-renderd 经 ivi surface 叠在 HMI 上）；
  `mgu-store/native/mgu-render/systemd/mgu-render.service`（`Environment=XDG_RUNTIME_DIR=/run/wayland`、`Group=mgu_wayland`、`ExecStartPre` 等 `/run/wayland/wayland-0`）。
- ivi 协议定义：`idrive7-apps/kit/renderd/protocol/ivi-application.xml`、`ivi-controller.xml`、`wayland-drm.xml`。
- **第三方「全屏层」先例已存在**：mgu-renderd 以 `full screen` 覆盖 1920×720 中 HMI 返回箭头列右侧的整块（`kit/renderd/README.md:55-69`），
  HMI 弹窗（选项/警告/来电）出现时让位（`.../README.md:70-73`）。
- **第三方「读取中控屏」先例也已存在**：Screen share 用原厂 `winston-grabber` 抓整块中控屏再编码成 H.264 推给浏览器，
  并以 `User=os_7011`（组 `mgu_wayland` + `video`(DRM)）运行。
  证据：`car-apps/tools/iteriodev-screencast/iteriodev-screencast.service`；`.../screencast.js:13`（`The stock winston-grabber grabs and encodes (Intel Media SDK)`）、
  `:27`（`/usr/bin/winston-grabber`）、`:30`（`h264_msdk(gop=10,...)`）、`:70`（`--screen=center --num-frames=1 -p jpeg_msdk(...)`）。

### 1.4 USB

- 车机的 **iPhone 媒体/USB 会话由原厂 media daemon 持有**；第三方要拿这个口必须「从 media daemon 手里抢」。
  证据：`mgu-store/native/mgu-uplink/README.md:39`（`iphone | … | usbfs: taken from the car's media daemon and paired`）、
  `:51-53`（`A USB device that a kernel driver or another process holds is left alone, except an iPhone, which the uplink takes from the media daemon`）。
- 即：**USB 口不是空闲资源**；插着手机时它是 CarPlay/AA 的通道。第三方 USB 以太网卡/LTE 棒/安卓 RNDIS-NCM 可以共存（`mgu-uplink` 已实现），
  但**同一时刻只能有一个持有者**。
- 车机侧 USB 设备节点与 udev 归属、CarPlay 是否独占某个 USB controller（xHCI/端口）**UNKNOWN**。

### 1.5 Wi-Fi

- 无线 CarPlay 在车机上跑**两个 P2P 组**（5 GHz + 2.4 GHz，ConnMan `EnableAutoGo`），组接口为 `p2p-wlan0-N`（Broadcom）或 `p2p-wfd0-N`（NXP），
  桥接在 **`wlan_bridge`** 上；哪个名字对应哪个频段不固定。
  证据：`idrive-apps/native/waze-on-cluster/patch/wifi_band.js:4-33`（注释即规格），`:36`（`CARPLAY_UID = 13002`）。
- 与之配套的既有先例：无线 CarPlay 是否走 Wi-Fi 由读 `/proc/net/dev` + `/proc/net/tcp` 判定（`wifi_band.js:15`「CarPlay up with no such interface is CarPlay over USB」）。
- **第三方使用 Wi-Fi 与原厂共存的证据**：
  - `mgu-store/README.md:203`（`The car's own hotspot and wireless CarPlay keep working beside it.`——Store 的 Wi-Fi 上行与无线 CarPlay 并存，iDrive 7 Broadcom 只限制 WPA3）。
  - `mgu-store/native/mgu-uplink/README.md:129-190`：上行优先用 **`wlan1`**（iDrive 8 上为 NXP 88W9098 的第二适配器；
    iDrive 7 Broadcom `bcmdhd` **没有 wlan1**，此时走车机自己的 `wlan0` + BMW 的 wpa_supplicant，且「车机自己在用就报告 unavailable、绝不抢占」）。
  - 第三方也可以在 `wlan_bridge` 上加 nft 规则：`idrive-apps/native/waze-on-cluster/patch/logs_fw.js:17,32`（`iifname "wlan_bridge" tcp dport 8475 accept`）。
- 结论：**Wi-Fi 可以共存，但不能新建 AP/P2P 组去抢同一块电台**。HiCar 无线要求「车机当 AP/建直连组」
  （见 §4：OpenHC/HelloCar 都需要），这与无线 CarPlay 的 P2P 组直接冲突。

### 1.6 蓝牙

- 上游对蓝牙的处理只有「**让用户关掉手机蓝牙**来切断会话」这一条，没有任何**在车机上操作蓝牙栈**的代码。
  证据：`native/waze-on-cluster/README.md:100-104`（`turn off its Wi-Fi and Bluetooth`）、`.../patch/PATCH.md:1803`。
- 车机蓝牙被无线 CarPlay / 数字钥匙使用（`可行性-HelloCar移植与伴随设备.md:19`），第三方抢占的证据 **无**。
- 公开漏洞面：CVE-2025-3885 / ZDI-25-251（Harman MGU21，BCM89359 蓝牙栈 DoS，厂商拒修，无公开 exp）——只影响可用性，不能用作接入手段。证据：`research/platform.md:23,130`。

### 1.7 音频

- 系统音频栈为 **PulseAudio**：`idrive7-system-monitor/apps/sys_monitor/sample.js:27`（`/usr/bin/pulseaudio --system`，uid 1002）。
- CarPlay 的会话与媒体框架是 **Cinemo**（`libNmeCarPlay.so`）：第二路视频的落点就是 "the second-stream **Cinemo** sink URL"，
  自启动也是经 `mCinemoCarPlay->ShowUI(...)` + `ForceKeyframe(...)` 完成。
  证据：`native/waze-on-cluster/patch/PATCH.md:174-186`（Cinemo sink / `NmeVfsSocket`）、`:213`（`mCinemoCarPlay`）、`:468`（`Cinemo's ShowUI (libNmeCarPlay.so)`）。
  即**视频通路挂在 Cinemo 上**；**音频通路无同类证据**。
- **没有**任何上游第三方服务把音频灌进车机音频链路的先例。
- 结论：第三方原生服务「拿到音频」目前**只有只读观测**的证据；**注入/混音通路 UNKNOWN**（§7）。

### 1.8 第三方能否共存 / 替换 / 复用（逐项结论）

| 资源 | 第三方能否共存 | 能否替换/复用 | 证据 |
|---|---|---|---|
| 中控屏**主屏 CarPlay 视频** | n/a | **无先例，UNKNOWN** | 上游全树无相关代码；`调研-HiCar盒子中控不显示.md:22` |
| **第二屏（仪表）视频流** | 可以（额外接收者加入同一条 AVB 流） | **可以复用**（已实现：waze-on-cluster） | `native/waze-on-cluster/README.md:31-40` |
| **MSDK/VAAPI 硬解** | 可以（多进程各自开 `/dev/dri/renderD128`） | **可以复用** | `native/waze-on-cluster/abi/libmfx.symbols`；`.../README.md:35-37` |
| **仪表/ HUD 显示槽** | 只有一个自定义 RAMSES 参与者 801 / Dcsm2 客户端 → **必须共用一个服务** | **可以复用**（cluster-render 的 slot 仲裁） | `native/cluster-render/README.md:355-363`、`:79-88`、`:90-113` |
| **中控屏叠加层 / 内嵌页** | 可以（mgu-render 的 ivi layer 与 in-page embed） | **可以复用**（这是中控屏上唯一被验证的第三方画面通路） | `idrive7-apps/kit/renderd/README.md:1-13, 55-73, 226-228` |
| **中控屏读取（截图）** | 可以（原厂 grabber + `mgu_wayland`/`video` 组） | 可复用但**只读**，不是显示通路 | `car-apps/tools/iteriodev-screencast/screencast.js:13,27` |
| **USB 口** | 部分（网卡/棒/安卓投网可共存） | 与 CarPlay/AA **互斥**（同一持有者） | `mgu-store/native/mgu-uplink/README.md:39,51-53` |
| **Wi-Fi 电台** | 可以共存（`wlan1` 或车机 `wlan0`），**不可新建 AP/P2P 抢台** | 有限 | `mgu-store/README.md:203`；`mgu-uplink/README.md:129-190` |
| **蓝牙** | **无证据** | **无证据** | `native/waze-on-cluster/README.md:100-104` |
| **音频注入** | **无证据** | **无证据** | 仅观测到 PulseAudio 存在 |

---

## 2. 原生服务先例（技术栈 / 编译 / 依赖 / 屏幕与音频）

| 服务 | 仓库位置 | 语言/栈 | 构建 | 车机依赖 | 怎么拿屏幕 | 怎么拿音频 |
|---|---|---|---|---|---|---|
| **mgu-render**（本项目已装 0.6.12） | `mgu-store/native/mgu-render` | **C**（GLES2、EGL/GBM、wl_drm、ivi 协议、libnftables 调用、CommonAPI-SomeIP 网关） | `make`（Ubuntu 18.04 / glibc 2.27 容器镜像） | `mgu_wayland` 组、`/run/wayland`、`winston`、nft、（可选）`wl_drm` PRIME + GBM | 自己当 ivi 客户端建 surface 叠在 HMI 上；或 in-page embed（改 HMI 页面模板） | 无 |
| **cluster-render** | `idrive-apps/native/cluster-render` | **C++**（RAMSES 19/27 客户端、vsomeip、Dcsm2、GLSL ES） | `Makefile` + `docker/Dockerfile`（ABI 存根在 `abi/`） | `libramses19` / `libramses27`、`libvsomeip3`、RAMSES 参与者 **801**、uid **hmi_5000**、`tm_oap_app` 组 | 通过 Dcsm2（iDrive 7，service `0xB05F`）/ RAMSES 27 DCSM（iDrive 8）把纹理写进仪表槽位 | 无 |
| **waze-on-cluster** | `idrive-apps/native/waze-on-cluster` | **C++**（RTP 解包、H.264 Annex B、MSDK/VAAPI、AVB 桥）+ **Node 8**（patchd / locator / 补丁） | `Makefile`；Node 侧无依赖 | `/usr/bin/carplay` 与 `/usr/bin/aapd`、`avb://` 桥（`mgu_ufipc` 共享内存）、`/dev/dri/renderD128`、`cluster-render` | 不显示：把解码后的帧交给 cluster-render | 无 |
| **Turn View**（相机上仪表/中控相机页） | `car-apps/tools/iteriodev-turnview` | **ffmpeg + 自研 `mgu-camcluster`/`mgu-nvcap`**（预编译二进制）+ Node 8 绘图 | 预编译随包（`component.json` `files`） | `cluster-render ≥ 0.5.10`（`requires`）、`cluster_render_client.js`、BMW 摄像头/Night Vision 视频源 | cluster-render 的 map 槽 / 中控相机页 | 无 |
| **Drive Recorder player** | `car-apps/tools/iteriodev-drplay` | **`mgu-drplay` 预编译（ffmpeg + openh264 + libjpeg-turbo）+ Node** | 预编译随包 | `mgu-render` 的**视频通道**：`/dev/shm/mgu-video-drplay` | 解码后的帧写文件 → mgu-render 画 | 无 |
| **Screen share** | `car-apps/tools/iteriodev-screencast` | **Node 8** + 原厂 `winston-grabber`（MSDK 编码） | 直接跑 Node | `winston-grabber`、`User=os_7011`（`mgu_wayland`+`video`）、`CAP_NET_ADMIN`、`hmictl`(root, vsomeip HMIControl) | 抓中控屏 → H.264 → 浏览器；反向把点击变成触摸 | 无 |
| **System Monitor** | `idrive7-system-monitor/apps/sys_monitor` | **纯 OAP app（Node 8）+ 复用 `kit/`** | `kit/tools/build.py` | mgu-render（`kit/renderd` 整套随仓库分发） | 经 mgu-render 画（`kit/runtime/renderd.js`） | 无 |
| **Redline / HUD 输出** | `idrive7-apps/apps/redline`、`idrive7-apps/kit/runtime/hud_claim.js` | **OAP app（Node 8）** | `kit/tools/build.py` | mgu-render + cluster-render | HUD 通过 **claim 文件** `/dev/shm/mgu-hud/<id>`（2 s 续期，6 s 失效）协调谁占 HUD | 无 |
| **Overlays / Comfort / Tailscale** | `car-apps/tools/*` | Node 8 + 预编译二进制（tailscaled 等） | 随包 | `mgu-render ≥ 0.6.10`（Overlays）、`hmictl`（root, vsomeip） | mgu-render 叠加层；`cluster-render.d/*.conf` 注入仪表 widget | 无 |

要点：
1. **中控屏三方画面只有两条已验证通路**：mgu-render 的 **ivi layer** 与 **in-page embed**。两者都要求 mgu-render 在场。
2. **仪表/HUD 只有一条**：cluster-render（独占 RAMSES 参与者 801 + Dcsm2 + hmi_5000 身份，`native/cluster-render/README.md:355-363`）。
3. **视频上屏的既有做法就是「解码到 `/dev/shm` → 命名给渲染器」**：mgu-render 的视频通道从 0.4.0 起就有，
   I420、最多 2048×2048、每 app 12 MiB / 全局 32 MiB、路径必须是 `/dev/shm/mgu-video-<name>` 的普通文件且属主为 app 的 uid/root/nobody。
   证据：`mgu-store/native/mgu-render/PROTOCOL.md:145-196`、`CHANGELOG.md:137`（0.4.0 引入）、`car-apps/tools/iteriodev-drplay/setup.sh`（实际以 root 预建 `/dev/shm/mgu-video-drplay`）。
4. **没有任何服务输出音频**：全部先例都是「画面 + 触摸/按键回传」。

---

## 3. 仪表带宽与画质约束（决定「能不能看」）

- 仪表链路是**所有车机参与者共享**的一条 TCP：整体约 11.5 MB/s，**纹理写入超过约 8 MB/s KOMBI 就丢场景**。
  证据：`research/carplay-cluster-deepdive.md:171, 213`。
- cluster-render 的**统一上传预算** `upload_kb_per_s` 上限 **5500 KB/s**，拥塞时每档降 500 KB/s 至 2000 KB/s；
  真车 8000 KB/s 会让仪表闪黑。证据：`native/cluster-render/README.md:168-190`（`Upload budget`，`:174` 为 5500）。
- 增量写策略：只有变化的 64×64 tile 才写（`always_packed` 为 4×4 色块，约 1/3 字节）。证据：`native/cluster-render/README.md:200-210, 241`。
- 单帧尺寸：`map` 槽 1088×480 = **783 KB** YUV420。证据：`native/cluster-render/README.md:32-33`。
- 槽位：iDrive 7 `map`=0x100/1088×480、`panel`=0x203/1920×720、`hud`=0x323/800×480。证据：`native/cluster-render/README.md:79-88`。

**推论（含风险）**：若把 1080p 全屏画面走 **mgu-render 的视频通道**送到中控屏，
每帧 I420 为 1920×1080×3/2 = **3.1 MB**；30 fps 即约 **93 MB/s** 的 `/dev/shm` 写 + 纹理上传，
远高于仪表那条被验证过的路径（1088×480 在 30 fps 下约 23 MB/s，且有 dirty tile 优化）。
mgu-render 是否对**视频帧**做类似的增量/脏区优化，本次**未取证**（`PROTOCOL.md` 只说「画最新一帧」）→ **UNKNOWN，实机必须实测 CPU 与帧率**。

---

## 4. HiCar 车机端先例

### 4.1 本仓库群内：**没有**

对四个克隆仓库（`idrive-apps` / `idrive7-apps` / `car-apps` / `idrive7-system-monitor`）全树 grep
`hicar | huawei | hisilicon | projection | mirror | miracast | dlna | carlife`：**在应用/工具代码中零命中**。
唯一命中是 `mgu-store` 的 `Huawei E3372h`（只是 LTE 棒型号）与 `OpenHC`（Android 车机的 HiCar 接收端，非 MGU）。
→ **MGU 上没有已实现的 HiCar 车机端先例，也没有 CarLife/Miracast 的第三方实现。**
（旁证：上游也从没讨论过第三方盒子——`调研-HiCar盒子中控不显示.md:58`。）

### 4.2 社区实现与其参考价值

| 项目 | 形态 | 对 MGU 的参考价值 |
|---|---|---|
| **OpenHC**（`GGBondLab/OpenHC`，GPL-3.0-only，本仓库 `src/OpenHC` 有克隆） | **Android 车机端**，Kotlin，有线+无线全链路，**不需要 root/系统签名**，不注册账号、不连服务器 | 协议细节的**最佳参考**：`core:nearby/auth/dmsdp/hisight` **不引用 `android.*`**，`SocketRunner` 用 `java.net`（「安卓和电脑通用」），自带 `tools:desktop` 能在电脑 JVM 上跑完整有线会话并输出 `.h264`。→ 说明「接收端不必是 Android」，但**桌面工具不做 USB 拉起、也不上屏**。证据：`OpenHC/README.md:3,14,19,67`；`OpenHC/docs/ARCHITECTURE.md`（会话编排、认证/业务 20/设备控制端口、视频与回控端口方向） |
| **hicar-android-receiver** | 另一个开源 Android 车机端，**只做无线** | 只作无线握手（BT RFCOMM + 热点）的第二参考；仍是 Android |
| **LinkeZhang/OpenHC** | OpenHC 分支，含**安卓 4.1–9 老车机专用版** | 仅作兼容性参考 |
| **HelloCar** | **Rust/Linux**，原生 x86_64/armv7，自建身份，视频 H.264 直通（不解码），经 Unix socket 交付 | **唯一接近「Linux 上跑」的接收端**。但：要求 NetworkManager、`sdptool`、`iw`、hardcode 5 GHz ch149 + `192.168.49.0/24` 自建 AP；glibc 2.36 与 MGU（2.27）不符；只声明**单路显示** `display1` 且分辨率硬编码 800×480。证据：`可行性-HelloCar移植与伴随设备.md:8-33, 60-62` |
| **DiPlay** | 音频声道编号参考（OpenHC 的「导航声道/音乐声道编号同 DiPlay」） | 仅在音频分路上有参考价值。证据：`OpenHC/README.md`（功能段「声音」） |

### 4.3 盒子路线（把 HiCar 转成 CarPlay）

- **HiCar 盒子 = HiCar→CarPlay 转换盒**：它作为「手机」连车机，把 HiCar 画面合成**一路** CarPlay 视频转发。
- **已知冲突**：一旦车机索要第二屏（正是仪表投屏补丁做的事），单流盒子的主屏 CarPlay 就会坏；Remove patch 后恢复。
  证据：`调研-HiCar盒子中控不显示.md:3, 30-45, 86-89`。
- 对本次目标（HiCar 上**中控主屏**）的含义：**盒子路线反而是目前唯一「不写代码」的中控屏 HiCar 通路**，
  代价是**放弃仪表第二屏**，且依赖盒子型号/固件/手机系统三者组合。

### 4.4 小结（HiCar 侧的真实门槛）

1. **协议栈**：MGU 上不存在；要么移植（HelloCar/OpenHC core），要么外置到伴随设备。
2. **无线前置**：HiCar 无线要「车机当 AP 或建直连组」，而电台被无线 CarPlay 的 P2P 组占用 → **互斥**。
3. **有线前置**：HiCar 有线要 USB 拉起 + NCM/NTB 数据面，而 USB 口由原厂 media daemon 持有 → **互斥或需抢占**。
4. **身份常量**：OpenHC 的 `openhc-identity.json`（含 `nearbyKeys`）**不进仓库**，真实取值来源无公开说明；
   HelloCar 走自建身份。→ 自建接收端在协议上走得通，但**厂商常量获取是合规/技术双重门槛**。
   证据：`分析-OpenHC与HiCar上车路线.md:41-45`。

---

## 5. iDrive 7 vs iDrive 8 的差异（对本类应用的影响）

| 维度 | iDrive 7 | iDrive 8 | 证据 |
|---|---|---|---|
| 仪表渲染 API | **RAMSES 19 + 独立 Dcsm2**（客户端自己选 clientID，无注册方法，心跳 250 ms），支持 **take-over / guide hold / `panel` 整屏槽** | **RAMSES 27（DCSM 内建）**：只有「类别 + content」，**没有 take-over、没有 guide hold、`panel` 不存在**（会被拒） | `native/cluster-render/README.md:405-415`；`:79-88` vs `:417-423` |
| 仪表槽尺寸 | `map` 1088×480、`panel` 1920×720、`hud` 800×480 | `map` 874×749、`hud` 353×203、`guide` 702×213、`widget` 画布 2240×896 | 同上 |
| 二进制 | `cluster-render-idrive7` | `cluster-render-idrive8`（同一 unit 内切换） | `native/cluster-render/README.md:355-363`；源码 `src/unit_idrive7.cpp` / `unit_idrive8.cpp` |
| 实例化绘制 | on（GLSL ES 3.00 / instanced） | `id8_instancing = 0`（未验证） | `native/cluster-render/README.md:298-302` |
| mgu-render | 0.6.9 起 ID7 行为基线；0.6.10 的两项改动**只影响 ID8** | ID8 有 `yield_surfaces`（相机 surface 让位）、`overlay_apps`（气候栏叠加） | `mgu-store/native/mgu-render/CHANGELOG.md:85-90` |
| 中控屏尺寸 | 1920×720（app 设计尺寸） | 2880×960 | `idrive7-apps/kit/renderd/README.md:51-54`；`CHANGELOG.md:86` |
| 应用可用性 | car-apps 多数 app **仅 iDrive 8**（ID7 只保留旧版本） | — | `car-apps/README.md:3-9` |
| 组件声明 | `"mguHmi": ["ID7","ID8"]` | 同 | `mgu-store/native/mgu-render/component.json`、`car-apps/tools/iteriodev-turnview/component.json` |
| `wlan1` | Broadcom `bcmdhd` **无 wlan1** | NXP 88W9098 第二适配器提供 `wlan1` | `mgu-store/native/mgu-uplink/README.md:129-141`；`mgu-store/native/mgu-uplink/CHANGELOG.md:5` |
| 仪表场景文件 | 支持（RAMSES 19） | 支持但语义不同 | `native/cluster-render/README.md:306-320` |

**对本项目（目标车＝iDrive 7）的含义**：
- 好消息：ID7 的 Dcsm2 通路**能力更强**（有 `panel` 整屏槽 1920×720、take-over、guide hold），
  HiCar 若要上仪表，ID7 比 ID8 更好做。
- 坏消息：ID7 的电台更弱（无 `wlan1`，Wi-Fi 上行必须借车机 `wlan0` 与 BMW 的 wpa_supplicant）。
- mgu-render 必须**同时兼容两代**（`component.json` 声明 `mguHmi: [ID7, ID8]`），但在 ID7 上只有 layer/embed 两种画法，没有 ID8 的 overlay/yield 机制。

---

## 6. 结论：MGU 上实现「手机投屏接收端（HiCar）」的现实通路排序

> 记法：**通路 → 做法 → 证据 → 未知项**。按「可行性 × 已验证程度」排序。

### 通路 1（推荐，中控屏）：**mgu-render 视频通道 + 自有 H.264 解码**
**做法**：新增一个 Store tool（root 运行，参考 `iteriodev-drplay` 的 uid/权限模型）：
收流（网络 socket）→ **H.264 软/硬解**（复用 waze-on-cluster 的 MSDK/VAAPI 路径，ABI 存根可直接参考 `native/waze-on-cluster/abi/`）
→ 写 I420 到 `/dev/shm/mgu-video-<name>` → 用 `mgu_render_client.js`（`VIDEO`(13) + `videoOp`(19)）铺满屏幕
→ 用 `gpu.claim([...])` 收触摸 / `gpu.grab(true)` 收 iDrive 旋钮，回传给发送端。

**证据**：
- 视频通道已存在且被生产使用：`mgu-store/native/mgu-render/PROTOCOL.md:145-196`；`CHANGELOG.md:137`（0.4.0）；`car-apps/tools/iteriodev-drplay/setup.sh`（`/dev/shm/mgu-video-drplay`）。
- 全屏 layer / 触摸 claim / 旋钮 grab 均已实现：`idrive7-apps/kit/renderd/README.md:55-73, 226-232`、`:244-267`（inputgate）。
- 硬解复用：`native/waze-on-cluster/README.md:35-37`；`abi/libmfx.symbols`、`libva*.symbols`。
- 声音回传有先例形状（claim 文件 + `/dev/shm`）：`idrive7-apps/kit/runtime/hud_claim.js:3-22`。

**未知项（需实机）**：
1. **帧率与 CPU**：1080p I420 经 `/dev/shm` + 纹理上传的实际 fps（见 §3 推论）。**最大未知**。
2. **画布范围**：已装 0.6.12 的 `touch_area` 为 `84,0,1836,720`（0.6.11 行为，**不含标题条**），
   「整屏 0,0,1920,720」要 **0.6.25+**。证据：`mgu-store/native/mgu-render/CHANGELOG.md:82, 9-10`。
3. **NV12 不可用**：0.6.12 只读 I420，NV12（硬解原生输出）要 **0.6.24+**（`CHANGELOG.md:16-18`）→ 要么在 CPU 上做 NV12→I420，要么升级渲染器。
4. **多指触摸**（0.6.21）、**部分旋钮抓取**（0.6.22）同样要升级。
5. **音频通路**：无任何先例（§1.7）。

### 通路 2（推荐，仪表/HUD）：**cluster-render 视频层**（与通路 1 共用解码器）
**做法**：收流 → MSDK 解码 → `cluster_render_client` 的 video layer 画到 `map`(0x100)/`hud`(0x323)/`panel`(0x203)。
**证据**：`native/cluster-render/README.md:79-88`（槽位）、`:239-246`（video layer 与 4:2:0 atlas）、`:168-190`（带宽预算）、
`native/waze-on-cluster/README.md:38-40`（同一做法已在真车跑通）。
**未知项**：预算与整机带宽（5500 KB/s 上限、~11.5 MB/s 共享、>8 MB/s 丢场景）——全屏 1080p **不可行**，
仪表只能接受 1088×480 量级的画面。另：`panel` 整屏槽会盖住指针，且与仪表自身 Route preview 冲突。

### 通路 3（可行，最省事，但放弃仪表）：**HiCar→CarPlay 转换盒**
**做法**：不改车机代码，用盒子把 HiCar 转成 CarPlay 走原厂主屏通路。
**证据**：`调研-HiCar盒子中控不显示.md:3, 30-45, 86-89`。
**未知项/代价**：**必须 Remove patch**（否则单流盒子主屏坏）；HiCar 上仪表不可得；依赖盒子型号+固件+手机系统组合。

### 通路 4（不推荐）：**复用 carplay 视频管线接管主屏**
**为何不推荐**：无任何先例；上游只动了第二屏（`调研-HiCar盒子中控不显示.md:22`）；
主屏视频的持有者/合成归属 **UNKNOWN**；且 carplay 异常终止会**整机重启**（`native/waze-on-cluster/README.md:84-85`）。
「劫持主屏 CarPlay 画面并替换成 HiCar」在证据上**不成立**。

### 通路 5（不推荐）：**原生移植 HelloCar/OpenHC 到 MGU**
**为何不推荐**：glibc 2.27 vs 2.36、NetworkManager 缺失、OpenSSL 版本、蓝牙/电台互斥、零先例。
证据：`可行性-HelloCar移植与伴随设备.md:8-33, 26-33`；`分析-OpenHC与HiCar上车路线.md:47-51, 72-77`。

### 通路 6（伴随设备，工程闭环最稳）：**SBC 跑 HiCar 接收端 → 有线以太网送 MGU → 通路 1/2 上屏**
**做法**：BT/Wi-Fi/热点/认证全在 SBC 上完成，**不碰车机电台**；SBC 把 H.264（约 2 Mbps）经 ENET/有线送到 MGU，
MGU 侧只做「收流 → 解码 → 上屏」。
**证据**：`可行性-HelloCar移植与伴随设备.md:37-54`；`分析-OpenHC与HiCar上车路线.md:75`（`tools:desktop` 已证明协议核心能在桌面上跑完整会话）。
**未知项**：ENET 在行驶中是否可用、是否与诊断冲突；SBC 供电与放置。

---

## 7. 需要实机确认的点（按优先级）

1. **中控屏 CarPlay 的显示持有者是谁**：`systemctl status carplay`、`journalctl -u carplay`；
   `winston` 的 surface/layer 列表（`tools/ivi-probe list`，见 `idrive7-apps/kit/renderd/README.md:293`）；
   是否有 `/dev/dri/*` 独占、是否经 `display-bridge`。**这决定了「复用主屏」是否根本不可能。**
2. **mgu-render 0.6.12 的实际能力位**：连上 `/run/mgu-render/render.sock` 读 `X_READY` 的 caps
   （video bit 16 / NV12 bit 256）、`/var/opt/mgu-render/` 下的版本与 `status.json`；
   实测 1920×1080 I420 视频通道的 **fps / CPU / 温度**。
3. **USB 归属**：插着 iPhone 时 `lsusb -t`、`/sys/bus/usb/devices/*/driver`、谁持有 media daemon；
   空口时第三方（`mgu-uplink`）能否与 CarPlay 同时工作。
4. **Wi-Fi/蓝牙空闲度**：`iw dev`、`/proc/net/dev` 的 `p2p-*`、`wlan_bridge` 是否存在、ConnMan 的 `EnableAutoGo` 状态；
   车机是否能在不打断 CarPlay 的前提下建第二个 P2P/AP（预计**不能**）。
5. **音频注入通路**：PulseAudio 的 sink/source 列表（`pactl list short sinks`），是否存在第三方可用的播放 sink。
6. **ENET 可用性**：行驶中是否可用、是否与 SSM/诊断冲突（伴随设备路线的前提）。
7. **instrument cluster 的并发预算**：`cluster-render status` 的 cap 与 ceiling、`/var/opt/cluster-render/state/upload-ceiling`。
8. **仪表槽位争用**：与 Waze on cluster / Turn View 同装时，`map`/`hud` 的 parked/locked 行为（`native/cluster-render/README.md:99-113`）。

---

## 8. 结论摘要

1. **中控屏**：MGU 上没有「复用原厂 CarPlay 视频管线」的可能证据；唯一被验证的第三方画面通路是
   **mgu-render 的 ivi layer / in-page embed**，而它**自带视频通道**（`/dev/shm/mgu-video-*` + `VIDEO`/`videoOp`）。
   → 推荐 **通路 1**：自有解码 + mgu-render 视频层全屏 + claim/grab 回传触摸与旋钮。
2. **仪表/HUD**：推荐 **通路 2**（cluster-render video layer），但受 5500 KB/s 预算与 ~8 MB/s 丢场景限制，只能 1088×480 量级。
3. **最快见效**：**通路 3**（HiCar 盒子走原厂 CarPlay 主屏），代价是放弃仪表第二屏。
4. **协议栈**：MGU 自身无法承担 HiCar 协议（电台/USB 与 CarPlay 互斥、NetworkManager 缺失、零先例）；
   最稳的是**通路 6**：伴随设备负责无线/蓝牙/认证，MGU 只做「收流-解码-上屏」。
5. **最大未知**：mgu-render 视频通道在 1920×1080 下的实际帧率/CPU（通路 1 的可行性天花板）；
   以及中控屏 CarPlay 的显示持有者（决定「能否共存」）。
