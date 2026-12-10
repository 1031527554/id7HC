# 车机上手指南（MGU / iDrive 7）：从装包到抓流验证

> 这份是**操作顺序**的汇总；每一步的细节与证据在各自文档里（链接见下）。所有步骤都只通过 **Store 的界面**与只读探测，不需要你手放文件、更不需要 SSH（除了你自己的 root 通道）。

## 0. 前置（你提供的两样东西）

| 需要 | 用途 | 相关文档 |
|---|---|---|
| **M0 只读探测结果** | 决定无线方案（W1a/W3/W4）、音频走哪条、有没有硬解、`/dev/net/tun` 等 | [`m0-probe-guide.md`](m0-probe-guide.md)（14 节只读脚本 + 上车三条命令） |
| **`openhc-identity.json`** | 车机身份与 nearby 密钥材料（**不进仓库**） | 格式见上游 `docs/identity.example.json`；解析器已实现并测过（校验失败会给出明确原因） |

## 1. 装包（走 Store，任何顺序都安全）

1. 在 Store 里 `Add source` → 指向我们的仓库（分支）或发布布局（`catalog.json` + `dist/`）。
2. 组件：`hicar7-recv`（root tool 服务，`requires: mgu-deploy ≥ 0.7.0`）与 `hicar7_app`（OAP 应用，`build: unit`，`requires: hicar7-recv`）。
3. 安装后重启；`hicar7_app` 的 tile 应出现在应用列表（RHMI 界面已生成，6 种语言）。
4. 配对时**车机屏上会显示 6 位连接码**（应用通过渲染器画出来），照着在手机上确认即可。

### 2.1 服务是否在跑（装完先看这一步）

包里的 `hicar7-recv.service` 会随安装**启用**（`oapcontroller.service.wants/`，iDrive 7 的约定），所以正常情况下不用手工起；
⚠️ **但首次安装要等一次重启**：新工具的单元要等 `recmgr` 在开机时读到它的条目才会起（`mgu-deploy.js` 的
`applyRestarts`/`recmgrLoaded`），所以装完那一刻 `systemctl status` 可能还是 `inactive` —— **先重启车机，再按下面的判据查** ✓。

```sh
systemctl status hicar7-recv            # active (running)？
ls -l /etc/systemd/system/oapcontroller.service.wants/   # 应能看到 hicar7-recv.service（iDrive 7 的约定：挂在应用控制器上）
journalctl -u hicar7-recv -n 50 --no-pager
ls -l /run/hicar7-recv/                 # control/events socket（RuntimeDirectory 建的）
```

- 启动次序：`WantedBy=oapcontroller.service` + `After=winston.service local-fs.target`（与同体系的 iDrive 7 工具 `idrive7-renderd.service` 一致；我们不依赖 Wayland，所以没有它的 wayland 等待）。
- 服务地址：**`/var/opt/hicar7-recv/current/hicar7-recv`**（`current` 是 mgu-deploy 维护的稳定链接；**不是**原来的 `…/hicar7-recv/hicar7-recv`）。
- **应用连不上时先看 socket 权限**：`ls -l /run/hicar7-recv/`，两个 socket 应为 **`srw-rw-rw-`（0666）**。
  socket 的权限来自进程 umask（root 下会是 0755），而连 socket 需要**写**权限——应用是另一个 uid，
  0755 会让它**永远连不上**且服务日志毫无异常。收紧到同组可连用 `--socket-mode 660`（在 unit 的
  `ExecStart` 里加），并确保应用在同一组。
- `Restart=always` 是刻意的：一次会话结束后 `--serve` 会退出，我们要的是"随时等下一台手机"；连败 5 次会被 `StartLimitBurst` 停下，原因留在 journal 里。
- 身份文件**打进 tool 包**、装机时由 `component.json` 的 `files[]` 自动落到 `/var/opt/hicar7-recv/current/openhc-identity.json`（`0600`）✓；**仓库里绝不放它** —— 打包时从仓库外**暂存**进组件目录、`finally` 里立刻删掉（`check-repo-layout` 有一条守这个 ✓）。读不到它时服务退出码 **2** 并给出原因（文件在、但内容不合法则是解析报错）。来源见 §2.2。

### 2.2 身份文件从哪来（`openhc-identity.json`）

**它是什么**：车机的 **HiCar 协议侧身份**——车型编号、nearby 三段密钥、认证服务身份与认证信封版本。
**它不是**你车机的身份（没有 VIN、没有 BMW 证书）。你车机在 HiCar 世界里本来没有身份，这个文件是给它"借一个"。

**唯一可靠的来源是官方正式安装包**（上游明确：连接参数不进仓库、构建时打进安装包、软件里没有地方填写）：

```bash
# 1) 下载官方 v0.3.0（11.5 MB）并校验
curl -fL -o OpenHC-0.3.0.apk \
  https://github.com/GGBondLab/OpenHC/releases/download/v0.3.0/OpenHC-0.3.0.apk
sha256sum OpenHC-0.3.0.apk      # 应为 cf61b4a4bc4da941230d7bca043b3e1816b772189f3230e4b6ffbe49be9b4083
# 2) 取出资产（APK 就是 zip；常量见上游 IdentityAssets.kt 的 ASSET_FILE_NAME）
unzip -p OpenHC-0.3.0.apk assets/openhc-identity.json > openhc-identity.json
# 3) 先本地校验形状（只报合规性，不打印任何密钥）
node tools/app/check-identity.js openhc-identity.json
# 4) 放到**仓库之外**留底（例如 ~/.config/hicar7/openhc-identity.json）——
#    打包时 make-dist.ps1 会把它**打进 tool 包**（车主不必手工 scp）：
#      $env:HICAR7_IDENTITY = "$env:USERPROFILE\.config\hicar7\openhc-identity.json"   # 默认就是它
#      powershell -File tools\pack\make-dist.ps1
```

- 备选（官方包拿不到时）：作者在 release 说明里指向的分支 `https://github.com/LinkeZhang/OpenHC/releases`；或去仓库提 Issue 索取。
- **走不通的路**：自己从源码构建 OpenHC（构建仍要外部提供该文件，作者那份不在仓库：`git log --all -- '*openhc-identity*'` 为空）；反编译华为应用/车机固件去凑参数（**红线**，上游 README 同样禁止）。
- **它怎么随包走**（2026-12-04 起，按上游模型"构建时打进安装包" ✓）：`tools/pack/make-dist.ps1` 从仓库外**暂存**一份到组件目录 → 上游打包器把 `openhc-identity.json`（`0600`）打进 tool 包 → `finally` 里**立刻删掉**暂存副本 ✓。⇒ **仓库里永远没有它**（`.gitignore` 挡着，`check-repo-layout.js` 与 `check-component-manifest.js` 各有一条守这个 ✓），而装机后它自动落到 `/var/opt/hicar7-recv/current/openhc-identity.json` ✓。
- **发布面（如实说明）**：**发布出去的 tool 包会含这份身份** ✗✓ —— 它取自**公开的 OpenHC APK**（上面的 `unzip -p`，任何人都能下载同一份），所以这**不构成新增泄露** ✓；但它确实是"随包公开"的东西，如果不想这样，就别把含身份的包传到公开 Release（改为私下交付）✓。日志里仍然**不打**密钥 ✓；装机干跑现在断言"包里**带**它、且落位权限 = `0600`" ✓。
- 唯一需要你车机**真实**信息的地方是蓝牙地址：`--bluetooth <车机蓝牙地址>`（`DeviceId = f(modelId, subModelId, 蓝牙地址)`；换车或换蓝牙适配器等于换一台车，要重新配对）。
4. 卸载/回滚走 Store 自己的功能；组件 `uninstallable: true`。

打包与校验（离车侧已可重复验证）：[`packaging.md`](packaging.md) §6 —— `tools/pack/make-dist.ps1` + `tools/pack/validate-catalog.js`（用**上游自己的** catalog 解析器验；产物 sha256 可重复）。

## 2. 身份文件

放到工具自己的目录**的 `current/` 下**（`mgu-deploy` 只把随包文件放进 `versions/<版本>/`，
根目录下只有 `current` 这一个软链 —— 2026-12-10 更正，依据 `deploy/README.md:437`）：

```sh
/var/opt/hicar7-recv/current/openhc-identity.json
```

**读不到时的行为**：`--serve` 启动失败并给出原因（**退出码 2**）；`--selfcheck` 不受影响。

## 3. 上车第一步：本机自检（不连手机、不碰车辆状态）

```sh
/var/opt/hicar7-recv/current/hicar7-recv --selfcheck     # 25 项公开向量，退出码 0 = 通过
/var/opt/hicar7-recv/current/hicar7-recv --selftest      # 协议核心轻量自检
```

任一 FAIL 都说明这台机器与开发机不同（glibc/字节序/文件系统），**先解决它再谈连手机**。

## 4. 起真会话

```sh
/var/opt/hicar7-recv/current/hicar7-recv --serve \
    --identity /var/opt/hicar7-recv/current/openhc-identity.json \
    --port 41000 \
    --capture /tmp/hicar7-capture.h264
```

- `--port` 是**手机要连的控制端口**（必须 1..65535）；`--control/--events` 默认 `/run/hicar7-recv/{control,events}.sock`（应用侧连这里）。
- 应用侧可以 `{"op":"status"}` 查状态（含 `listeningPort`/`units`/`frames`/`gaps`），`{"op":"stop"}` 收尾；详情见 [`serve.md`](serve.md)。

## 5. 抓流验证（M3 出口判据）

```sh
ffmpeg -v error -i /tmp/hicar7-capture.h264 -f null -    # 无输出 = 码流可解
ffprobe -v error -show_streams /tmp/hicar7-capture.h264  # 看分辨率/帧率是否与协商一致
```

`--capture` 落的是投屏层交出来的访问单元原样字节；服务侧还会报 `units/bytes/keyframes/gaps`（`gaps` 非 0 说明中间丢过片）。

## 6. 出问题时的排查顺序

| 现象 | 先看什么 |
|---|---|
| 服务起不来 | `--serve` 的退出码与 stderr（身份文件、端口、socket 路径都会给明确原因） |
| 应用没有 tile | Store 侧：`uiDescriptions/ID7/*` 是否随包安装（`tools/app/test_rhmi.js` 离线可验） |
| 应用连不上服务 | `/run/hicar7-recv/{control,events}.sock` 是否存在、权限与 `runtimeDirectory` 是否一致 |
| 手机连不上 | `status.listeningPort` 是否为预期端口；控制端口是否被别的进程占用；M0 的蓝牙/电台结论 |
| 有画面但不清楚 | 看协商尺寸与 `ffprobe` 输出；`docs/media-input-path.md` §2.4 的 720p/1080p 判据 |
| 触摸点不准 | M4 判据（命中率 ≥90%、偏差 ≤8 px）；坐标现在按**归一化 0..1** 传，原点/缩放需实测校准 |
| 免码回连失效 | 信任库现在是**落盘**的（`/var/opt/hicar7-recv/trust.bin`，0600）。若启动时报"信任库打不开"，**不要删文件先看原因**（损坏/版本不认识会明确报错）；确实要换手机/清空信任时手动删除该文件再重启 |

## 7. 现在这套东西能到什么程度（诚实边界）

| 能力 | 状态 |
|---|---|
| 协议核心（nearby/auth/dmsdp/hisight） | **离线完成**：16548 checks / 353 cases / 316 向量，0 告警；多处与上游向量**逐字节**一致 |
| 服务正式模式 | **离车侧端到端跑通**（应用真的客户端驱动；`interop-serve` 11 checks） |
| 视频 | 通路骨架 + 访问单元落盘；**真解码器待 M0 硬解结论** |
| 触摸 | 链路已接线；**真机命中率待实测** |
| 无线 | 未做（WiFi 阶段要等 M0 实测） |
| 音频/麦克风 | **都已实现** ✓（音频 `audio.md` §6-15；麦克风 §16、默认关 ✓）；实机出声/采集待上车 ✓ |
| 打包发布 | `mgu-repo.json` / `component.json` / `catalog.json` / RHMI 界面**就绪**；装/更/卸实测待实机 |
| 免码回连 | **持久化就绪**（信任库原子落盘；损坏不静默清空） |

## 8. 安全与合规（不可省）

- 仓库里**没有**真实车型编号、VIN、密钥或日志；身份文件由你提供、只落在车机。
- 不碰 `carplay`/`aapd`/`oapcontroller`；一切车辆侧改动都通过 Store 的安装/更新/卸载。
- 驱动层在不使用期间要卸载（见 [`m0-probe-guide.md`](m0-probe-guide.md) 的安全前提）。
