# 服务自检模式（--smoke-listen）：打通"服务二进制 → 会话契约 → I/O 执行器"

- 日期：2026-11-26
- 对应里程碑：M2 的第一段闭环（**还不是协议实现**）
- 相关：`src/session/session_types.h`（契约）、`src/io/socket_runner.{h,cpp}`（执行器）、[`io-runner.md`](io-runner.md)

## 1. 它证明什么、不证明什么

| 证明了 | 不证明 |
|---|---|
| 服务二进制里能起 `SocketRunner`，协议线程跑起来、事件按序回调 | **不是** HiCar 协议：没有 nearby/auth/dmsdp/hisight 任何一层 |
| 真实环回 socket 上的**监听 → 接受 → 服务端先写 → 回显 → 对端关闭 → 干净收尾**全链路 | 不涉及 USB/Wi-Fi/蓝牙、不涉及手机 |
| 事件文案与顺序（`Diagnostic → ControlListening → PhoneConnected → Diagnostic → Ended`） | 真实 SessionLogic（`ReceiverSession`）替换 `SmokeLogic` 后才算 M2 |

## 2. 怎么跑

```sh
sh tools/build/smoke-service.sh          # 默认 127.0.0.1:41999
PORT=42000 sh tools/build/smoke-service.sh
EXCLUDE="nearby/" sh tools/build/smoke-service.sh   # 排除别人正在改的目录（半成品不该卡住自检）
```

脚本做四件事：按车机目标（`x86_64-linux-gnu.2.27`）构建服务二进制 → 后台起 `--smoke-listen <port>` →
用 Python 客户端连上去收问候语并回显一段字节 → 断言日志里有 `ControlListening`/`PhoneConnected`/`Ended` 与干净收尾。

## 3. 实测输出（2026-11-26）

```
==== 启动自检服务（监听 127.0.0.1:41999）
==== 客户端（真环回）
greeting: hicar7-recv smoke: connected
echo: ping-12345
client ok
==== 服务日志
event: Diagnostic(SESSION: smoke 模式：只做监听与回显，没有协议层)
event: ControlListening(41999)
event: PhoneConnected(127.0.0.1)
event: Diagnostic(SESSION: 收到 10 字节，回显)
event: Ended(手机关闭了控制通道（客户端关闭了连接）)
hicar7-recv: smoke session ended cleanly
==== 断言
SMOKE OK
```

## 4. 实现要点

- `src/service/smoke_logic.{h,cpp}`：一个最小的 `session::SessionLogic` 实现——`start()` 返回 `ListenAction(port 给 0 就由系统分配)`；`on_accepted()` 先写一行问候；`on_data()` 原样回显；`on_closed()` 关闭监听并给 `Ended(PEER_CLOSED)`；`stop()` 给 `Ended(LOCAL_STOP)`。
- 事件**由执行器统一上报**（`SocketRunner` 的 events 回调）；`SmokeLogic` 自己的 reporter 预留给"单独驱动它"的测试，命令行模式下传 `nullptr`。
- `main.cpp` 的 `--smoke-listen <port>` 解析端口（0..65535），`start()` 后循环 `await_termination(200)` 直到被 `SIGTERM`/会话结束，再 `close()` 并检查 `failure_message()`。
- 端口为 0 时实际端口由 `ControlListening(port)` 事件交回——这正是契约里"同步结果先于被接受的连接"的用法。

## 5. 当时写下的"下一步"（**2026-12-10 复核：已完成** ✓）

> 本节是 2026-11-26 的历史记录 ✓：当时写的是"`ReceiverSession` 落地后，把 `main.cpp` 的默认模式（无参数空转）
> 改成跑它"。**现在已经做完**：`--serve` 是长驻入口（有/无线都在 `serve.cpp` 的会话循环里），
> `SmokeLogic` 保留为诊断/上电自检用途。下面这段保留原文，不要当成"还没做的事" ✗。

`ReceiverSession`（真正的 `SessionLogic`）落地后，把 `main.cpp` 的默认模式（现在是无参数空转）改成跑它；
`SmokeLogic` 保留为诊断/上电自检用途（真机上先用它确认"服务起来了、能收 TCP"，再查协议）。

> 顺带说明**无参数时为什么仍是空转**：那是给"空手起进程"兜底的 —— 车机的 tool 单元（分支通道）由 updater 合成
> `Restart=always`，立即退出会变成重启风暴（`mgu-store native/mgu-updater/js/sources.js:716-717`）✓。
> 我们**随包的** unit 走的是 `--serve …`，所以车上跑的永远是服务本体 ✓。
