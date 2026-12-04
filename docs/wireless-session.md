# 无线编排器（M5）：哪一半已可用、哪一半等 M0

- 日期：2026-11-26
- 上游：`core/session/{WirelessReceiverSession.kt(926), WirelessOutput.kt(218), WirelessReceiverConfig.kt(136), WirelessLayers.kt(180), WirelessRunnerBridge.kt(121), ControlLink.kt(59)}`
- 本仓库：`src/session/{wireless_session.*, wireless_output.*, wireless_config.*, wireless_layers.*, control_link.*}`、`tests/test_wireless_session.cpp`

## 1. 无线与有线的分界（一张图）

```
 车机（本仓库）                                                        手机
──────────────────────────────────────────────────────────────────────────────
【无线前半段：本切片已移植，平台 I/O 是接缝】
 ① ListenRfcomm(FE35, 不加密) ──▶ PairingReady(二维码+连接码)      扫码 ──▶ 连 RFCOMM
 ② 明文 connectId + 手机首包 ──▶ 应答 TLV2/4/6（nearby 层）        手机 ──▶ 请求认证子通道（业务 19）
 ③ ListenRfcomm(认证子通道, needChannelNumber) ──▶ 回通道号
    （控制监听**留到这时才关**：先关会把它占的通道号分给子通道，同一对设备同号连不上第二条）
    认证（usb_connection=false、不下发连接码）──▶ 16 字节会话密钥
    **认证通过才 StartWifiNetwork**（等扫码、等回连、没通过认证的连接都不开热点）
 ④ 数据通道协商（能力串 → 车机当组主 + 热点频率）──▶ 手机确认
 ⑤ 在热点地址上开随机端口 TCP 监听；⑥ 要 MAC → 发连接串（热点/直连两种格式）

【交界：ControlLink::wifi（通道 3、认证已完成、密钥交进去）】
──────────────────────────────────────────────────────────────────────────────
【无线后半段 = 有线后半段：**复用** ReceiverSession，本切片只做接线，不重写】
 ⑦ 车机在这条连接上先当一次握手发起方 → 设备会话（业务 20，通道 3）
 ⑧ auth/dmsdp/hisight 与有线完全相同（由有线测试覆盖）

【两条蓝牙连接被手机关掉是正常的：phoneOnWifi 之后只记一条 diag】
```

**复用的做法**：`start_wifi_phase()` 建一个内嵌 `ReceiverSession`，给它
`ControlLink::wifi(热点地址, 会话密钥, 手机版本)` 和一个 `WifiPhaseLayers`（nearby 换 WiFi 链路、其余照有线）。
编排器自己不重写设备会话与投屏——那是有线测试已经覆盖的部分。

## 2. 哪一半已可用、哪一半等 M0

| 部分 | 状态 | 说明 |
|---|---|---|
| 蓝牙上的全部握手/子通道/协商/连接串逻辑 | ✅ **已移植并测试** | 47 个用例：关键流、热点生命周期、协商拒绝与重复、认证子通道、超时、主动回连、扫码同时拨号、不泄漏连接码/地址 |
| RFCOMM 真开监听/连接（`ListenRfcomm`/`ConnectRfcomm`/`RfcommWrite`/`RfcommClose`） | ⏳ **等 M0** | 只有"开 RFCOMM 服务端、SDP 服务记录、通道号分配"需要真蓝牙栈的接口；**逻辑侧已经把它们表达成动作** |
| 开热点/建直连组（`StartWifiNetwork`/`StopWifiNetwork` + 交回真实频率） | ⏳ **等 M0** | W1a 车机热点：需要 supplicant/hostapd D-Bus 或平台接口；**频率读不到真实值时只能交推测值，手机可能找不到网**（M0 §9b 就是要回答这个） |
| WiFi 上之后的设备会话与投屏 | ✅ 复用有线 | 已由有线 41 个用例覆盖 |
| BLE 广播/GATT 回连（让配对过的手机自己回来） | ⏳ 未做 | 上游是可选项；属于"手机主动回连"路径，M0 后再定 |
| 音频/麦克风 | 音频**已实现** ✓；麦克风在有线路径**已实现**（默认关 ✓），**无线路径暂不支持** ✓（见 `audio.md` §16.5） | M0 音频结论**已落地** ✓（直写 ALSA，见 `m0-findings.md`） |

**W1a/W1b/W3/W4 的关系**：本切片对四者都成立——它们只影响"谁开热点/谁当组主"这一个动作的实现，
编排器侧看到的是同一个 `StartWifiNetwork` + `WifiNetwork{mode=HOTSPOT|DIRECT, frequencyMhz}`。
W3（USB dongle）若走"车机开自己的热点"，编排器一行都不用改；W4（伴随设备）则由伴随设备执行同一批动作。

## 3. 接缝（平台 I/O）准备怎么落地

平台层实现的就是 `WirelessAction` 里的六个动作，结果按 id 交回 `WirelessReceiverSession` 的同名方法
（`on_listening`/`on_accepted`/`on_connected`/`on_data`/`on_closed`/`on_io_error`/`on_wifi_network_ready`）：

| 动作 | 平台要做的 | M0 之后接什么 |
|---|---|---|
| `ListenRfcomm(id, channel, uuid, accept_id, need_channel_number)` | 开 RFCOMM 服务端（不加密、带服务记录），只收一条连接；`need_channel_number` 时交回系统分配的真实通道号（1..30，拿不到交 0） | BlueZ D-Bus Profile1（`org.bluez.ProfileManager1`）或 `sdptool`+`rfcomm` |
| `ConnectRfcomm(id, channel, address, uuid, rfcomm_channel)` | 有通道号就直连，否则查 SDP 再连 | 同上 |
| `RfcommWrite` / `RfcommClose` | 原样写 / 关闭 | 同上 |
| `StartWifiNetwork` | 开热点或建直连组，交回**真实** `WifiNetwork{local_ip, ssid, bssid, passphrase, frequency_mhz, mode}` | W1a：supplicant/hostapd D-Bus；W3：dongle 自己的接口 |
| `StopWifiNetwork` | 关掉它 | 同上 |

`WirelessRunnerBridge`（上游 121 行）已经移植到 `wireless_session.{h,cpp}`（`WirelessRunnerBridge` 类）：
它让 `SocketRunner` 与平台回调**严格按会话给出的顺序**交替执行（例如收尾时先发完投屏的 TEARDOWN、再关热点）。
落地方式：`attach(SocketRunner&)` 用已经公开的 `SocketRunner::submit` 把"剩下的部分"排到协议线程上；
测试用另一个 `attach(Submit)` 重载自己提供排队办法（与上游 internal attach 同义），不依赖线程。

分工（与上游一致，已由 4 个用例锁住）：**Common（TCP 动作 + 会话事件）交给执行器**；
**蓝牙/WiFi 动作 + 无线事件（PairingReady 等）交给平台回调**。一批里排在 TCP 输出**后面**的平台输出
不插队——经 `submit` 排到后面，等执行器做完前面那段再交出。

## 4. 对有线文件的最小改动（`receiver_session.*`）

无线要复用有线编排器，而它原来只会按 `ReceiverConfig` 开**有线**的控制监听（通道 6、固定端口、筛本机地址）。
改动只有三处，**有线路径一行行为都没变**（16618 → 16847 checks 全绿，其中有线 41 个用例照旧）：

1. 新增构造函数 `ReceiverSession(config, video_sink, layers, ids, ControlLink link)`；4 参数版本行为不变。
2. `start()` 里绑定主机/端口/本机地址筛选改为"有 `ControlLink` 就用它的，否则用 `ReceiverConfig` 的"。
3. `is_dmsdp_request()` 的通道号同样改为"有 `ControlLink` 就用它的通道（无线=3），否则 `config_->link_channel()`"。
4. 有 `ControlLink` 且带会话密钥时，构造时就设好 `session_key_`/`phone_version_`/`auth_succeeded_`
   （上游在构造时 `takeSessionKey()`）。

## 5. 如何重跑

```sh
# 全部测试（含无线 47 个用例）
wsl -d Ubuntu-22.04 -- bash -lc 'EXCLUDE="" TEST_EXCLUDE="" sh /mnt/c/Users/<本机用户目录>/Documents/deepseek-harness/default-workspace/hicar-id7/tools/build/isolated.sh'
# 重复跑（查偶发）
wsl -d Ubuntu-22.04 -- bash -lc 'RUNS=10 sh /mnt/c/Users/<本机用户目录>/Documents/deepseek-harness/default-workspace/hicar-id7/tools/build/repeat-tests.sh'
```

实测：**16871 checks / 0 失败 / 414 cases**、**316 条向量 / 0 失败**、0 告警、`MAX_GLIBC=GLIBC_2.25 ≤ 2.27`、
`repeat-tests.sh` **10/10** 全绿（用例全部注入时间与随机，无线用例里没有线程与 sleep）。
本切片新增 51 个用例（无线编排器 47 + 桥接 4）；改动前的基线 16618 checks / 368 cases **无回归**。

## 6. 未覆盖项（明确）

| 未做 | 原因 |
|---|---|
| 上游 51 个用例里的 4 个 | `hotspotFrequencyThePhoneCannotUseEndsTheSession` 的"拒绝后手机仍连"分支、`misuseAndQuietPaths` 的两条内部错误分支、`eventsDoNotLeakCodesOrAddresses` 里对 dmsdp 阶段事件的核对（本切片不驱动 WiFi 尾段）、`wifiPhaseEndingEndsEverything` 里"有线编排器结束时蓝牙/WiFi 的关闭顺序"（我只锁了 stop 的关闭顺序，没锁"有线先收尾再关蓝牙"的完整交错） |
| `WirelessRunnerBridge` 与真 `SocketRunner` 的联调 | 单测用 `attach(Submit)` 覆盖顺序语义；与真执行器的联调要等平台动作有实现（M0 后） |
| BLE 广播/GATT 回连 | 上游可选项，属"手机主动回连"，等 M0 |
| 音频/麦克风 | 等 M0 音频结论 |
| WiFi 尾段的 dmsdp/hisight 断言 | 由有线测试覆盖（本切片只验到"无线特有的那半段"为止，避免重复假层） |
| 与上游逐字比对字符串 | 断言用本仓库 `to_string/describe`（与上游 toString 同风格），不硬编码上游字符串常量 |

## 二维码配对：载荷已落地（2026-11-27）

**上游对应件**：`core/nearby/PairingQrCode.kt`（列表页 `ui/QrCode.kt`、`QrPinLayout.kt` 是渲染侧）。

**载荷格式**（参数顺序固定，**不做 URL 编码**）：
```
hicar://car/connect?devicename=<名称>&mac=<车机蓝牙地址>&moduleid=<车型编号前 6 位>&submoduleid=<后 2 位>&pin=<连接码>&ability=<4|6>
```
- `mac`：车机**经典蓝牙公共地址**，大写冒号分隔（输入允许小写/`-`）。手机按它连车机蓝牙，也用它 + 车型编号算「车机 ID」决定要不要输码 → **必须是真实地址**，且与握手里 deviceId 同源。
- `deviceName`：去首尾空白后，把 `&=#%+?`、空白、控制字符换成 `_`；空名不允许。
- `pin`：**6 位数字**（保留前导 0），与屏上显示的是同一个。
- `ability`：只无线 `4`，同时支持 USB `6`（逐位含义未查明）。

**已实现**：`src/nearby/pairing_qr_code.{h,cpp}`（`build_pairing_qr` / `qr_display_name`，错误一律抛 `RangeError`）。
**测试**：`tests/test_pairing_qr_code.cpp`（5 个用例）——载荷**逐字节**、地址归一化（大写/小写/`-`）、`ability` 与 USB 开关、名称覆盖与回退、名称消毒与去空白、以及各类拒绝（5 位码/带字母码/**占位地址** `02:00:00:00:00:00`/乱码地址/空名）→ 全量 **24371 checks / 563 用例 / 0 告警**。

### ⚠️ 本机现实约束（M0 实测）
MGU 的 **Linux 侧不暴露蓝牙控制器**（无 HCI、无 BlueZ），所以 `mac` **取不到** —— 必须由外部提供（车主从车机界面/BMW 工具读到真实蓝牙地址后给 `--bluetooth`）。**拿不到时不能用占位地址凑数**：那样手机算出的车机 ID 与握手不一致，配对必然失败（这一点已用测试钉住）。

### 渲染侧（应用）
车机屏上的二维码由**应用**画：仓库里**已有**二维码编码器（mgu-store 生态的 `qrcodegen.js` + `qr.js`，`encodeText(text, Ecc.MEDIUM)`），应用按现有**位图渲染机制**（与连接码/状态提示同一套 pixmap→imageOp）把矩阵画出来即可。服务侧只负责给出**载荷文本**（下一步：把载荷放进状态/事件，供应用取）。

### 服务 → 应用：`status` 里带二维码载荷（2026-11-27 已验证）

`{"op":"status"}` 的回包（**走 events 连接**）新增两个字段：
- `pairingQr`：给得出时是完整载荷；给不出时是空串；
- `pairingQrReason`：给不出时的**人类可读原因**（屏幕要能说清为什么没有二维码）。

服务侧把"缺什么"分成两类，各自一句话：
- 没给 `--pin` → `还没定下这次配对的 6 位连接码（--pin 未给），二维码要等码定下来才能显示`；
- 给了 `--pin` 但地址缺失/是占位地址 → 原因来自 `make_pairing_info`（例如"二维码里必须是车机真实的蓝牙地址（不是占位地址）"）。

**离车验证工具**：`tools/app/check-pairing-status.js <身份文件> [--no-pin]`（**退出码是判据**）。实跑结果：
```
A) --pin 123456 --bluetooth AA:BB:CC:DD:EE:FF → 7 of 7 ok
   载荷 = hicar://car/connect?devicename=MGU&mac=AA:BB:CC:DD:EE:FF&moduleid=A1B2C3&submoduleid=4D&pin=123456&ability=4
B) 不给 --pin                                → 6 of 6 ok（空载荷 + 上面那句原因）
```
**harness 教训**：我第一版脚本只在**控制**连接上等回包 → 一直拿不到 status；服务的状态/事件发在 **events** 连接上（**两个都要听**）。

**下一步（应用侧）**：应用读 `status.pairingQr`，用仓库已有的 `qrcodegen.js` 生成矩阵，按现有位图渲染机制画到屏上；给不出时把 `pairingQrReason` 显示成文字（与连接码/状态提示同一套机制）。

### 应用侧位图已就绪（2026-11-27）

- **编码器已 vendor 进应用**：`apps/hicar7_app/src/qrcodegen.js`（**Nayuki 的 qrcodegen，MIT**）——与仓库里其它应用同一份，**逐字节相同**（复制后校验过 SHA-256）。放在 src 下是 OAP 链接器的要求（扁平命名空间、只认 `./basename.js`）。
- **新件 `apps/hicar7_app/src/qr_display.js`**：`renderQr(payload, {scale, quiet, fg, bg})` → `{width, height, data}`（**预乘 RGBA**，与 `pin_display.js`/`text_display.js` 同一套约定，交给 `pixmap/pixels` + `imageOp` 显示）。
  · 静区默认 **4 个模块**（规范值，少了手机扫不稳）；缩放默认 4 px/模块；内容用 **ECC M**；
  · **确定性**：同一载荷两次渲染逐字节一致；
  · **画不出来返回 `null`**（空载荷/超容量/非法缩放）——由调用方把原因显示成文字，不抛异常、不画半张图。
- **校验工具 `tools/app/check-qr-display.js`**（**退出码是判据**）：**14 of 14 ok** —— 尺寸公式、数据长度、静区是白底、**三个定位图案在左上/右上/左下**（右下是数据区，没有定位图案）、确定性、scale/quiet 可调、四类"返回 null"。
  · 过程中**我的期望写错过一次**：把定位图案当成了"左右下角"，被自己的校验抓出来。
- **下一步（应用接线）**：`renderer.js` 增一个 pixmap id（如 4）与 `setQr/clearQr`，`app.js` 在 `status` 里按 `pairingQr`（画二维码）/`pairingQrReason`（显示文字）分别处理。

### ⚠️ 验证纪律（本轮踩到的坑，必须记住）**在我的 WSL 调用里，bash 的 `$?` 始终是 0** —— 连 `false; echo $?` 都打印 0（对照：`wsl ... bash -lc 'false'` 的**外层**退出码是 1 ✓）。
所以：**"退出码是判据"要读外层退出码**（PowerShell 的 `$LASTEXITCODE` / 工具返回的 `[exit code: N]`），或者读 harness 自己打印的结论行（如 `14 of 14 checks ok`、`install-dryrun: OK`）。此前我在 WSL 内用 `echo "exit=$?"` 打印过的那些"exit=0"**不能作为判据**（结论行仍然有效）。
## 无线连接参数：**谁连谁**已查明（2026-11-27，读上游 `core/nearby/WifiConnectionInfo.kt`）

**结论（设计关键）**：无线路径里**车机开网、手机连车机**——车机在 WiFi 组网层（外层类型 33）tag 3 里把一串文本发给手机，手机据此加入车机的网络，再**连车机的 TCP 端口**（`hicarApIp:<车机IP>` + `port`）。
两种模式：
- `HOTSPOT`：**车机开热点**（WPA2-PSK），手机当普通终端加入；
- `DIRECT`：**车机建 WiFi 直连组并当组主**，手机作为组成员加入。

**连接串格式**（`##` 分段，第 2 段内部用 `\n` 分行）：
```
热点：<手机IP>##<SSID>\n<BSSID>\n<密码>\n<频率MHz>\n1##version:3##<TCP端口>##<信道号>##hicarApIp:<车机IP>
直连：<手机IP>##<组名>\n<组主MAC>\n<密码>\n<频率MHz>##version:3##<TCP端口>##hicarApIp:<车机IP>
```
- `<手机IP>`：与车机同网段、且不与别的终端冲突的地址（车机用 `pickPhoneAddress` 选，避开已占用）；直连时手机很可能直接把它配成自己的地址；
- SSID/组名：去首尾引号、反斜杠写成两个、不得含换行/`##`/控制字符；
- BSSID/组主 MAC：小写冒号分隔；
- 密码：WPA2-PSK 明文（8…63 个可打印 ASCII，或 64 位十六进制）；
- 频率：网络真实中心频率（MHz），**填错手机就连不上**；信道号由频率换算（2.4G：`(f−2407)/5`，2484→14；5G：`(f−5000)/5`）；
- `\n1` 与端口后的 `##<信道号>` **只在热点格式里出现**：带 `\n1` 手机按普通 WiFi 加入，不带则按直连组成员加入；
- `version:3` 固定；端口不能是 0。

**对我们的两条直接影响**：
1. **入向连接的结论仍然成立**：手机连车机的 TCP 端口 ⇒ 车机侧防火墙必须放行 —— 我们在第 46 轮把 **41000 在“所有接口”**上放行（`iifname` 不限，正是为了覆盖车机自建 AP/P2P 的接口名未知这一情况）✓ 当时的取舍在这里得到印证。
2. **`phoneIp` 由车机选** ⇒ 车机侧要能知道"本网段已占用的地址"（现实里由车机的 DHCP/AP 侧决定）。

**更正（同日复核）**：`WifiConnectionInfo` / `WifiChannels` / `pickPhoneAddress` **早在更早的切片里就已经移植好了** —— 就在本仓库的 `native/hicar7-recv/src/nearby/wifi.{h,cpp}`（含 `channel_of/frequency_of/is_2g/is_5g/channels_of/bitmap_of`、`encode/parse/pick_phone_address/hotspot_channel/describe`），并且已有用例覆盖。
我本轮按"下一步"去移植时**重复实现了一份**，构建在链接期以 **duplicate symbol** 当场拦住（这也说明"新增模块目录自动纳入构建"的机制在起作用）。
**所以真正还差的不是这一层**，而是：
1. **车机侧起网**（`hostapd` 开热点 / P2P 当组主；`wpa_supplicant`、`connman` 都在系统 D-Bus 上）——平台 I/O，M0 已确认结构可行；
2. 把这串连接参数**喂进面向手机的那条消息**（WiFi 组网层，外层类型 33 / tag 3）——即无线会话的接线。
**教训**：动手移植前必须先在本仓库搜一遍类名（我第 56 轮只搜了上游，没搜本仓库的 `wifi.*`）。

### 再更正（第 58 轮复核）：**无线协议侧其实已经接通**
顺着 `WifiConnectionInfo` 的引用往下查，发现整条**协议链已经在我们的代码里**：
- `session/wireless_session.cpp:781` `WirelessReceiverSession::connection_info(const WifiNetwork&, int port)` —— 从 `WifiNetwork` **构造** `WifiConnectionInfo`；
- 同文件 `:829/:833` —— 把它交给 `nearby_->send_connection_info(info)`，步名 `PHONE_JOIN`；
- `nearby/nearby_session.{h,cpp}` —— `send_wifi_connection_info(WifiConnectionInfo)`（含频率↔信道的合法性检查）；
- `session/wireless_layers.{h,cpp}` —— `BluetoothNearbyAdapter::send_connection_info()` 转发；
- `nearby/data_channel.cpp` —— 用 `WifiChannels` 处理信道位图/2G/5G 判定。

**所以真正缺的只有"平台侧"**：
1. **车机侧起网**：把 `WifiNetwork`（模式/SSID/BSSID/密码/频率/信道）**真的建起来** —— `hostapd` 开热点或 P2P 当组主（M0 已实测 `hostapd` 可激活、`p2p-wlan0-0/1` 已存在；`wpa_supplicant`、`connman` 均在系统 D-Bus 上）；
2. **WiFi 数据端口**：`wifi_port_` 对应的监听（车机在自建网络上的 TCP 监听；防火墙已按"所有接口"放行 41000，见第 46 轮）；
3. 把车机的真实取值（网络名/密码/频率/车机 IP、以及用 `pick_phone_address` 给手机选的地址）喂给上面的 `WifiNetwork`。

**我这两轮连续两次把"已完成的层"当成"待做"**（先 `wifi.*`、再 `wireless_session`）——记录在此，作为流程要求：**接手/继续任何一层之前，先在 `src/` 与 `tests/` 里搜该类名与函数名**。

### 平台侧第一步已落地：hostapd 配置生成（2026-11-27）

`src/net/hostapd_config.{h,cpp}`（**纯函数，离车可测**）：
- `hostapd_config(params)` 生成车机热点的 hostapd 配置：`interface` / `driver=nl80211` / `ssid` / `hw_mode` / `channel` / `[country_code]` / `[ieee80211n]` / `wpa=2` / `wpa_passphrase` / `wpa_key_mgmt=WPA-PSK` / `rsn_pairwise=CCMP`；
- `hostapd_hw_mode(f)` 由频率定 `g`（2.4G）/`a`（5G）；`hostapd_args(config_path)` 给命令行参数；
- **复用既有 `nearby::WifiChannels`**（频率↔信道、2G/5G 判定）→ 与连接参数层**同一套信道标准**，不会两处漂移；
- 密码规则在本文件内实现（`WifiConnectionInfo` 的同名判断**未公开**）——注释里写明**两处必须同步**；
- 6 个用例：2.4G/5G 配置**逐字节**、国家码可选与大小写、网卡名（含 15 字节上限）/网络名（含 32 字节上限与控制字符）/密码/频率各类拒绝 → 全量 **24405 checks / 570 用例 / 0 告警**。

**还没做（都要上车迭代）**：真正拉起 hostapd 并盯它的控制口、把 `local_ip` 与端口**回报给编排器**（`StartWifiNetwork` 的回调）、以及 `serve --wireless` 的接线。

### ⚠️ 真车复核（2026-11-30）：**hostapd 不存在，起网实现要换路子**

上车只读核对（`tools/car/probe-readonly.sh`，输出存在仓库外）得到的事实：

| 事实 | 影响 |
|---|---|
| **`hostapd` 二进制不存在** | 本文档上面的"hostapd 起网"实现**在车上跑不起来** ✗（`net/hostapd_config.*`、`ap_process.*`、`posix_ap_launcher.*` 仍是对的抽象，但得换一个真正的起网后端）|
| `wpa_supplicant` + `connmand` 都 active（D-Bus `fi.w1.wpa_supplicant1`、`net.connman`）| 车上 Wi-Fi 由它们驱动 ⇒ 想开 AP 只能**走它们的 D-Bus**（要在 C++ 里做 D-Bus 客户端，或调用其 CLI/接口）|
| `wlan0` **`dormant`**；`p2p-wlan0-0/1`、`vlan67` 是 **`wlan_bridge` 的成员** | **没有空闲 Wi-Fi 接口**给我们开 AP ✗ |
| **`carplay.service` active** | 原生无线 CarPlay 正占着无线电 ⇒ 护栏会（正确地）拒绝我们开热点 |
| 上行是 `vlan77`（后端 VLAN），**不是 Wi-Fi** | 早前"车机上行也是 Wi-Fi"的担心在本次实测下不成立 |

### A 方案（离车已实现）：**借 connman 的共享热点起网，不自己拉 hostapd**

真车事实：`hostapd` 二进制**不存在** ✗、`connmand` 常驻 active ✓ ⇒ 起网改为让 **connman** 干：

| 动作 | 命令（不经 shell，argv 直传）|
|---|---|
| 起网 | `connmanctl tether wifi on <SSID> <PASSPHRASE>` |
| 收网 | `connmanctl tether wifi off` |
| 读状态 | `connmanctl tether`（认 `wifi:` 行的 on/off）|

**为什么这满足车主的"允许互斥、但不能弄坏功能"**：我们只开关 connman 的 tether **开关**，
**不改它的任何配置**（不写 `wpa_supplicant.conf`、不抢网卡、不动 `wlan0` 的属性）；
`off` 之后原生栈照旧工作 ⇒ CarPlay 能恢复 ✓。对比"自己 hostapd 抢网卡"会留下烂摊子 ✗。

**实现（都可离车测）**：
- `net/connman_tether.{h,cpp}`：命令拼装（**逐字**断言）、输出判定、**幂等**（已 on 不重复下发）、失败如实给原因；
- `net/spawn_command_runner.{h,cpp}`：生产执行器（`posix_spawn` + 输出重定向到临时文件，**不经 shell** ⇒ SSID/密码不会被 shell 解析）；
- `session/wifi_network_platform`：新增"tether 后端"构造（护栏仍**最优先**：被拒时**连命令都不发**）；
- `serve`：`--wifi-ap-backend auto|hostapd|connman-tether`（**默认 auto**：没有 hostapd 就用 connman ⇒ 这台车自动走 A 方案）；
- 护栏按新语义分档（见下），显式接管用 **`--wifi-take-radio`**。

**护栏分档（按车主澄清后的语义）**：

| 档 | 条件 | 行为 |
|---|---|---|
| **硬**（碰了就弄坏原生栈）| 网卡不存在 / **桥成员** / **默认上行** / **网段撞车** | **永远拒绝**（接管也不放行）|
| **软**（只会暂时不可用）| `p2p-*` / `dormant` / 外部 hostapd / **carplay 进程或单元** | 默认拒绝；`--wifi-take-radio` 放行 + 警告"期间 CarPlay 不可用，用完恢复" |
| **会话** | 有手机正连着（`mgu-uplink` 的 `device` 非空）| 默认拒绝（等于打断它）；接管后放行 + 再提醒 |

**上车要验证的四条**（都只读写必要项）：
1. `connmanctl tether` 起网前的输出（应 `wifi: off`）→ 起网后（应 `wifi: on`）；
2. 起网期间原生 Wi-Fi/CarPlay 确实不可用（**这是接受的互斥** ✓）；
3. **收网后**：`connmanctl tether` 回到 off、`carplay` 照旧 active、手机上 CarPlay 能重新连上 ✓（= "不弄坏" 的验收）；
4. 手机能否加入并连上车机端口（`nft` 计数 + 摘要 `units` 增长）。

**离车已验证**：`connman_tether` 用例 6 条（命令逐字、输出解析、幂等、失败原因、空 SSID 不发命令）＋平台 2 条（真下发 `tether wifi on <SSID> <密码>`；护栏拒绝时**一条命令都不发**；`stop()` 发 `off`）→ 全量 **24704 checks / 634 用例 / 0 告警**；`--wifi-ap-backend auto` 在无 hostapd 的机器上正确打印"connman 共享热点（tether）"✓。

### ⚠️ tether 模式下**车机地址由 connman 决定**（第 105 轮修正）

`--wifi-local-ip` 是"**计划值**"，但共享网的网段/车机地址实际由 **connman 的 tethering 配置**决定 ✗ ——
用计划值蒙对是运气，蒙错手机就连不上 ✗。现在起网后**读回真实地址**（`ipv4_of_interface(网卡)`）：

- 读到了 ⇒ **以真实地址为准**写进连接串并用作监听绑定；与计划值不同还会打一条
  `起网提醒：共享网里车机的实际地址是 …（与计划值 … 不同）…` ✓；
- 读不到 ⇒ 用计划值并提醒 `没能读回共享网里车机的地址，先用计划值 …（手机连不上时先查这里）` ✓。

用例用回环做确定判据：计划值 `192.168.66.1`、网卡 `lo`（实际 `127.0.0.1`）⇒ 回报的 `local_ip` 必须是 **`127.0.0.1`** ✓。

### 平台侧第二步：进程生命周期（2026-11-27）

`src/net/ap_process.{h,cpp}` —— 把**可离线验证的顺序/幂等/失败语义**先钉住，上车只剩进程细节：
- `ApLauncher`（**可注入端口**：`launch/terminate/running`）——车上用进程实现，测试用假实现；
- `HostapdManager::start(params)`：**先写配置（`<runtime_dir>/hostapd.conf`）再拉起**（顺序反了 hostapd 会以空配置起来）→ 成功后 `running()` 为真；**幂等**（已在跑就直接成功、不重复拉起）；**失败如实报原因**（写配置失败 / 拉起失败各给一句），**绝不假装网起来了**；
- `stop()`：没在跑也安全；停下来后可以重新 `start()`（会重新拉起）。
- 6 个用例（假进程端口 + **真实临时目录**，配置写下去再读回逐字节比较）：先写后拉、幂等、拉起失败不假装、停止→重启、写配置失败时**不拉起**、路径规则 → 全量 **24433 checks / 576 用例 / 0 告警**。

**还差**：真正的 `ApLauncher`（fork/exec hostapd + 盯控制口）、把网络详情（`local_ip`/端口）回报给编排器、`serve --wireless` 接线。

### 身份一致性：二维码与认证**同源**（2026-11-30 核对）

上车前最容易埋雷的是"两处各写一份车型编号"——手机用它算车机 ID，算错就认证失败。核对结果：

| 用处 | 取值来源 |
|---|---|
| 二维码 `moduleid`/`submoduleid` | `identity.host().model_id` / `.sub_model_id`（`pairing_qr_code.cpp:73-74`） |
| 无线配置里的二维码 | `identity_.host().model_id` / `.sub_model_id`（`wireless_config.cpp:116-117`） |
| `deviceId` | `DeviceId::derive(model_id, sub_model_id, bluetooth_address)`（`identity.cpp:97`） |
| 蓝牙层载荷 | `test_nearby_ble.cpp:50` 的"6+2 拆法"用例覆盖 |

⇒ **只有一份来源**（`IdentityAssets::host()`），并且 `HostIdentity::make` 会校验 6 位/2 位大写十六进制（`identity.cpp:75-76`）。
判据已并入上车那条命令：`tools/car/preflight-wireless.sh` 里"配对载荷"那一项会跑 `check-pairing-status.js`（7 项断言）。
（**不写项号**：项号随检查增删而变，写死就会像上一版那样过时 ✗。）
**离车实测**：`preflight-wireless: OK`（**21/21**，含"配对载荷自检通过（7 of 7 checks ok）"、四份清单/布局/状态一致性自检、"起网失败⇒转有线不空转"回归、以及 `--selftest`）。

### ⚠️ 无线控制端口：**随机端口会被防火墙挡掉**（2026-11-30 发现并修）

核对"手机要连的那个端口从哪来"时发现：无线阶段的内嵌控制监听由 `ControlLink::wifi()` 决定，
而它原本写死 `link.port = 0; // 系统分配`（上游行为）——**手机被连接串告知的是一个随机端口**。
可我们随组件安装的放行规则只开了 **41000** ⇒ 在默认拒绝的 input 链上，手机的连接会被丢掉，
表现为"网起来了、手机也加入了，但连不上车机"。

**修法（不去放宽防火墙）**：让端口**可指定**，车上固定成放行端口。
- `ControlLink::wifi(local_ip, key, phone_version, port = 0)`（0 仍表示系统分配，上游语义不变）；
- `WirelessReceiverConfig` 增 `wifi_port`（0 = 系统分配；非 0 时校验 1..65535，否则抛 `RangeError`）；
- `wireless_session.cpp` 建内嵌编排器时传 `config_->wifi_port()`；
- `serve --wireless` 把 **`--port`**（部署时 `41000`）作为该端口 ⇒ 与放行规则一致。

新增 `tests/test_control_link.cpp`（3 例）：指定端口被采纳、默认仍是 0、手机版本不丢。
**顺带确认**：无线阶段的数据面是**内嵌复用有线编排器**（`wired_`，`wireless_session.cpp:793-801`），
所以"有线暂不做实测"只是不做插线验证，其**代码路径仍会被无线用到**。

### 平台侧第三步：真正的进程端口（2026-11-27）

`src/net/posix_ap_launcher.{h,cpp}`：
- **`posix_spawn`**（不是 fork+exec）：exec 失败能在**调用处**拿到 errno，不用在子进程里绕一圈；
- **持 pid**：`running()` 用 `waitpid(WNOHANG)` 回收已退出的子进程；`terminate()` 先 SIGTERM、**宽限 2 秒**不退再 SIGKILL，并回收；
- **同一 launcher 拒绝重复拉起**；析构时先清子进程（不静默留孤儿）；
- **安全取舍**：只终止**自己拉起的那个 pid** —— 绝不做 `pkill -f hostapd`（车机上还有别的服务）。
- 4 个**真实子进程**用例：拉起失败如实报错、秒退子进程被回收、长命子进程可终止且拒绝重复拉起、管理器端到端驱动真进程（**幂等：第二次 start 的 pid 不变**）→ 全量 **24453 checks / 580 用例 / 0 告警**。

**还差**：把网络详情（`local_ip`/端口）回报给编排器、`serve --wireless` 接线。