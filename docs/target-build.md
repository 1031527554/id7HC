# 车机目标构建路径实测（x86-64 Linux · glibc ≤2.27 · ELF ≤16 MiB）

- 日期：2026-11-26
- 委托任务：M1 阶段的"车机目标构建路径"验证（task-8）
- 工作目录：`hicar-id7/tools/target-build/`
- 结论一句话：**两条路径都实测通过**；日常构建推荐**免安装 Zig 交叉编译**（Windows 原生，无需 WSL/Docker），发布前 ABI 复核推荐**Docker ubuntu:18.04 + g++ 7.5**。两者产物的最高 GLIBC 符号版本都是 **2.17**，strip 后 **432 KB / 1.5 MB**，远低于 16 MiB。

## 0. 验收标准（来自上游原文，非本报告推断）

| 要求 | 出处 |
|---|---|
| x86-64 ELF、**≤16 MiB** | `hicar-id7/src/mgu-store/deploy/README.md:510-511`：*"a program that is not a 64-bit x86-64 ELF of at most 16 MiB is refused"*（这是 IterioDev **App Manager 服务包**的检查；mgu-store 的 `tools[]` tool kit 路径在 `deploy/README.md` 里**没有**给出数字，因此 16 MiB 按保守上限对待） |
| 车机 glibc 2.27 | `recon/prior-art.md` 通路 5（并见本轮实测：`ubuntu:18.04` 的 `ldd --version` = `Ubuntu GLIBC 2.27-3ubuntu1.6`） |
| 判定方式 | 不看"是否出现 GLIBC_2.2.5"这类老符号，而是取 **最高** 版本：`readelf --version-info` 里所有 `GLIBC_x.y` 排序取最大，须 ≤ 2.27 |

## 1. 环境事实（本轮实测）

| 项 | 值 |
|---|---|
| Windows | 无 g++/clang/cmake/java（按委托描述）；有 **node v24.14.0**、python 3.12.2、git 2.43.0 |
| Docker | 客户端 29.2.1；**初始 daemon 未运行**（`npipe:////./pipe/dockerDesktopLinuxEngine` 不存在，Docker Desktop 进程不存在）→ `Start-Process "Docker Desktop.exe"` 后 Server 就绪：Docker Desktop **4.64.0**、Engine 29.2.1、linux/amd64 |
| WSL | `Ubuntu-22.04`（Running）；有 python3/git/curl/tar/ar/ld/**readelf、strip、size、file**（binutils 齐全）；**无 gcc/cmake** |
| 资源 | 16 核；Windows 侧 C: 空闲约 29.5 GB |
| 网络 | `https://ziglang.org/download/index.json` HTTP 200（90,290 bytes）；Docker Hub 与 ubuntu 归档可达 |

## 2. 路径 (a)：免安装 Zig 交叉编译 —— 实测通过

工具链：**Zig 0.17.1**（`fetch-zig.sh` 从 index.json 解析并校验 sha256；版本默认锁定 0.17.1）。
目标三元组：`-target x86_64-linux-gnu.2.27`。

### 2.1 在 WSL(Linux) 里构建

```sh
wsl -d Ubuntu-22.04 -- bash -lc 'cd /mnt/c/.../hicar-id7/tools/target-build && sh build-zig.sh'
```

原始输出（节选，完整见 `tools/target-build/out/build-zig.log`）：

```
[fetch-zig] 下载 zig 0.17.1: https://ziglang.org/download/0.17.1/zig-x86_64-linux-0.17.1.tar.xz
[fetch-zig] 校验 sha256
/home/<WSL用户>/.cache/hicar7-zig/zig.tar.xz: OK
[fetch-zig] zig 版本: 0.17.1
==== (a1) 动态链接 glibc 2.27：zig c++ -target x86_64-linux-gnu.2.27
```

产物证据（`verify-elf.sh`）：

```
############ .../out/hicar7-probe-zig-glibc227-strip
size_bytes: 441464
... ELF 64-bit LSB executable, x86-64, ... dynamically linked, interpreter /lib64/ld-linux-x86-64.so.2, for GNU/Linux 2.0.0, stripped
  Class: ELF64   Machine: Advanced Micro Devices X86-64   Type: EXEC
  [Requesting program interpreter: /lib64/ld-linux-x86-64.so.2]
NEEDED: libc.so.6 / ld-linux-x86-64.so.2 / libpthread.so.0 / libdl.so.2
MAX_GLIBC=GLIBC_2.17
VERDICT: OK（<= GLIBC_2.27）
其他 ABI 版本需求：GLIBC_2.3.2 / GLIBC_2.4 / GLIBC_2.7 / GLIBC_2.16 / GLIBC_2.17（无 GLIBCXX / CXXABI）
```

### 2.2 在 Windows 原生构建（不需要 WSL）

```powershell
powershell -ExecutionPolicy Bypass -File tools\target-build\build-zig-windows.ps1
```

原始输出（节选）：

```
== zig 0.17.1 (x86_64-windows): https://ziglang.org/download/0.17.1/zig-x86_64-windows-0.17.1.zip
== sha256 OK: b03f477a1943673e02aca0f570e8030dffd536ce1f45cbc4d3326ec31159562e
== zig: C:\Users\<本机用户目录>\AppData\Local\hicar7-zig\zig-x86_64-windows-0.17.1\zig.exe
hicar7-probe-zigwin-glibc227        7580648
hicar7-probe-zigwin-glibc227-strip   441472
MAX_GLIBC=GLIBC_2.17   VERDICT: OK（<= GLIBC_2.27）
```

结论：**Windows 与 WSL 两个宿主产出的 ELF 只有 8 字节差异**（441,472 vs 441,464），符号版本要求一致。

## 3. 路径 (b)：Docker ubuntu:18.04 + g++ —— 实测通过

```powershell
# 前提：Docker Desktop 已启动（本轮从"未运行"启动成功）
powershell -ExecutionPolicy Bypass -File tools\target-build\build-docker.ps1
```

容器环境（原始输出）：

```
PRETTY_NAME="Ubuntu 18.04.6 LTS"     VERSION_ID="18.04"
ldd (Ubuntu GLIBC 2.27-3ubuntu1.6) 2.27
g++ (Ubuntu 7.5.0-3ubuntu1~18.04) 7.5.0
cmake version 3.10.2
GNU Make 4.1
(GCC 7 → filesystem 链接库: -lstdc++fs)
```

三种链接形态的证据（原始输出，完整见 `out/build-docker.log`）：

| 形态 | 体积 | MAX_GLIBC | MAX_GLIBCXX | NEEDED | 运行 |
|---|---|---|---|---|---|
| b1 `g++` 默认（动态 libstdc++） | 184,064 | 2.14 | **3.4.22** | libstdc++.so.6, libgcc_s.so.1, libpthread.so.0, libc.so.6 | ✅ OK |
| b2 `-static-libstdc++ -static-libgcc` | 1,539,792 | **2.17** | 无 | libpthread.so.0, libc.so.6, ld-linux | ✅ OK |
| b3 `-static`（glibc 也静态） | 3,020,984 | 无（静态） | 无 | 无 | ❌ **SIGSEGV** |

### 3.1 反例：完全静态（glibc 静态）会崩，gdb 回溯如下

```
RUN gcc75-static: FAILED (exit 139)，下面是 gdb 回溯
Thread 1 "hicar7-probe-gc" received signal SIGSEGV, Segmentation fault.
0x0000000000000000 in ?? ()
#0  0x0000000000000000 in ?? ()
#1  0x0000000000466353 in std::thread::join() ()
#2  0x0000000000400c38 in main ()
```

→ **不使用 `-static`（glibc 静态）** 作为交付形态。这也说明"体积最小"不是唯一标准：b3 比 b2 大，还更脆。

### 3.2 本轮踩到并已修掉的两个真实问题

1. **GCC 7 没有 `<filesystem>`**：Ubuntu 18.04 的 g++ 7.5 编译 `#include <filesystem>` 直接失败（`fatal error: filesystem: No such file or directory`）。修法：源码用 `__has_include(<filesystem>)` 回退到 `<experimental/filesystem>`，并在 GCC < 9 时链接 `-lstdc++fs`（`CMakeLists.txt` 里同样加了该分支）。修后容器内运行输出 `"std_filesystem":0`，Zig/clang 侧为 `1`。
2. **容器缺 `make`**：CMake 报 `unable to find a build program corresponding to "Unix Makefiles"` → 安装 `make` 后 CMake 路径通过（产物 184,064 bytes，运行 OK）。

## 4. 运行时验证：在与车机同版本的 glibc 2.27 上真的跑起来

### 4.0 **解释器（动态加载器）路径必须是车机有的那条** —— 2026-12-08 车上实测踩到 ✗→✓

第一次把二进制装上车时，装机程序的 check 报：

```
/var/opt/hicar7-recv/current/check.sh: exec: line 13:
已安装 /var/opt/hicar7-recv/current/hicar7-recv: not found          ← 真因是最后那段 "not found"
```

**`not found` 不是权限问题、也不是文件缺失**，而是 **ELF 解释器不存在**：Linux 内核按 `.interp` 里的
**绝对路径**去找加载器，找不到就直接 ENOENT，shell 于是报 `not found` ✗。Zig 的 `x86_64-linux-gnu` 目标默认
写 **`/lib64/ld-linux-x86-64.so.2`**（Debian/Ubuntu 布局），而**车机是 Yocto 系**，实测只有：

```
$ ls -l /lib/ld-linux-x86-64.so.2            # m0 探测原始输出（2026-11-27）
lrwxrwxrwx 1 root root 10 Aug 18 2023 /lib/ld-linux-x86-64.so.2 -> ld-2.27.so
```

⇒ 约定：**装机产物（`hicar7-recv`）必须用 `-Wl,--dynamic-linker,/lib/ld-linux-x86-64.so.2`**
（`build-service-zig.sh` 默认已是它，可用 `DYNAMIC_LINKER=…` 覆盖 ✓）；离车的测试二进制（`hicar7_tests`）
留在默认（本机可执行 ✓）。**两道机械守卫**：`tools/target-build/verify-elf.sh` 现在会**断言**这件事（不是只打印 ✗）；
`native/hicar7-recv/check.sh` 在跑不起来时会**自证**（打印 rc、以及从 ELF 里抠出的"它要哪个加载器" ✓）。

> 复现与对照：本机（WSL）只有 `/lib64/…`，所以**同一份字节**在本机也报 `not found` —— 这正是可复现的对照 ✓。
> 另外 `[ ! -x … ]`/`if cmd; then …; fi; rc=$?` 这类写法要小心：**条件为假且无 else 时 if 语句返回 0** ✗
> （2026-12-08 我自己的诊断脚本就因此把"跑不起来"误报成 rc=0 ✗），必须在 `else` 分支里取 `$?` ✓。

不只看符号表，而是把产物放进 `ubuntu:18.04`（glibc 2.27）里执行：

| 产物 | 运行输出 |
|---|---|
| g++ 7.5 动态 | `{"compiler":"gcc 7.5.0","cpp":201703,"std_filesystem":0,"hardware_threads":16,"mutex_count":200000,"atomic_count":200000,"report_lines":4,"elapsed_ms":9,"ok":true}` |
| g++ 7.5 静态 libstdc++ | `{"compiler":"gcc 7.5.0",...,"ok":true}` |
| **Zig（WSL 产出）** | `{"compiler":"clang 22.1.8","cpp":201703,"std_filesystem":1,"hardware_threads":16,...,"ok":true}` |
| **Zig（Windows 产出）** | `{"compiler":"clang 22.1.8",...,"ok":true}` |
| CMake 路径 | `{"compiler":"gcc 7.5.0",...,"ok":true}` |
| g++ `-static` | ❌ SIGSEGV（见 3.1） |

探针源码（`src/target_probe.cpp`）不是空 main：它用 `<thread>`/`<mutex>`/`<atomic>` 起 4 个线程各累加 5 万次、用 `<filesystem>` 建/删目录、用 `<fstream>` 写读文件，并校验 `mutex_count == atomic_count == 200000`、文件 4 行，才返回 0。

## 5. 体积矩阵（`sh analyze-size.sh` 原始输出）

```
artifact                                      bytes    human    text+data     非代码~
hicar7-probe-gcc75-dynamic                   184064     180K       142377          41687
hicar7-probe-gcc75-nostdcxx                 1539792     1.5M      1126273         413519
hicar7-probe-gcc75-static                   3020984     2.9M      2087342         933642
hicar7-probe-zig-glibc227                   7572752     7.3M       438536        7134216
hicar7-probe-zig-glibc227-g0                7387928     7.1M       438536        6949392
hicar7-probe-zig-glibc227-strip              441464     432K       438536           2928
hicar7-probe-zig-musl-static                8527112     8.2M       512639        8014473
hicar7-probe-zig-musl-static-strip           514456     504K       512639           1817
hicar7-probe-zigwin-glibc227                7580648     7.3M       438536        7142112
hicar7-probe-zigwin-glibc227-strip           441472     432K       438536           2936
```

要点：
- Zig 默认带 debug info：7.3 MB 里有 **7.13 MB 是非代码**（调试信息+符号表），代码只有 438 KB。**必须 strip**（`-Wl,-s` 或 `strip`）→ 432 KB，缩小 17 倍。
- 16 MiB 预算 = 16,777,216 bytes：**现在的 hicar7-recv 是 1,282,376 字节（1.3 MB，占 7.6%）**——比早期骨架（457 KB）大，是因为 nearby/auth/dmsdp/hisight/编排器/服务全部链进了同一个二进制。余量仍然很大（即便以后链入 OpenSSL 也有数 MB 空间）。

## 6. 逐项对照验收标准

| 标准 | (a) Zig | (b) g++ 7.5（b2 形态） |
|---|---|---|
| x86-64 ELF | ✅ EXEC, x86-64, SYSV | ✅ PIE, x86-64, GNU/Linux |
| glibc ≤2.27 | ✅ 最高 **2.17** | ✅ 最高 **2.17** |
| ≤16 MiB | ✅ 432 KB | ✅ 1.5 MB |
| 在 glibc 2.27 上运行 | ✅（容器内实跑） | ✅（容器内实跑） |
| 额外运行时依赖 | libc / **libm** / libpthread / libdl（车机都有；**libm 见下**） | libc / libpthread / ld（车机都有） |
| 不依赖车机 libstdc++ | ✅（libc++ 静态链入） | ✅（`-static-libstdc++`） |

> ⚠️ **NEEDED 列表要按构建形态看，别沿用旧日志**（2026-12-10 补）：上面 §2.1 那段 `NEEDED: libc / ld-linux /
> libpthread / libdl` 是**当时那次探针构建**的日志；**当前服务产物**（`native/hicar7-recv/build/hicar7-recv`，
> 由 `build-service-zig.sh` 出）实测是：
>
> ```
> NEEDED: libm.so.6 / libc.so.6 / ld-linux-x86-64.so.2 / libpthread.so.0 / libdl.so.2
> MAX_GLIBC=GLIBC_2.25（≤ 车机 2.27 ✓，符号版本用 getrandom）
> ```
>
> `libm.so.6` **随 glibc 2.27 一起在车机上**（该发行版 glibc 的常规组成），属**低风险**；但如实记一笔：
> **车机上目前没有 `libm.so.6` 存在性的只读证据** ✗（M0 探测没有列共享库清单）。⇒ 已把加载器/共享库一项
> 加进 `tools/car/probe-readonly.sh` 的**动态加载器段**（顺带 `ldconfig -p | grep` 关键库名），上车一次核对即可 ✓。
> 复现命令：`sh tools/target-build/verify-elf.sh native/hicar7-recv/build/hicar7-recv`（它会打印 NEEDED 与 MAX_GLIBC ✓）。

## 7. 推荐

| 用途 | 推荐路径 | 理由 |
|---|---|---|
| **日常开发 / CI / 快速迭代** | **(a) Zig 0.17.1 `-target x86_64-linux-gnu.2.27` + `-Wl,-s`**，Windows 原生即可 | 零安装、零管理员、不依赖 Docker 与 WSL；版本锁定后完全可复现；一次构建数秒；产物 432 KB；同一命令在 Linux/WSL/Windows 产出一致 |
| **发布前 ABI 复核 / 需要 libstdc++ ABI 时** | **(b) Docker `ubuntu:18.04` + g++ 7.5 `-static-libstdc++ -static-libgcc`** | 工具链与车机同代（glibc 2.27），能直接跑 CMake 全量构建；可在真 glibc 2.27 上做冒烟测试 |
| **明确不用** | `-static`（glibc 静态）；musl 作为默认（仅在没有 glibc 依赖需求时考虑） | `-static` 实测 SIGSEGV；musl 是 musl 的 libc，**不能用 `dlopen` 加载车机的 glibc 共享库** |

**一句话建议**：默认用 **Zig**，把 **Docker g++ 7.5** 当作"季度/发布前体检"。

## 8. 换一台干净机器如何复现

| 路径 | 前置 | 步骤 |
|---|---|---|
| (a') Windows 原生 Zig | Windows x64、有网络（ziglang.org）、PowerShell 5+、无需管理员 | `powershell -ExecutionPolicy Bypass -File tools\target-build\build-zig-windows.ps1` |
| (a) WSL/Linux Zig | 任一 Linux 或 WSL，装 `curl python3 tar xz sha256sum binutils(file,readelf,strip,size)` | `sh tools/target-build/build-zig.sh` |
| (b) Docker | Docker（本机为 Docker Desktop 4.64）已启动、有网络（Docker Hub + ubuntu 归档） | `powershell -File tools\target-build\build-docker.ps1`（Linux/mac 用 `sh build-docker.sh`） |
| 校验任何产物 | binutils | `sh tools/target-build/verify-elf.sh <elf>`；体积 `sh tools/target-build/analyze-size.sh` |

前置说明：
- 三条路径都**不需要在宿主机装编译器**；Docker 路径只在容器内 `apt-get install g++ cmake make binutils file gdb`。
- **都不需要管理员权限**（Docker Desktop 的安装是既有前提）。Zig 与容器包都落在用户目录 / 容器内。
- 网络：Zig 走 `ziglang.org`；Docker 走 Docker Hub + `archive.ubuntu.com`（bionic 已 EOL，脚本会在失败时自动切 `old-releases.ubuntu.com`）。走代理时两侧都要配代理。
- 复现性锚点：Zig 版本默认锁定 **0.17.1**（`ZIG_VERSION` / `-ZigVersion` 可改，`latest` 表示跟随最新稳定版）；Windows 包的 sha256 已校验 `b03f477a…59562e`。
- 中间产物与原始日志都在 `tools/target-build/out/`（`build-zig.log`、`build-docker.log`、`size-table.txt`），可直接删除后重建。

## 9. 已知限制与未验证项（不要过度解读）

1. **没有在真车（MGU）上运行过**。运行时验证是在 `ubuntu:18.04`（`glibc 2.27-3ubuntu1.6`，与车机同版本）容器里做的；车机内核/系统库差异仍属 `unknown`。
2. **没有验证与车机自带共享库的链接**（`libmfx`、`libssl`、`libNmeCarPlay.so` 等）。Zig 不附带 glibc 2.27 的 `libssl`；若要链接，需要 `-L` 指向车机或自备 sysroot。这属于 M0 探测 + 后续打包环节。
3. **ABI 提醒**：Zig 路径静态链入的是 **libc++**，g++ 路径是 **libstdc++**。两者**不能混用**同一个 C++ 共享库。如果将来要链接车机上由 libstdc++ 编的 C++ 库，必须走 (b) 路径，或把边界限制为 C ABI。
4. **musl 静态（514 KB）虽然最自包含，但用的是 musl libc**，不能 `dlopen` 车机的 glibc `.so`，只适合"完全不依赖车机库"的独立工具。
5. 16 MiB 的来源见 §0：它是 **App Manager 服务包**对 ELF 的检查；mgu-store `tools[]` tool kit 路径在 `deploy/README.md` 中**没有**该数字。本报告按保守上限设计，实测占用 ≤3.1%。
6. `-static` 段错误的根因只用 gdb 定位到 `std::thread::join()` 调用了空地址（`#0 0x0`），**未进一步追到 glibc 静态 TLS/初始化细节**；但"不使用 `-static`"这一结论不受影响。

## 10. 本轮交付物

| 文件 | 作用 |
|---|---|
| `tools/target-build/src/target_probe.cpp` | 真实代码探针（线程/互斥/原子/文件系统/文件读写），跨 GCC 7/8+/clang |
| `tools/target-build/src/CMakeLists.txt` | CMake 路径（含 GCC<9 的 `stdc++fs` 分支） |
| `tools/target-build/fetch-zig.sh` | 免安装获取 Zig（锁定版本、校验 sha256、可复用缓存） |
| `tools/target-build/build-zig.sh` | (a) WSL/Linux 构建 + 自动取证 |
| `tools/target-build/build-zig-windows.ps1` | (a') Windows 原生构建（不需要 WSL） |
| `tools/target-build/build-docker.ps1` / `build-docker.sh` | (b) 宿主侧入口（Windows / Linux） |
| `tools/target-build/container-build.sh` | 容器内构建与运行验证（含静态反例与 gdb 回溯） |
| `tools/target-build/verify-elf.sh` | ELF 取证：最高 GLIBC 版本、NEEDED、解释器、体积 |
| `tools/target-build/analyze-size.sh` | 体积与"代码 vs 调试信息"构成 |
| `tools/target-build/out/` | 实测日志与产物（可删除重建） |
