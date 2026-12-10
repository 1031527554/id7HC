# 上车操作单（iDrive 7 / MGU）——每一步都有判据

> 这份单子只写**能判定的东西**：每个动作都给出「看哪里 / 什么算通过 / 常见的假通过」。所有计数都能在
> `--summary-json` 或应用事件里看到（见 `docs/serve.md`、`docs/verification-status.md`）。
> 车机侧一切"只读探测"的做法见 `docs/m0-probe-guide.md`；**本单不含任何"改车机文件"的步骤**。

## 优先级（2026-11-30 决定：**无线优先（A 方案），有线暂不做**）

无线走 **A 方案**：**借车机已有的 Wi-Fi 栈**（connman 的共享热点），**不自己拉 hostapd**
（真车实测 **hostapd 不存在** ✗、`connmand` 常驻 ✓、`busctl` 在 ✓）。按 **4（无线）→ 1（装机）→ 0（前置）→ 5（收尾）** 走；
第 2 节（有线）与第 3 节（音频）先跳过，等无线通了再回来。

### 无线（A 方案）四步

**① 只读核对**（`probe-readonly.sh` 6b/7 节）：起网工具（`connmanctl`/`busctl`）、当前 `tether` 状态、`carplay` 状态、
被桥接的网卡、上行网卡。**"被桥接"或"默认上行"的网卡绝对不碰**（硬条件）。

**② 起服务**（`auto` 会自动选 connman；`--wifi-take-radio` = 你确认"现在用 HiCar，CarPlay 先停"）：

```sh
./hicar7-recv --serve --wireless --port 41000 --identity <身份文件> \
  --bluetooth <车机蓝牙地址> \
  --wifi-ap-backend auto --wifi-take-radio \
  --wifi-interface <网卡> --wifi-ssid <SSID> --wifi-passphrase <密码> --wifi-local-ip <计划IP>
```
**地址不用猜**：共享网的网段/车机地址由 **connman** 决定 ⇒ 服务起网后会**读回真实地址**写进连接串并绑定监听；
与计划值不同会打 `起网提醒：…实际地址是 …`（**不要再手动 `ip addr add`** ✗）。

**③ 验收四条**：

| 判据 | 怎么看 |
|---|---|
| **屏幕看得出状态** | 状态栏显示 `无线（未接管）· <后端>` 或 **`无线接管中（CarPlay 暂停）· <后端>`**（后端 = `connmanctl`/`busctl`/`hostapd`）；起网被拒时显示短码（如 `WIFI BUSY`），**短码优先** |
| **日志看得出路径**（第 132 轮起）| 每轮都会打印 `本次以**无线**路径服务` / `本次以**有线**路径服务`；起网失败会打印 `本轮无线从未就绪…⇒ 放弃无线，下一轮以**有线**路径服务` ✓（**√ 关键**：出现多次"以无线路径服务"= 空转 bug 复发 ✗）|
| 起网成功 | 日志 `起网工具 connmanctl` / `busctl(connman D-Bus)`；`connmanctl tether` 变 `wifi: on` |
| 互斥是预期 | 起网期间原生 Wi‑Fi/CarPlay 不可用（**这是接受的**，不是故障）|
| **收网后 CarPlay 恢复** | `connmanctl tether` 回 `wifi: off`、`carplay` 仍 active、**手机能重新连上 CarPlay** ⇐ **"不弄坏" 的验收** |
| 手机真连上 | 手机扫码加入 → 摘要 `units` 增长、`nft` 里 41000 的 `packets` 增长 |

**④ 回滚**：正常由服务收尾自动 `tether off`；异常时手动 `connmanctl tether wifi off`
（busctl 走法：`busctl call net.connman /net/connman/technology/wifi net.connman.Technology SetProperty sv Tethering b false`）✓。
我们**不改 connman 配置、不写 `wpa_supplicant.conf`、不动网卡属性** ⇒ 收网即复原 ✓。

**⑤ 异常退出后的兜底（自动）**：起网成功时服务会写一个**我们自己的标记** `/run/hicar7-recv/tether-owned` ✓；
正常收网时删掉 ✓。**下次启动**时若「标记在场 **且** `tether` 为 `on`」⇒ 自动收掉遗留热点并清标记 ✓，
日志写 `启动兜底（遗留热点）：收掉了上次异常退出留下的热点（原生 Wi-Fi 已交还）` ✓。
**没有标记就一律不碰** ✓ —— 你自己开的热共享绝不会被我们关掉。
（想看/想手动确认：`ls -l /run/hicar7-recv/tether-owned`；手动收：上面的 `tether off` 命令 ✓。）

### ③.6 自动重连（已实现，不依赖蓝牙）

**机制**（四件与蓝牙无关的事）：
1. **固定 SSID/密码** ⇒ 手机 OS 记得这个网络，靠近自动加入 ✓；
2. **连接码持久化**（`--pin-file /var/opt/hicar7-recv/pin`）⇒ 车机/服务重启后仍是同一个码 ✓；
3. **热点常驻**（`--wifi-keep-hotspot`）⇒ 手机离开期间网络仍在，回来即可加入 ✓（真正收网移到"服务不再监听/退出"时 ✓）；
4. `--relisten` ⇒ 手机走后继续监听，来即服务 ✓。

**验收（上车按顺序做）**：
| 步骤 | 期望 |
|---|---|
| ① 首次配对（扫码 / 输 6 位码） | 成功进入会话 ✓ |
| ② 手机离开 / 关掉 HiCar | 日志 `无线会话结束，热点**保持**（自动重连：手机回来即可加入）` ✓；`connmanctl tether` 仍为 on ✓ |
| ③ 手机回到范围 | **系统自动加入已知 Wi-Fi** → 自动连上 41000 → 用**同一个码**认证 ✓ ⇒ **无需再扫码** ✓ |
| ④ 服务重启一次再重复 ③ | 仍用同一个码 ✓（日志 `沿用已保存的连接码…` ✓）|

**两条要在车上特别确认的事**：
- **第二次会话的护栏判据必须与第一次一致** ✗：我们自己的热点起来后，不能让"桥成员/默认上行/网段"这些**硬条件**被误触发（否则第二次会拒绝起网 ⇒ 回落有线 ⇒ 自动重连名存实亡 ✗）。日志里看每轮是否都出现 `本次以**无线**路径服务` ✓。
- **安全取舍**：热点常驻意味着 **SSID 一直可见** ✓；但会话仍由**连接码 + 端口**把关 ✓。若不接受常驻，去掉 `--wifi-keep-hotspot` 即回到"会话结束就收网" ✓（代价：手机回来要重新扫码 ✗）。



```sh
sh tools/car/try-connman-tether.sh <SSID> <密码>          # 空跑：只打印计划，一个状态都不改
sh tools/car/try-connman-tether.sh <SSID> <密码> --yes    # 真的起一次 → 观察 → 自动关回去 → 核对恢复
```
它的安全设计：**默认空跑** ✓；真跑时用 `trap … EXIT INT TERM` **保证退出前一定 `tether off`**（Ctrl-C/报错/超时都一样）✓；
结尾核对两条：`tether` 回到 off ✓、`carplay` 仍 active ✓（= "不弄坏" 的验收 ✓），据此决定退出码。

它还会在**起网前 / 起网后 / 收网后**各打一次只读快照（`probe-readonly.sh snapshot <标签>`），一次跑完就有完整证据链：

```sh
sh tools/car/probe-readonly.sh snapshot before-tether-on    # 也能单独用，随时看现状
```
快照内容（全部只读、跨次可比）：`time` / `tool(connmanctl|busctl)` / `tether` / `carplay` / `aapd` /
各网卡的 `state`+`brport`（是否被桥接）/ `ipv4` / `hicar7-unit` / `nft-41000`（我们端口放行条数）。

快照会**同时落盘**到 `/tmp/hicar7-snap/<标签>.txt` ✓，于是可以自动对照、一眼看出什么变了：
```sh
sh tools/car/probe-readonly.sh diff before-tether-on after-tether-off
#   例：tether: off → on     carplay: active → inactive     ← 起网期间互斥是预期
#   收网后应看到 tether 回 off、carplay 回 active = "没弄坏" ✓
```
`try-connman-tether.sh` 跑完**自动**打这一段对照 ✓（diff 用纯 shell 实现，不依赖车机上有没有 `diff` ✗）。
**屏上出现这些短码 = 起网受阻**（屏幕只能画 ASCII；**详细中文原因一定在 journal 里**）。
护栏在**服务启动时就会检查一次**（配置面齐了的话）：所以"Wi-Fi 被 CarPlay 占着"这类问题**不用等手机连上**
就能在 journal 里看到——`无线起网被护栏拒绝（WIFI BUSY）：…；本次退回有线路径`（此时服务跑有线，仍可用）。

| 屏上短码 | 含义 | 怎么办 |
|---|---|---|
| `WIFI BUSY` | **无线电被别人占着**：网卡是桥成员 / 是默认上行 / 已有 hostapd / 有 carplay 进程 | 这就是"不破坏 CarPlay"的保护。看 `probe-readonly.sh` 6b/7 节；挑车机不用 CarPlay 的时机再试 |
| `WIFI SUBNET` | 我们选的网段与车机上行撞车 | 换个网段（如 `192.168.66.0/24`），别用上行那个 /24 |
| `WIFI IFACE` | 网卡不存在或没指定 | 检查 `--wifi-interface` 是否写成车机上真实存在的网卡 |
| `WIFI CONFIG` | 参数不合法（网络名/密码/频率） | journal 里有确切原因（例如"网络名不能为空"） |
| `WIFI FAILED` | 其它起网失败 | 看 journal 里 `起网失败（WIFI FAILED）：…` 那句 |

**连接码不用给**：`--wireless` 且未给 `--pin` 时，服务自己生成一个 6 位码，写进二维码并随 `status.pin` 下发给应用显示
（日志里**不出现**这个码）。缺 `--bluetooth` 时服务会**明确说明并退回有线**，不会空转。

三个前提（缺一个就别开）：

| 前提 | 为什么 |
|---|---|
| **车机没在用无线 CarPlay，也没靠 Wi-Fi 上行** | 无线 CarPlay 与我们的无线 HiCar **都要车机开 AP**，只有一块 Wi-Fi 芯片 ⇒ **互斥**。服务会自己拒绝（桥成员/默认上行/已有 hostapd/carplay 进程/网段撞车），但先跑 `probe-readonly.sh` 的 **6b/7 节**看得更清楚 |
| **`/etc/default/hicar7-recv` 里写了 `HICAR7_BLUETOOTH=AA:BB:CC:DD:EE:FF`** | 单元用 `--wireless --bluetooth "${HICAR7_BLUETOOTH}"`；没写/写错会**明确说明并退回有线**（不会空转） |
| 网卡上有我们配的地址 | 无线阶段的控制监听**绑这个地址**（`ControlLink::wifi` 的 bind_host），地址不在就没有可绑的 |
| 启动时 `--port 41000` | 该端口就是**手机要连的端口**（写进连接串），必须与放行规则一致；不给就变成随机端口，会被挡 |
| 网卡的 MAC 可读 | BSSID 用它的真实值，不能编 |

## 0. 前置（离车就能做完）

**版本前提（2026-12-02 按上游最新核定）**：
- **`mgu-deploy ≥ 0.8.36`** —— 上游 `#409` 修了"更新被中途打断会另起 uid、旧 home 永久占 uid"，并回收遗留 home、修卸载 uid 竞争 ✓。**我们要反复装/卸**（§1 与 §5），uid 用尽会让**任何**应用（含车机自带）装不上 ⇒ **这条是硬前提**，装之前先在 Store 里确认版本。
- **`mgu-render ≥ 0.6.26`** —— 我们要的能力各自的门槛：NV12 `≥0.6.24`、整屏 `touch_area ≥0.6.25`、多指 `≥0.6.21`、控制器分部件 `grab ≥0.6.22`、`alive() ≥0.6.26`；`0.6.29` 另含稳定性修复（可选）。**实车已是 0.6.26 ✓，不需要升级** ✓。
  ⚠️ **更正（2026-12-10）**：本文档以前写"上游在 **0.6.29** 才加 `mguProvides: "renderer"`，更旧会被 Store 拒绝"—— **那句是错的** ✗。在上游**全量**历史里，`mgu-render/component.json` 从仓库第一个提交起（`e9da2bd`，0.3.0，2026-10-27）**就有** `mguProvides: "renderer"`（0.6.12 / 0.6.25 / 0.6.26 全都有）；当初引的 `37702a8` 只是那个**浅克隆**里该文件首次出现的位置 ✗。真正与"能力声明"配套的安装端支持是 **mgu-deploy / mgu-updater `0.4.0`**（`deploy/CHANGELOG.md` 的 "Capabilities: a tool's `mguProvides`"），实车 0.8.36 ✓ 满足。
- 上游 **OpenHC 已宣布暂停更新**（README 明确写"为 GTA6 暂停"）⇒ 我们的移植基线就停在 `5acc74f` ✓，不必再追。

**外部参考（同一目标的另一个项目，仅作线索、未经验证 ✗）**：`SleepyK911/HCX-for-iDrive-7`（有线 HiCar + ICCOA CarLink，宝马 ID7/MGU；结构与我们相同：OAP 应用 + 一个"USB 服务"root 组件）。它公开的**说法**里有三条值得我们上车时**专门核对**：
1. **音频经 SmartX 路由到车载音响**，且内测版还要"首播校准与手动恢复" ⇒ 与我们 M0 看到的厂商插件 `smartx` 吻合；说明**第一次出声可能需要额外初始化**（我们 §3 的判据要给这一点留出排查空间）。
2. **首次投屏会重新绑定视频图层** ⇒ 与我们走 mgu-render 视频通道的设计一致；§2 第一次出画面时要专门确认图层绑定。
3. 高画质档可请求 **1920×720 @ 最高 60fps** ⇒ 我们从 720p30 起步是保守的，可作后续调优上限。
该仓库目前**只有说明与实拍图、没有源码** ✓ ⇒ 只能当线索，不能当实现依据。
**上车第一件事：跑只读核对脚本**（不改车机任何文件，退出码即判据）：

```sh
sh tools/car/probe-readonly.sh            # 打屏；要看落盘就传个路径（写在 /tmp，用完自行删）
```
它逐项核对：内核/glibc/固件、组件是否已装、**防火墙上 41000 的放行与计数**、VA-API 与 `/dev/dri`、
声卡与 ALSA、网卡与起网工具（hostapd / wpa_supplicant / connman）、**上行网卡与无线网卡是不是同一块**
（同一块就会挤掉车机自己的网），**原生 Wi-Fi / 无线 CarPlay 占用（6b 节）**，以及权限与运行目录。
结尾给"阻塞项"数量：**0 才能继续**（注意：**装机前**跑必然看到 **1 项** —— 41000 放行规则**由随包的 `fw.sh` 在装机时创建** ✗；**装机后**复跑应回到 0 ✓）。

**只想问一句"这块网卡现在能不能开热点"**（只读、不起服务、不需要身份文件）：

```sh
/var/opt/hicar7-recv/current/hicar7-recv --check-radio --wifi-interface <网卡> --wifi-local-ip <车机IP>
# 退出码 0 = 可以开；3 = 被护栏拒绝（会打印中文原因与短码）
```
它与服务里的护栏**共用同一份逻辑**（`net/wifi_radio_guard.*`），所以不会出现"诊断说行、服务却拒绝"。

| 项 | 怎么做 | 判据 |
|---|---|---|
| 身份文件 | 从官方 APK 取 `assets/openhc-identity.json`（`docs/runbook-mgu.md` §2.2），放到**仓库之外** | `node tools/app/check-identity.js <文件>` → **12/12** |
| 车机蓝牙地址 | 从车机界面/BMW 工具读出真实地址（MGU 的 Linux 侧读不到） | 形如 `AA:BB:CC:DD:EE:FF`；**不能用** `02:00:00:00:00:00`（`build_pairing_qr` 会拒绝） |
| 连接码 | 定下这次要显示的 6 位数字 | `--pin 123456`（保留前导 0） |
| 键盘位图可画 | 应用只支持 ASCII 字模 | 状态文案里**不要**出现中文（中文的原因要去日志看） |
| 离车全绿 | `sh tools/build/isolated.sh`、`node tools/app/run-tests.js`、`install-dryrun`、`app-link-dryrun`、`validate-catalog` | 25106 checks / 686 用例 / 0 失败；应用 457 checks；52 of 52；13/13 |

## 1. 装到车上

**装法（2026-12-04 起的主路径：车机 Store 加源）** —— 完整的发布/源说明见 [`publishing.md`](publishing.md)：

1. **身份文件不用你手工放** ✓（2026-12-04 起）：它**打进 tool 包**，装机时由 `component.json` 的 `files[]` 自动落到
   `/var/opt/hicar7-recv/current/openhc-identity.json`（`0600`；⚠️ 在 **`current/` 下** —— 随包文件都装进
   `versions/<版本>/`，根目录下只有 `current` 这个软链，2026-12-10 更正）。包里的那份是**打包时**从仓库外注入的（`HICAR7_IDENTITY`，
   来源见 `docs/runbook-mgu.md` §2.2）⇒ **仓库里永远没有它** ✓，也不必再 `scp`/`chmod` ✓。
2. **Store → Sources → Add source**：填 **`1031527554/id7HC`**（或 `https://github.com/1031527554/id7HC`），
   出现选单后**选 `Releases`** ⇒ 它会去取 **tag 名为 `catalog` 的 Release** 里的 `catalog.json` 与产物。
   ⚠️ **不要选"分支"** —— 分支通道按 `mgu-repo.json` 的 `service` 找 `native/hicar7-recv/hicar7-recv`，我们没有那个路径 ✗。
3. **装之前确认三个前提**（缺了 Store 会直接拒绝或应用装不上）：
   - `mgu-deploy ≥ 0.7.0`（看 `/var/opt/mgu-deploy/current` 软链；**实车 0.8.36 ✓**）；
   - 一个提供 **`renderer`** 能力的工具 —— 应用的 `mguNeeds:["renderer"]` 要靠它；**实测门槛是版本必须够我们用**（`≥0.6.26`，见 §0；实车 0.6.26 ✓）。缺提供者时 Store 会直接拒绝安装（`… needs a renderer: install … first` ✗）；
     `probe-readonly.sh` 的「前置能力 · renderer」段会直接给出结论 ✓；
   - 一个提供 **`oap-sdk`** 的 **donor**（**应用包是 `build: unit`，由车机 updater 用车上 donor 的 oap-sdk 在车机上构建**）——
     Store 应用自身就带（11-07 装 Store 时用的是 `ts_diagnostic_service@4.20.2`）；`probe-readonly.sh` 的
     **「装机前提 · OAP 生态」** 段会列出候选 ✓。⚠️ 顺带更正一个我犯过的错：OAP 应用在 **`/var/opt/public/oap/`**
     （Store 就在 `/var/opt/public/oap/oap_<uid>/`），**不在** `/var/opt` 顶层 ✗——别只看顶层就说"Store 不在"。
4. 装 **tool 组件**（`hicar7-recv`）→ 它会随包跑 `fw.sh` 插入 41000 放行规则并起 systemd 单元；再装**应用**（`hicar7_app`）。
   ⚠️ **首次装完必须重启一次车机再查"服务起没起"** ✓（2026-12-10 更正）：新工具的单元要等 **`recmgr` 在开机时读到条目**才会起
   （`mgu-deploy.js` 的 `applyRestarts`/`recmgrLoaded`；它自己会把组件标成"下次开机起"）⇒ 装完那一刻 `systemctl status` 是 `inactive` **属预期**，
   不是故障。**重启后**才按下面的判据表查服务 ✓。
5. **无线要另配一处静态文件**（可选，只影响无线）：`/etc/default/hicar7-recv`（可从包里的
   `hicar7-recv.default.example` 抄）—— 不写它服务走**有线**（这是安全的默认 ✓），但**无线永远不会被触发**。
   跑 `probe-readonly.sh` 的第 **2b 段**会告诉你它有没有/值合不合法 ✓。
6. 装完**长按屏幕左上角 2 秒**可看服务日志（内存里最近 256 行，带时间戳）——排障第一站 ✓。

```sh
# 安装后的落位（判据用）
#   /var/opt/hicar7-recv/current/openhc-identity.json   root:root 0600   ← 随包文件都在 versions/<版本>/，根目录只有 current 软链
#   /var/opt/hicar7-recv/trust.bin, /var/opt/hicar7-recv/pin   运行期自己建（工具根目录）
#   systemd 单元 hicar7-recv.service + hicar7-recv-fw.service（都 WantedBy=oapcontroller.service）
#   /etc/default/hicar7-recv   可选；无线必需（第 5 步）
```
| 判据 | 怎么查 |
|---|---|
| **装完先重启** | 首次装完单元是 `inactive`（等 recmgr 开机读表）⇒ **重启车机**，再查下面两行 ✓ |
| 服务起来了 | `systemctl status hicar7-recv` → `active (running)`；`/run/hicar7-recv/` 下有 `control.sock`、`events.sock` |
| 端口放行生效 | `nft list chain ip filter input \| head` → 我们那条 `tcp dport 41000 counter accept` 在**链首**，且 `packets` 会随手机连接增长 |
| 应用装上 | Store 里出现磁贴（条目描述里写着 **BETA**）；应用起来后能连上 `control.sock`（服务摘要里 `ops` 增长） |
| 日志看得见 | 长按左上角 2 秒 → 出现 `BETA LOG n/256` 表头与带 `HH:MM:SS` 的行；看不到 ⇒ 看服务在不在跑 |

**假通过**：只看到 unit `active` 而 `control.sock` 不存在 → 多半是身份文件读失败（看 `journalctl -u hicar7-recv` 第一屏）。

## 2. 有线路径（手机插线）

**画质档（2026-12-02 起可选）**：`--video <宽> <高> <帧率>` ✓，例如**面板整屏 60fps**：
```sh
--video 1920 720 60
```
- **默认不变**：`1280 720 30` ✓（`serve.h` 的默认值没动 ✓，不开这个旗标时行为与以前完全一致 ✓）；
- 取值校验：宽 320..4096、高 240..4096、帧率 10..120 ✓，不合法**当场报错并退出 2** ✓（不静默夹取 ✗）；
- ⚠️ **未实机验证** ✗：1920×720 NV12 单帧 4.15 MiB、60fps 约 **249 MB/s** 的 `/dev/shm` 写 + 纹理上传（对比 720p30 约 83 MB/s）—— 硬解与渲染器在 MGU 上扛不扛得住**没量过** ✗。上车判据见 `media-input-path.md` §2.4（服务侧 `seq` 增量/时间 ≥ 实测帧率、CPU/温度、画面是否撕裂）；**测不过就退回 720p30** ✓。

> **第 108 轮修掉一个坑**：有线控制通道原来默认开启"只接受连到本机地址的连接"筛选 ✗，
> 而 `--local-ip` 默认是占位值 `192.168.66.100` ⇒ 手机会**连上就被踢** ✗。现在**只有显式给 `--local-ip` 才开筛选** ✓
> （默认关，日志会写一行说明）。若有线**媒体**通道异常，再显式给 `--local-ip <车机在 USB 侧的真实地址>` ✓。


| 步骤 | 判据 |
|---|---|
| 插线后手机来连 | 应用事件 `phase` 从 `waiting` → `connected` → `authenticated` → `projecting` |
| 首轮协商完成 | 服务日志出现控制监听端口；摘要 `sessions_completed` 只在**会话收尾**后 +1 |
| 视频真的到了 | 摘要 `units`、`bytes`、`keyframes` 增长；`gaps` 不持续增长 |
| **硬解** | 带 `--decode` 启动 → 摘要 `decoder:"active"`；若打不开会打印确切原因（`--decode：打不开 /dev/dri/renderD128…`）并**继续服务**；`frames_written` 增长即真出帧 |
| 上屏 | 应用 `frames_shown` 增长（应用报了 `frameShown`）；车上能看到画面 |
| 触摸回控 | 点屏幕 → 摘要 `input_forwarded` 增长；`input_dropped` 不涨（涨了说明契约校验拒了某类输入） |

**假通过**：`units` 涨但 `frames_written` 一直 0 → 解码没起来（看 `decoder` 字段与 `--decode` 的报错）。

## 3. 音频（`--serve --audio --audio-device plughw:0,0`）

> ⚠️ **2026-12-02 重要线索：我们默认写的 `plughw:0,0` 很可能不是车机期望的出口** ✗。
> 外部实战（`IterioDev/car-apps` issue #4，21 条评论 ✓ **未在我们车上验证** ✗）表明：MGU 上第三方应用出声的**唯一通路是厂商 ALSA 插件 SmartX**（`libasound_module_pcm_smartx.so`），
> 写法是 `plug:smartx:<Sink>`；**光打开+写不够** —— 不把源接到喇叭上时，"SmartX 的播放缓冲不会排空"✗。
> - iDrive 8 + Harman Kardon 成功案例：写 `plug:smartx:MediaSink_AudioOut_Front_CF_48_COMBINED_STEREO_MULTICHANNEL`（**8 声道 S16LE@48k** ✓），
>   并且**先拿音频焦点**（`mediaapp` 的 `DynamicMediaPlayer`，SOME/IP **`0xB0C0` v1.0 instance 1** ✓，`getAudioFocus(...)` → 等 `HAS_FOCUS` + `CS_CONNECTED` ✓）；
> - **iDrive 7 + HiFi 成功案例**：直接写 **`plug:smartx:CarLifeMedia_CF_48_STEREO`**（立体声 S16@48k ✓）—— **代价是没有媒体控件** ✓；
>   同线程里 ID7 走 SOME/IP 焦点时**拿到 `E_UNKNOWN_SERVICE (0x02)`** ✗（0xB0C0/instance 1 在接口定义里有 ✓、32501–32504 也在听 ✓）。
>
> **本车实测（M0，2026-11-27，`m0-20261127.out`）** ✓ —— 比外部线索更硬，直接改变了尝试顺序：
> - `smartx` 插件在 **`/usr/lib/alsa-lib/`** ✓；**`/usr/lib/libCarLifeMedia.so` 在车上** ✓
>   ⇒ 外部那条 iDrive 7 成功写法的 sink 名（`plug:smartx:CarLifeMedia_CF_48_STEREO`）**在本车有后背库** ✓✓
> - **音频 DSP 控制是 Harman 的 SOME/IP 服务**：`libcom.harman.infotainment.entertainment.audio.dsp.dspcontrol.{common,proxy,stub.core,stub.someip}.someip.so` ✓
>   ⇒ 要"拿焦点/被路由到喇叭"，**优先找它** ✓（比外部提到的 `mediaapp` `0xB0C0` 更可能是本车的正主 ✓）
> - CarPlay 媒体框架 = **Cinemo**（`libNme*.so`、`cinemo/libNmeAudioMP3.so`）✓；`aapd.service` + `carplay.service` 都在 ✓
> - 播放口 `pcmC0D0p`/`pcmC0D1p` ✓（还有 `comprC0D4..D7` 压缩卸载设备 ✓）
> - **当时没探 `/usr/share/alsa/**`** ✗ ⇒ 这正是 `probe-audio-path.sh` 要补的第一块 ✓
>
> **2026-12-04 真车实测（只读探针，结论 A：三通道各有专名）** ✓✓ —— 直接照名字指 `--audio-device` 即可：
> - **媒体** → `plug:smartx:CarLifeMedia_CF_48_STEREO`（48k / S16 / 立体声 ✓，外部 iD7 成功先例就是它）
> - **导航** → `plug:smartx:CarLifeNavigation_CF_24_MONO`（24k / 单声道）
> - **语音** → `plug:smartx:CarLifeSpeech_CF_24_MONO`（24k / 单声道）
> - 另有 `CarLifeSink_CF_24_MONO`、iD8+HK 那条 8 声道 `MediaSink_AudioOut_Front_CF_48_COMBINED_STEREO_MULTICHANNEL`，以及 ECNR / SpeechSink(1MIC/2MIC) / ECall / TelRing / Voip / Nuance / SDARS 等，共 **24 个**（名单出自 `/usr/share/alsa/alsa.conf.d/50-smartx.conf` 与 `/etc`；全名单见台账 #195）✓
> - **焦点**：`/etc/oap/someip/someip-interfaces.json` 里确有 `DynamicMediaPlayer` / `getAudioFocus` ✓，且 **vsomeipd 正在 LISTEN 32501–32504** ✓；而 Harman 的 `…dspcontrol.proxy.someip.so` 里只看到 `setSamplingRateAsync` 一类 DSP 控制、**没看到 focus API** ✗ ⇒ "先试 Harman DSP 拿焦点"这条优先级**下调** ✓
> - **当前占用**：`/usr/bin/AlsaRoutingAdapters -p /usr/share/audiomanager/SmartXMGU.bin`（pid 2260）持有播放口 ✓；`carplay`/`mediaapp`/`aapd`/`carlife`/`mediaengine`/`vsomeipd` 都在跑 ✓；`aplay` 不存在（正常）✓
>
> **本车（iDrive 7 + Harman Kardon）的尝试顺序**（都属"改状态"，**逐条单独授权** ✓）：
> 1. ~~先只读跑 `probe-audio-path.sh`~~ **已完成** ✓（2026-12-04：24 个 sink 全名单 + 焦点接口 + 占用者都拿到了 ✓）；
> 2. 试 **`plug:smartx:CarLifeMedia_CF_48_STEREO`**（立体声 S16@48k ✓）—— 本车有该库 ✓、外部 iD7 有成功先例 ✓；
> 3. 若"缓冲不排空" ⇒ 说明要焦点：**先试 `mediaapp` 的 `DynamicMediaPlayer` / `getAudioFocus`**（本车接口定义与 vsomeipd 端口都在 ✓；外部正是卡在 iD7 的这一步 ✗），Harman DSP 那条**降到次选**（本车那个库里没看到 focus API ✗）；
> 4. 若必须走 8 声道 HK 那条（iD8+HK 先例 ✓）：**三项能力已实现 ✓**（2026-12-02，离车有用例 ✓、默认全关 ⇒ 行为不变 ✓）：
>    `--audio-channels 8`（强制设备声道数 ✓）、`--audio-fill-pairs`（把 L/R 复制进每一对 ✓，关着则多出来的对写 0 ✓）、
>    `--audio-prefill-ms 120`（打开后先写这么多毫秒静音把缓冲填上 ✓，某些 sink"启动阈值＝整缓冲"不填满就不排空 ✓）。
>    组合示例（**仍是改状态，需单独授权** ✓）：`--audio --audio-device plug:smartx:<HK sink> --audio-channels 8 --audio-fill-pairs --audio-prefill-ms 120`。
>    上车看摘要里的 `audio_device_channels` / `audio_source_channels` / `audio_upmixed_packets` / `audio_prefill_bytes` ✓ —— 一眼分辨"没写进去"还是"写了没排空" ✓。
> **`probe-audio-path.sh`（只读）会打印什么**：① ALSA 配置里**所有 `smartx:<Sink>` 名字**（直接回答"媒体/导航/语音三通道分别叫什么" ✓）、② 车机 CarPlay/CarLife/Cinemo 进程各打开什么设备与库 ✓、③ 厂商库里出现的 sink 名与焦点接口 ✓、④ 焦点机制与端口 ✓。
> 结论按 A/B/C 对号：**A** 多个 sink ⇒ 三路分别映射 ✓；**B** 只有 CarLife/Media sink ⇒ 我们自己在应用侧把三路混好再写这一条 ✓；
> **C** 厂商库里有更具体的名字/参数 ⇒ 照它写 ✓。
>
> **真要试写 smartx 属于"改状态"** ⇒ 单独授权后再做（先只读拿到上面四项 ✓，再决定试哪条 ✓）。


| 项 | 判据 |
|---|---|
| 声卡打开 | 启动日志 `--audio：ALSA sink(plughw:0,0, 48000Hz/2ch s16le)`；摘要 `audio:"active"` |
| 真的在放 | `audio_packets`、`audio_frames_written`、`audio_bytes_written` 增长 |
| 编码受限时 | 手机发 AAC 时 `audio_unsupported` 增长且原因明确（**这是如实拒绝，不是故障**） |
| 欠载 | `audio_recoveries` 有少量正常；`audio_write_errors` 持续增长要查（缓冲/设备被占） |
| 焦点 | 通话进来时消息流里出现 `手机音频焦点：…`；对应路音量变化；`focus_messages` 增长 |

**已知限制**：不做采样级跨路混音（同时到达的不同路按序写同一 PCM）；麦克风**已实现** ✓ 但**默认关闭** ✓（`--mic` 选开；上车先跑探针 **5b** 段定采集节点 ✓，见 `audio.md` §16）。

## 4. 无线路径（`--serve --wireless`，平台侧需已接好）

| 步骤 | 判据 |
|---|---|
| 车机起网 | 日志出现起网动作与结果；`hostapd` 进程由我们自己拉起（**只有我们起的那个 pid 会被终止**） |
| 二维码显示 | 应用 `status.pairingQr` 非空 → 屏上出现二维码；给不出时屏上 `NO QR CODE`、日志里有中文原因 |
| 手机扫码加入 | 手机连上车的网络；`WifiNetwork` 被回报（会话摘要/日志） |
| 连接参数发出 | 会话进入 `PHONE_JOIN` 步；日志出现连接串已发 |
| 手机连车机端口 | 摘要 `sessions`/`units` 开始增长（等同有线路径的判据） |

**常见失败**：① 没给 `--bluetooth` 或给了占位地址 → 二维码给不出（原因字段会写清）；② 手机加入失败 → 频率/信道填错（`WifiChannels::channel_of` 校验过，但**实际起网频率**要确认与配置一致）；③ 手机连不上端口 → 防火墙：`nft list chain ip filter input` 里那条的 `packets` 是否增长。

## 5. 收尾与回滚

| 动作 | 命令/判据 |
|---|---|
| 停服务 | `systemctl stop hicar7-recv hicar7-recv-fw` → 退网、ALSA 关闭（摘要写出） |
| 卸载 | Store 卸载 → unit、`fw.sh`、脚本**全部消失**（对应干跑的"卸载后不在"断言）；**并确认** `nft list chain ip filter input` 里我们的放行规则**不在了**——它靠 `ExecStop=… fw.sh remove` 清理，若还在说明卸载时 unit 没被 stop |
| 移除开发期放行 | `nft delete rule ip filter input handle <N>`（本轮记录见 `docs/m0-findings.md` §9） |
| 身份文件 | 留在车机 `0600`；**不进仓库、不进日志** |

## 6. 明确未做（不要期待）

- 采样级**跨路混音**（通话+导航+媒体各自增益有，混音没有）；
- ~~**麦克风**采集通路~~ → **已实现** ✓（`--mic` 选开、**默认关** ✓；无线路径暂不支持 ✓，见 `audio.md` §16/§16.5）；
- USB 有线（结构可行，未实现）；
- 无线平台侧的"真实取值读取"（本网段 IP、BSSID、真实信道）——需要上车迭代；
- B 帧重排、场编码、加权预测等 H.264 特例（解码器明确拒绝并给原因）。

## 7. 上车对照表（命令 → 期望 → 失败怎么办）

| 步骤 | 命令（车机上 root） | 期望 | 失败怎么办 |
|---|---|---|---|
| 环境/回滚前提 | 按 `mgu-setup` 技能核一遍 | 备份/回滚路径明确 | **先停下** ✓，别在前提不清时动手 |
| 只读全量核对 | `sh /tmp/probe-readonly.sh` | 结尾"阻塞项"为空、退出码 0 | 按打印的中文原因逐条处理 |
| **麦克风采集三项**（§5b） | 同上（5b 段自动跑） | ① 列出 `pcmC0D2c/D3c` ② `snd_pcm_readi` 计数 >0 ③ 占用进程清单 | ②为 0 ⇒ **不要**开 `--mic` ✓（会被条件声明正确拒绝 ✓）；③有厂商进程 ⇒ 换另一个采集节点试 |
| 起网（互斥是预期） | `sh try-connman-tether.sh` 先**干跑**再加 `--apply` | snapshot diff：`tether: off→on`、`carplay: active→inactive` | 护栏拒绝（退出码 3）⇒ 按短码查表 |
| **收网后确认没弄坏** ✅ | `sh probe-readonly.sh snapshot after` + diff | `tether: on→off`、**`carplay: active` 回来了** | 没回来 ⇒ 停手，把 diff 发我 |
| 安装 | Store 安装组件 | 组件在、`nft list chain ip filter input` 出现我们那条放行 | 干跑断言（`install-dryrun`）已在离车通过 ✓；不一致就报我 |
| 有线整体验收 | `--serve`（见 §2） | QR/PIN 出、端口命中、`--summary-json` 里 `decoder` 非 `absent`、帧计数增长 | 按摘要字段定位（`decoder`/`audio` 字段就是为此设计的 ✓）|
| 音频 | `--audio` | 摘要 `audio: active`、`audio_frames_written>0` | `unavailable` ⇒ 看启动那行的明确原因 |
| **麦克风**（若已开 `--mic`） | 手机侧发起录音类操作 | 摘要 `mic: streaming` 且 `mic_frames_read`/`mic_packets` 增长 | `mic: opened` 但计数不涨 ⇒ 采集在跑但手机没连（看 `mic_read_errors`/`mic_recoveries`）；`mic: unavailable` ⇒ 采集没打开（看启动那行原因）；`mic: not-configured` ⇒ 没给 `--mic` |
| 输入 | 触摸/按键（见 §2） | 车机屏有响应 | 回控编码问题 ⇒ 记下是触摸还是按键 |
| 无线 | `--serve --wireless`（见 §4） | 自动重连 ✓（不依赖蓝牙 ✓） | 按 §4 的分步判据 |
| **在车机屏幕上看日志** | **左上角长按 2 秒**开关日志浮层；打开后**上下滑动**翻页 | 浮层出现，且能看到带 `HH:MM:SS` 前缀的行 | 看不到 ⇒ 先看服务在不在跑（`systemctl status hicar7-recv`）；浮层期间**触摸不回传手机**，属预期 ✓ |
| 卸载/回滚 | `systemctl stop hicar7-recv hicar7-recv-fw` → Store 卸载 | unit/fw/脚本**全部消失**、放行规则**不在了** | 规则还在 ⇒ 说明 unit 没被 stop（`ExecStop` 没跑 ✓）|
| 明确不要期待 | —— | 见 §6（6 项）| 这些不是 bug ✓ |

> **日志浮层的数据来源**：控制协议的 `logs` op（接口形状见 [`app-shell.md`](app-shell.md) §3）。
> 只在**内存**里留最近 256 行 —— 车机重启即丢，**当前不落盘**；要看跨重启的历史得等后续方案。
> 浮层打开期间**触摸不回传手机**，所以别在看日志时试回控。
