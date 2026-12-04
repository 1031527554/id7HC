# 会话 I/O 执行器（SocketRunner 语义）

- 文件：`native/hicar7-recv/src/io/socket_runner.{h,cpp}`
- 对应上游：OpenHC `core/session/SocketRunner.kt`（586 行，Java 阻塞 I/O）
- 契约：[`../native/hicar7-recv/src/session/session_types.h`](../native/hicar7-recv/src/session/session_types.h)（`SessionAction` / `SessionLogic`，**已冻结**）
- 日期：2026-11-26

## 1. 它做什么

把"不做 I/O 的会话逻辑"（`SessionLogic`）给出的动作在真实 socket 上执行，并把结果按契约交回：

```
                 ┌──────────── 协议线程（唯一） ────────────┐
 SessionLogic ◀──┤ start/on_*/on_tick/stop（串行调用）        │
                 │ 执行动作：Listen/Connect/Write/Close/…    │
                 └───────┬───────────────────────┬──────────┘
        线程安全队列      │                       │  同步结果（immediate）
   ┌─────────────┬───────┴────┬─────────────┐   │  在下一批动作后、下一个
   │ 监听线程     │ 连接/读线程 │ UDP 线程     │   │  外部输入之前交回
   │ accept→读    │ connect→读  │ recvfrom→…  │   │
   └─────────────┴────────────┴─────────────┘   │
```

- **一个协议线程**：`SessionLogic` 的 11 个方法、全部写操作、全部事件回调都在它上面串行执行。
- **每个监听/连接/UDP 一个 I/O 线程**：监听线程 accept 到连接后**接着当读线程**；连接线程 connect 成功后接着读。
- **读缓冲**：每条连接固定 `buffers_per_connection`（默认 2）块、每块 `read_buffer_bytes`（默认 64 KiB）
  轮流使用。`on_data` 返回后缓冲立刻还回池子——所以实现方**不得保留** `data` 指针；
  协议线程处理落后时读线程拿不到空缓冲就停下，靠 TCP 流控，内存有上限。
- **一个监听只接受一条连接**，之后监听保持打开，另起线程把再连进来的立刻关掉（前 3 条记日志，
  免得对端以为连上了却没人理）。
- **同步结果顺序**：监听开好（`on_listening`，带系统分配的实际端口）、写失败等先进 `immediate`，
  在当前这批动作执行完之后、下一个队列输入之前交回。因此 `on_listening` 一定先于该监听接受的连接。

## 2. 关闭与收尾（与上游一致）

| 调用 | 行为 |
|---|---|
| `stop()` | 非阻塞，入队一个 Stop；协议线程调 `SessionLogic::stop`，会话按协议收尾 |
| `close()` | 先 `stop()`；`stop_grace_ms` 内没结束 → 置 `abandoned`、**从调用线程直接关掉全部 socket**（卡住的写随之失败）、再等一次；在协议线程上调用时只请求结束 |
| 协议线程退出前 | 把还没关的资源**按创建的反序**关掉，再等所有 I/O 线程退出（限 `stop_grace_ms`），最后置 `terminated` |
| `await_termination(ms)` | 等 `terminated` |
| `failure_message()` | 协议线程**意外异常**的说明（会话自身的错误走 `ENDED` 事件，不算），正常为空 |
| `submit(task)` | 在协议线程上执行 task 并处理它返回的动作（界面输入、定时补发等） |

`Close(id)` 之后：该 id 的读线程因 `closed` 置位而不再上报数据/错误/EOF；后续 `Write`/`SendDatagram`
在该资源上直接丢弃（查不到资源即 no-op）。

## 3. 与上游的差异（如实记录）

| # | 差异 | 原因 / 影响 |
|---|---|---|
| 1 | **未 connect 的 UDP socket 且还没收到过对端数据报时**，`SendDatagram` 交一条 `on_io_error`（"socket 未 connect 且还没收到过对端数据报"） | 上游 `DatagramSocket.send(没有地址的包)` 会抛异常。我们**同时记录最近一次 `recvfrom` 的来源**并回发到它（`BindUdp` 的音频/麦克风通路需要这个能力）。这是行为增强，不是静默吞错 |
| 2 | 监听关闭时先 `shutdown(SHUT_RDWR)` 再 `close`，并且两个 accept 循环**先 `poll`（200 ms 一轮）再 accept** | Linux 上对监听 socket 只 `close` **不保证**唤醒阻塞在 `accept` 里的线程（Java 的 `ServerSocket.close()` 会）。不这么做，收尾要等满 `stop_grace_ms` 才放弃 |
| 3 | `join_threads` 用"线程体结束时置位的 done 标志 + 真正的 `join()`"，不是 `Thread.join(timeout)` | C++ 没有可移植的限时 join。**踩过的坑**：只检查 `joinable()` 是不够的——已结束但未 join 的线程仍然 joinable，于是每个线程都被误判成"没能退出"并被 detach |
| 4 | `write` 用阻塞 `send()` + `MSG_NOSIGNAL` | 避免对端已关时 SIGPIPE 打死整个进程；上游 `OutputStream.write` 本来就把 SIGPIPE 转成 IOException |
| 5 | 线程名用 `pthread_setname_np`（仅 Linux） | 日志里能看出是哪个通道；非 Linux 平台忽略（目标平台是 Linux） |
| 6 | 只支持 IPv4（`AF_INET`） | 与协议一致（车机与手机都在 IPv4 网段） |
| 7 | `failure_message()` 返回字符串，不是异常对象 | C++ 侧 `std::exception_ptr`→字符串在协议线程捕获时转换，跨线程更安全 |

## 4. 离线验证（可重跑）

```sh
EXCLUDE="" TEST_EXCLUDE="" sh tools/build/isolated.sh
```

用**真实环回**（127.0.0.1）驱动一个脚本化的 `SessionLogic`（**不依赖协议层**，便于隔离测 I/O ✓）。16 个用例：

| 用例 | 验证的语义 |
|---|---|
| `io_listen_accept_echo_and_closed` | 监听 → 接受 → 双向读写；对端 EOF → `on_closed`；交回的远端 IP 是 127.0.0.1 |
| `io_close_action_stops_data_and_errors` | `Close` 之后该 id 不再有 data/closed/io_error |
| `io_require_local_host_rejects_then_accepts` | 本端地址不匹配的连接被关掉、监听继续等且**永远不 Accepted**；匹配时正常接受 |
| `io_outgoing_connect_reads_writes_and_eof` | 主动连接成功 → `on_connected` → 写；收到数据；对端关闭 → `on_closed` |
| `io_connect_failure_reports_io_error` | 连不上 → `on_io_error`（不崩溃、不静默） |
| `io_bind_udp_receives_and_replies_to_source` | `BindUdp` 固定端口、收任意来源、**回发到来源** |
| `io_open_udp_connected_and_submit` | `OpenUdp` connect 后双向；`submit()` 确实在协议线程上跑 |
| `io_tick_is_delivered_and_ends` | `next_tick_at_millis` → `on_tick` 按时到达；会话结束 → 终止 |
| `io_stop_finishes_session` | `stop()` → `stop` 回调 → `ENDED` → `terminated` |
| `io_close_force_after_grace` | 会话不理会 stop 时，`close()` 在 grace 后强关并返回 |
| `io_backpressure_stops_reading_with_one_buffer` | 1 块缓冲 + 处理慢 → 读线程停下、**对端的 send 被流控卡住**；放开后数据全部送达 |

实测（2026-11-26）：

| 项 | 结果 |
|---|---|
| 全部单元测试 | **5651 checks，0 failures，135 cases**（其中 io 16 个用例） |
| 向量回放 | **316 cases，0 failures**（未受影响） |
| 编译告警 | **0**（`-Wall -Wextra -Wpedantic`） |
| 服务二进制 | 228 KB，`--selftest` ok |
| 目标兼容 | **MAX_GLIBC=GLIBC_2.16 ≤ 2.27** |

## 5. 开发中抓到的真问题（记录备查）

1. **`joinable()` ≠ "线程已结束"**：第一版 join_threads 只轮询 `joinable()` 就 detach，导致**每个** I/O 线程都被报成"没能按时退出"，`close()` 要等满两段 grace。
2. **Linux 上 close 不唤醒阻塞的 accept**：于是 extras 线程残留到超时（现在改为 poll+accept，且 close 时 shutdown）。
3. **背压测试的前提错了**：内核发送缓冲会自动调到数 MB，2 MiB 根本填不满，`send` 不会阻塞。改成把客户端 `SO_SNDBUF` 压到 16 KiB、灌 4 MiB 才稳定复现背压。
4. **`pthread_tryjoin_np` 行不通**：它回收线程后 `std::thread::detach()` 会因 ESRCH 抛 `system_error`（libc++ 直接 terminate）。改用 done 标志方案。

## 6. 没能验证的部分（明确边界）

- **没有真机/真手机流量**：`core/session` 的会话状态机（`NearbySession`/`HiSightReceiver` 等）**已移植** ✓，但本执行器的**用例仍在环回上**（真机流量需上车 ✓ —— 见 `on-car-runbook.md`）。
- **IPv6、多宿主主机的 `require_local_host`**：只测了单地址（127.0.0.1）；多网卡的"本端地址"选择依赖内核路由，未覆盖。
- **车机内核/glibc 2.27 实跑**：二进制按 `x86_64-linux-gnu.2.27` 交叉编译并检查了符号版本，但**执行**是在测试机的 glibc 上；真机行为待 M0/M2。
- **异常路径的覆盖率**：`EMFILE`（fd 耗尽）、`ENOBUFS`、对端 RST 与半关闭（`shutdown(SHUT_WR)`）、UDP 大包截断等没有专门用例。
- **性能**：没有做吞吐/CPU/延迟断言；`read_buffer_bytes` 与 `buffers_per_connection` 的取值需要 M3 实测视频通路后再定。
