# 服务正式模式（`--serve`）：离车侧能跑到哪一步

- 日期：2026-11-26
- 相关：`src/service/serve.{h,cpp}`、[`serve_bridge.h`](../native/hicar7-recv/src/service/serve_bridge.h)（事件映射 + 跨线程队列）、[`app_link.h`](../native/hicar7-recv/src/service/app_link.h)（应用 socket）、[`app-shell.md`](app-shell.md) §3（app↔service 契约）

## 1. 一条命令跑起来

```sh
# 车上：身份文件随包安装进 current/ 下（不进仓库；根目录只有 current 这个软链）
/var/opt/hicar7-recv/current/hicar7-recv --serve --identity /var/opt/hicar7-recv/current/openhc-identity.json \
    --port 41000 --capture /tmp/hicar7-capture.h264
```
选项：`--identity`、`--trust`（信任库，默认 `/var/opt/hicar7-recv/trust.bin`）、`--control`/`--events`（默认 `/run/hicar7-recv/{control,events}.sock`，与 `mgu-repo.json` 的 `runtimeDirectory=hicar7-recv` 对应）、`--capture`（访问单元落盘）、**`--frames`（帧文件，默认 `/dev/shm/mgu-video-hicar7`；只有注入解码器后才会真的写）**、`--ip`、`--port`（**手机要连的车机控制端口，必须 1..65535**）、`--bluetooth`、`--pin`、`--video <w> <h> <fps>`、**`--relisten`（车机常驻：一次会话结束后不重启进程，直接回到监听等下一台手机；systemd unit 用它）**、`--socket-mode <八进制>`（unix socket 权限，默认 666）、`--summary-json <path>`（结束时写计数器 JSON）。

启动失败会给出明确原因（例如身份文件**读不到 = 退出码 2**、控制端口非法/身份内容不合法 = 异常退出）——不会只留一行日志。

## 2. 它把什么接了起来

```
身份文件 → ReceiverConfig → ProductionLayers（nearby / auth / dmsdp / hisight 真实现）
        → ReceiverSession（编排器，跑在协议线程上）
        → io::SocketRunner（I/O 执行器）
应用侧： AppLink（control/events socket） + serve_bridge（事件→报文 + 跨线程队列）
随机：   auth::SystemRandom（getrandom→urandom）
视频：   RecordingSink（计数 + 可选落盘到 --capture）
```

主线程只做两件事：轮询应用 socket、把事件队列里的报文发出去；会话逻辑全在协议线程。

## 3. 离车侧实测（可重跑）

```powershell
powershell -ExecutionPolicy Bypass -File tools\build\smoke-serve.ps1
```

用**应用侧真的 `protocol.js` 客户端**连（WSL 无 node、unix socket 跨不过 WSL/Windows 边界，故用 `tcp:` 端点）：

```
  ok   编排器开了控制监听（事件或 status.listeningPort；事件=43301, status=43301）
  ok   status 报文带回监听端口（后连上来的应用也能查到）
  ok   {"op":"status"} 得到状态报文
  ok   status 报文说会话还没结束
  ok   status 带 units/frames 计数（units=0, frames=0）
  ok   {"op":"stop"} 之后会话按协议收尾（收到 ev=ended）
  ok   ended 带原因（本机停止）
  ok   应用侧没有解出坏 JSON
  ok   事件里没有长十六进制串（不像密钥外泄）
9 checks, 0 failures
interop-serve: OK
```

服务侧摘要：`ops=2 malformed=0 unknown=0 input=0 events_sent=3 dropped=0 units=0 bytes=0`。

## 4. 信任库（免码回连的持久化）

- 默认路径 `/var/opt/hicar7-recv/trust.bin`（`--trust <path>` 可改）；**文件里有本机身份私钥种子，权限 0600**。
- **文件不存在 = 首次运行**（空库，正常）。
- **损坏 / 版本不认识 = 启动失败**（退出码 3 + 明确原因）：**绝不静默清空**——静默清空会悄悄让用户重新配对，是最难排查的那类体验故障。
- 变更走**原子替换**：同目录临时文件 → `fsync` → `rename`；写盘失败时旧文件一字未动、内存改动也回滚。
- 想重新配对（换手机/清空信任）：**手动删掉 `trust.bin`**，然后重启服务。

实测（`tools/build/smoke-serve.ps1`）：
```
==== 损坏信任库：应启动失败且不动文件
  退出码非 0: True；有明确原因: True；文件未被清空: True
==== smoke-serve: OK（含损坏信任库语义）
```

## 5. 两条契约补充（都因实测而定）

1. **瞬时事件可能被后连上来的应用错过**（例如 `listening`）：实现上应用 socket 只接受一条连接，先连上又断开的那条会把已排队的事件收走。因此 **`{"op":"status"}` 是权威**：它的回包里带 `listeningPort`（监听端口）、`ended`、`units`/`frames`/`gaps`、`ops` 计数——应用重连后自己查一次就能对齐。这与 app-shell §3 的原则一致（"状态由服务侧的重连/查询补齐"）。
2. **`{"op":"input"}` 目前只回一条 `log`**，如实说明"回控通路待接线"——不静默吞掉界面输入，也不假装成功。

## 6. 回归基线（`tools/build/regression-serve.ps1`）

服务的行为（事件序列 + 各类计数）是它对外契约的一部分，悄悄变了在车机上很难发现。所以把
"同样的 8 条 op 会发生什么"固化成 `tools/build/serve-baseline.json`：

```powershell
powershell -ExecutionPolicy Bypass -File tools\build\regression-serve.ps1
```

做法：起服务（临时身份/信任库、tcp 端点、`--summary-json <临时文件>`）→ **等日志出现 `serving on`**
（不用 socket 探活——探活会顶掉应用的连接、把 `listening` 事件吃掉，序列就不确定了）→ 跑固定脚本
`tools/app/scenario-serve.js`（status、3 条合法输入、1 条必被丢弃的 cancel、2 条帧回执、stop）→
把事件序列与摘要 JSON 逐字段与基线比对，不一致就打印差异并非 0 退出。

实测：
```
  客户端端点: [tcp:127.0.0.1:43581] [tcp:127.0.0.1:43582]
  场景输出: {"events":["listening","status","log","ended"],"malformed":0,"sent":8}
  事件序列: [listening,status,log,ended]
  计数器: ops=8 input_fwd=3 input_drop=1 frame_ops=2 events_sent=4 decoder=absent
==== regression-serve: OK（与 tools/build/serve-baseline.json 完全一致）
```

> ⚠️ **端点写法**：服务**绑定** `tcp:0.0.0.0:<port>`，但客户端**必须连 `127.0.0.1`**——把 `0.0.0.0` 当
> **目的**地址实测会被拒。更根本的一条：**客户端要和服务的联调在同一侧**。本机 Windows↔WSL 的
> localhost 转发不可靠（同一脚本早先能过、后来全拒，`wsl --shutdown` 也不恢复，而 WSL 内部自连一直正常），
> 所以四个联调脚本现在都用 `wsl ... node <客户端脚本>` 在 WSL 内发起客户端，PowerShell 只做编排。

### 6.0b 长跑两种模式（`tools/build/soak-serve.ps1`）

```powershell
powershell -ExecutionPolicy Bypass -File tools\build\soak-serve.ps1 -Seconds 20            # 只轮询状态
powershell -ExecutionPolicy Bypass -File tools\build\soak-serve.ps1 -Seconds 20 -Waiting   # 应用连着、手机始终不来
```

两者都断言：100% 回包、0 坏 JSON、RSS 增长 < 8 MiB。`-Waiting` 额外要求：**绝不出现 `ended`**、每次 `status` 都是 `peer=false, phase="waiting"`（服务带 `--relisten` 常驻，会话一直不结束）。

实测：status 模式 `sent=59 replies=59`、**RSS +0**；waiting 模式 `sent=98 replies=98 ended=0 bad_phase=0 inputs=19`、**RSS +128 kB**。

> ⚠️ 判据是**退出码**，不是日志里那句 `soak-serve: OK`。这个脚本曾经因为把数组喂给 `-notmatch` 而**每次都在抛异常**，却看起来像通过——已修，并且现在按退出码复验。

### 6.1 真实传输（unix socket）的同一套基线：`tools/app/regression-unix.js`

联调走 `tcp:`，**车机上走的是 `/run/hicar7-recv/{control,events}.sock`**——两者在权限、路径、残留
socket、umask 上都不一样，所以这条必须单独跑（而且它**在车机上也能直接跑**，不依赖 PowerShell）：

```sh
node tools/app/regression-unix.js            # 车机上：node tools/app/regression-unix.js /var/opt/hicar7-recv/current/hicar7-recv
```

实测 8/8：socket 出现、**权限 = 0666**、事件序列 `[listening,status,log,ended]`、计数器与
`serve-baseline.json` 逐字段一致、服务 `stop` 后自行退出（码 0）。

> **socket 权限为什么必须显式设置**：socket 文件的初始权限来自进程 umask。以 root 起的服务
> （systemd 默认 umask 022）会得到 **0755**，而"连一个 unix socket"需要对 socket 文件有**写**权限
> —— 于是应用（OAP app，**另一个 uid**，约 13000–13010）**永远连不上**，而服务侧日志一切正常。
> 现在默认 `chmod 0666`（上游 `main.c` 的 `gid >= 0 ? 0660 : 0666` 同理），并可用
> **`--socket-mode <八进制>`** 在知道应用组之后收紧为 `0660`（unit 里加一行即可）。

## 7. 仍未做

| 缺 | 说明 |
|---|---|
| **`peer` 与 `phase`（判"在等手机"还是"手机已连上"）** | `ended` 不足以说明状态，所以 `status` 还给：`peer`（当前是否有**活着的对端连接**——**监听端点不算**）与 `phase`（`waiting` / `connected` / `authenticated` / `projecting` / `ended`）。服务在监听但没手机时是 `peer=false, phase="waiting"` |
| **`ended` 的含义（`--relisten` 下易误读）** | 它只表示"**当前这一轮会话**是否已结束"。`--relisten` 下上一轮一结束就立刻起了新一轮，所以**等手机时 `ended` 也是 false**（而不是 true）。想区分"在等手机"与"手机已连接"需要另加字段（已知待办） |
| **`sessions` 与 `sessions_completed`** | 摘要里的两个会话计数：前者是**启动过的轮数**（含当前正等着下一台手机的那一轮），后者是**真正跑完的会话数**。`sessions == sessions_completed + 1` 表示服务现在正坐在监听轮里等手机。只报一个数会让"服务过几次"和"现在在干什么"混在一起 |
| **真解码器** | 通路已全部就位（汇点/限流/帧文件/逐帧通知/应用回执/码流落盘），摘要如实打 `decoder=absent`；实现并注入一个 `media::VideoDecoder` 即可（等 M0 硬解结论，探测脚本 §5b） |
| 回控（M4）真机标定 | 链路已接线（应用 op → 会话 → hisight → UIBC）；命中率/坐标原点待实机 |
| 无线 | 编排器与 M0 无关的半边在移植中（`WirelessReceiverSession` 等）；平台 I/O 等 M0（探测脚本 §9b） |
| 音频/麦克风 | **都已移植** ✓：音频（会话 + 拆包 + ALSA 播放 + 焦点，见 `audio.md` §6-15）；麦克风（采集 + 上行打包 + 会话 + 条件声明，见 `audio.md` §16 ✓）。文件分享**确实未做** ✗ |
