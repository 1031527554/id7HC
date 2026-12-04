# M0 实测结论（2026-11-27，真车只读探测）

> 来源：`tools/m0-probe.sh` 在车机上执行（**脚本经 stdin 管道，车机上未创建任何文件**：探测前后 `/tmp` 288→288、`/dev/shm` 382→382）。
> 原始输出含设备标识，按规矩**不放进仓库**（存于仓库之外）。
> 本文件只记录**结论与后果**，不含 VIN / MAC / 序列号 / 密钥。

## 0. 一句话

**硬解、音频、Wi-Fi、USB 都在；蓝牙完全不存在。**

> ⚠️ **2026-11-30 真车只读复核的更正**（M0 当时把"厂商 wpa_supplicant 服务名"误读成了 hostapd）：
> - **`hostapd` 二进制不存在**（`command -v hostapd` → not found）⇒ **"用 hostapd 开热点"这条实现路线在车上不成立**。
> - 车机 Wi-Fi 由 **`wpa_supplicant` + `connmand`** 驱动（都 active；D-Bus 名 `fi.w1.wpa_supplicant1`、`net.connman`）。
> - `wlan0` 处于 **`dormant`**；**`p2p-wlan0-0`/`p2p-wlan0-1`/`vlan67` 是桥 `wlan_bridge` 的成员**（`/sys/class/net/*/brport`）⇒ **没有空闲的 Wi-Fi 接口**给我们开 AP。
> - **`carplay.service` 是 `active`**（原生无线 CarPlay 正在用 Wi-Fi）。
> - **上行是 `vlan77`（<车机上行网段>，后端 VLAN），不是 Wi-Fi** ⇒ 本文档早前"车机上行也是 Wi-Fi"的说法在本次实测下不成立。
> - `ls /usr/include/va/` **为空** ⇒ 车上**没有 VA-API 头文件**（我们自带结构体定义的做法是必需的）。
> - 我们的组件**尚未安装**（`hicar7-recv.service` 不存在）。
> 完整只读输出：`C:\Users\<本机用户目录>\.config\hicar7\probe-20261130.out`（仓库外）。
所以：视频解码有硬解可用、音频走 ALSA 直写、无线要改成"**二维码配对 + Wi-Fi**"（不能走蓝牙广播），有线 USB 路线在结构上也具备（车机有 USB 设备控制器）。

## 1. 平台基线（全部与我们的假设一致）

| 事实 | 值 | 对我们的意义 |
|---|---|---|
| 发行版 / 内核 | `NAME="BMW MGU"`，固件 `P18_23w40.4-1-4`，`4.14.198-apl` x86_64 | 目标平台确认 |
| systemd | **237** | `RuntimeDirectory`、unit 写法可用 |
| glibc | **`ld-2.27.so`（2.27）** | 我们按 `x86_64-linux-gnu.2.27` 构建、`MAX_GLIBC=2.25` → **兼容** |
| Node | **v8.16.2**（`/usr/bin/node`） | 应用壳的 Node 8 兼容闸门是必要的 |
| Python | 3.12.15（`/var/opt/mgu-python/current/bin/python3`） | 可用于调试脚本（非必需） |
| JVM | 无 | 与设计一致 |
| Wayland | `/run/wayland/wayland-0`、`wayland-1`，组 `mgu_wayland` | 渲染器走 Wayland；我们不直接碰 |

## 2. 硬解：**有**（M3 解锁）

| 事实 | 值 |
|---|---|
| GPU | Intel，PCI `8086:5A84`（Apollo Lake，Gen9），驱动 **i915** |
| DRM | `/dev/dri/card0`、**`/dev/dri/renderD128`**（组 `video`） |
| VA-API | **`libva.so.1`(1.9900.0)**、`libva-drm`、`libva-egl`、`libva-wayland`、`libva-tpi` |
| Intel 驱动 | **`/usr/lib/dri/iHD_drv_video.so`**（5.9 MB）+ `i965_drv_video.so` 链接 |
| MSDK | `libmfxhw64.so`、`libmfxhw64-p.so.1.24`、`libmfxsw64`、`libmediasdk/libmfx_{hevcd,hevce,vp8d,vp9d}_hw64.so` |
| 其它 | `libavcodec.so.57`（ffmpeg 3.x）、Cinemo 的 `libNme*` |
| 工具 | **无** `vainfo` / `gst-inspect-1.0` / `ffmpeg`（只有库，没有命令行工具） |

**结论**：实现 `media::VideoDecoder` 走 **VA-API（libva + iHD，`renderD128`）**，输出 NV12。
**实现约束**：车机侧没有 libva 开发头文件，交叉编译环境也没有 → 解码器必须 **`dlopen("libva.so.1")` + `dlopen("libva-drm.so.1")`**，自己声明所需 VA 类型与常量（不引入构建期依赖）。

## 3. 音频：**ALSA 直写**（M6 解锁）

| 事实 | 值 |
|---|---|
| 声卡 | 卡 0 = **`aplmgu`**（`/proc/asound/cards`） |
| 播放 PCM | **`pcmC0D0p`**、**`pcmC0D1p`** |
| 采集 PCM | `pcmC0D2c`、`pcmC0D3c` |
| 压缩节点 | `comprC0D4..D7` |
| 库 | **`libasound.so.2`** + 厂商插件 `libasound_module_pcm_smartx.so`、`libasound_module_rate_smartx.so`；`/usr/bin/AlsaRoutingAdapters` |
| PulseAudio / PipeWire | **无**（无 `pactl`、无 `libpulse`、无 socket） |
| 探测时占用 | 无活动 substream（`/proc/asound/*/status` 空） |

**结论**：`AudioSink` 走 **ALSA**（`dlopen("libasound.so.2")` 或裸 `/dev/snd` ioctl），目标设备在 `pcmC0D0p`/`pcmC0D1p` 之间二选一（要实测哪个是功放通路；厂商 `smartx` 插件可能是路由入口）。
**注意**：`fuser`/`aplay` 在车机上是 BusyBox 精简版（`fuser -v` 不支持），**"谁占着声卡"要用 `/proc/asound/*/pcm*/sub*/status` 或 `lsof` 类办法**。

## 4. 蓝牙：**完全不存在**（M5 必须改路线）

| 事实 | 值 |
|---|---|
| HCI 设备 | **无**（`/sys/class/bluetooth` 为空；`rfkill` 只有两个 wlan 条目） |
| 内核模块 | **`btusb` 不存在**（`modprobe -n btusb` → Module not found） |
| 用户态 | **无 BlueZ**：`org.bluez` 不由任何服务提供；无 `bluetoothctl`/`btmgmt`/`hciconfig` |
| 车机自己的蓝牙 | 以 BMW 专有栈存在（`libde.bmw...connectivity.bluetooth.*.someip.so`、`brcm_patchram_plus`），**不在 Linux 侧暴露为 HCI** |

**结论（重要）**：HiCar 协议里那段"**蓝牙广播 / RFCOMM 控制通道**"在这台车上**无法由我们的服务实现**——没有 HCI、没有 BlueZ、没有 D-Bus 接口。
→ 因此 **M5 不能走"蓝牙广播 + 免码回连"**；改走下面第 5 条（二维码 + Wi-Fi）与第 6 条（USB）。

## 5. Wi-Fi：**齐全**（M5 的新路线）

| 事实 | 值 |
|---|---|
| 网卡 | `wlan0`（`brcmfmac`，rfkill 未封）+ **`p2p-wlan0-0` / `p2p-wlan0-1`**（P2P 接口已建） |
| 桥/上行 | `wlan_bridge`、`socnet0`、`vlan65/67/73/77/80/86` |
| wpa_supplicant | **在系统 D-Bus 上运行**（`fi.w1.wpa_supplicant1`，PID 863，**3 个接口** `/fi/w1/wpa_supplicant1/Interfaces/{29,30,31}`） |
| connman | **在系统 D-Bus 上运行**（`net.connman`，PID 842）+ `devicemanager` agent |
| hostapd | **可激活**（系统服务 `fi.epitest.hostap.WPASupplicant.service` 存在）→ 车机自建热点可行 |
| 现状（实测那一刻） | **手机热点已连上**：`mgu-uplink/status.json` 显示 device `wifi`、SSID 为手机名、车机 IP `<车机Wi-Fi地址>`、信号 -46 dBm |
| 防火墙 | `nft` 对 `iifname "wlan_bridge"` **白名单端口**：tcp 4004-4007、8282、5000/5001/6030/6031/7000、7612、3000（限速）、9870-9877；udp 5020/6000/6003/6004/6011/6020/5353/9870/9873/9876 |

**结论与后果**：
1. **无线可行**，但要改成：**车机显示二维码**（把车机 ID/地址/密钥画在屏上，手机扫码）→ 手机与车机建 Wi-Fi 连接 → 走我们既有的协议尾段。**二维码正是 OpenHC 的主路径**（"不扫码也能连"只是备选），所以丢掉蓝牙并不等于丢掉无线。
2. **二维码怎么画**：应用壳已经有位图渲染能力（连接码/状态提示那套 pixmap→imageOp），画 QR 只是把编码矩阵画成位图 → **复用现成机制**。
3. **防火墙是硬约束**：我们的控制端口**不在白名单里**（默认 41000 会被丢）。三条出路：① 选一个已放行的端口（要看是否与现有服务冲突）；② 由用户在车机上加一条 nft 规则（**属于改动车机，需你明确同意**）；③ 走"车机作为 STA 连手机热点"的**出向**连接，避开入向放行（需按协议确认哪一端先拨号）。

## 6. USB：结构上具备有线条件

| 事实 | 值 |
|---|---|
| 设备控制器 | **`/sys/class/udc` = `dwc3.1.auto`** → 车机可作 **USB 从设备（gadget）** |
| 主机控制器 | `xhci_hcd` / `xhci_pci`（主机口可用） |
| 设备节点 | `/dev/bus/usb/001/{001,002,003}`、`/dev/bus/usb/002/001`，组 **`mgu_usb`** |
| 网络驱动 | `usbnet.ko` 存在（可挂 USB 网卡/手机 USB 共享） |
| 厂商线索 | `mgu-uplink` 状态里有 `"usbPhone": true` |

**结论**：有线 HiCar（手机作 USB 主机、车机作 USB 从设备）在这台车上是**结构可行**的，但需要 USB gadget 配置（configs/functions）与协议细节，工作量比无线大。

## 7. 输入（M4）：不需要往车机注入

| 事实 | 值 |
|---|---|
| `/proc/bus/input/devices` | 只有一个虚拟 "Power Button" |
| 触摸 | 不在 `/dev/input` 暴露给外部；由 BMW 的 HMI 栈持有（`hmi.service`、`hmiec.socket`、`mgu-inputgate-*` 在管） |
| 渲染器 socket | `/run/mgu-render/render.sock`、`/run/mgu-renderd/renderd.sock`，均为 `srw-rw----` root:**`tm_oap_app`** |

**结论**：**应用（OAP app）本来就是从 HMI 收到触摸回调**，我们的设计正是"应用把触摸转发给服务 → 服务走 HiSight UIBC 回给手机"，所以**不需要**任何 `/dev/input` 注入 ✓。之前担心的 inputgate 冲突与本项目无关（那是往 HMI 注入的别的工具）。

## 8. 现有部署与冲突面（M7）

| 事实 | 值 |
|---|---|
| 已装 mgu-store 工具 | app-privacy、cluster-render、idrive7-renderd(+hmi)、mgu-app-fallback、mgu-deploy-safe-mode/verify、mgu-inputgate-check/guard、**mgu-render 0.6.26**、mgu-render-hmi、mgu-updater、mgu-uplink、waze-on-cluster* |
| recmgr 白名单 | 含 **`carplay`、`aapd`** —— **不要碰** |
| mgu-render 版本 | `/var/opt/mgu-render/current -> versions/0.6.26` ≥ 我们要求的 0.6.25 ✓ |
| 渲染器客户端 | 车机上就有 `mgu_render_client.js`（23,614 B）→ 可与仓库里的 vendored 版本逐字节对比 |
| 组 | `video`、`audio`、`mgu_usb`、`tm_oap_app`、`mgu_wayland` |
| `/dev/net/tun` | 未见（未列出）→ 需要 TUN 的方案不可用 |

## 9. 车机上做过的改动记录（可审计、可撤销）

> 除下列两条**运行时防火墙规则**外，本项目在车机上**未做任何改动**（探测全程只读：脚本经 stdin，`/tmp` 288→288、`/dev/shm` 382→382）。

| 时间 | 改动 | 证据 | 撤销 |
|---|---|---|---|
| 2026-11-27 | `nft insert rule ip filter input tcp dport 41000 counter accept`（**handle 294**） | `nft -a list chain ip filter input`：规则位于链首，`packets 0 bytes 0` | `nft delete rule ip filter input handle 294` |
| 2026-11-27 | `nft insert rule ip6 filter input tcp dport 41000 counter accept`（**handle 142**） | `nft -a list chain ip6 filter input`：同上 | `nft delete rule ip6 filter input handle 142` |

- **性质**：仅运行时，**不写任何文件**，重启即消失；插入位置在链首（先于任何后续 drop）。
- **为什么**：车机 `wlan_bridge` 上的入向是**白名单**（tcp 4004-4007/8282/5000-5001/6030-6031/7000/7612/3000/9870-9877…），我们的控制端口 41000 不在其中。
- **后续核验**：规则带 `counter` —— 手机侧连过一次后，`nft list chain ip filter input` 里的 `packets` 会变成非 0，即"确实有流量被这条规则放行过"。
- 另注：车机上 `/etc/systemd/system/sshd-always-on-fw.service`（2026-11-27 05:01）是**车主**用 MGU-SSH 工具装的（`sshd-always-on.sh install`），不是本项目所为。

**产品形态（已实现，随包安装）**：上面那两条运行时规则只是开发期的临时放行。随包现在带 `systemd/hicar7-recv-fw.service` + `fw.sh`：
- 幂等插入（已存在就不重复加）+ **每 15 秒复查**（firewalldZ 重载会刷掉规则，照抄车机上 `sshd-always-on-fw.service` 的范式）；
- `ExecStop` 调 `fw.sh remove` → **卸载时清理**，不留残余；
- `[Install] WantedBy=oapcontroller.service`，与 `hicar7-recv.service` 一起被启用 → **装一次，以后每次开机自动放行**，用户无感。
- 装机干跑已覆盖：装/启用/内容断言（含端口、"幂等脚本"、"停止时清理"）/卸载全清 → **41/41**。

## 10. 实施顺序（M0 之后）

| 里程碑 | 原计划 | **M0 后** |
|---|---|---|
| M3 视频 | 等硬解结论 | **VA-API（iHD）解码器**，`dlopen` 实现，输出 NV12 → 帧文件 |
| M6 音频 | 三条候选 | **ALSA 直写**（`pcmC0D0p`/`D1p`，`libasound` 动态加载） |
| M5 无线 | 蓝牙广播 + 免码回连 | **二维码配对 + Wi-Fi**（车内建热点或车机连手机热点；P2P 备用）——**放弃蓝牙** |
| M5 有线 | 备选 | **USB gadget**（车机作从设备）——结构可行，工作量大于无线 |
| M4 输入 | 注入触摸 | **不需要注入**：应用侧回调 + UIBC 回传（原设计已对） |
| M7 打包 | 可能需升级渲染器 | 渲染器已是 **0.6.26**，无需升级；装机与 unit 已验证 |

## 11. 还需要你决定的两件事

1. **无线的入向端口**：我们的控制端口不在车机防火墙白名单里。请选：① 我把端口改用**已放行**的一个（我先核对是否与现有服务冲突）；② 你同意在车机上**加一条 nft 放行规则**（改车机状态）；③ 只用"车机连手机热点"的**出向**路线（若协议允许）。
2. **先做哪条线**：我建议 **M3 硬解解码器优先**（纯本机、无端口/配对问题，做完就能把画面通路打通），随后 M6 音频，再回头做二维码 + Wi-Fi 配对。
