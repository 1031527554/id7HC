# target-build —— 车机（x86-64 / glibc ≤2.27）目标构建路径

结论与完整证据见 [`../../docs/target-build.md`](../../docs/target-build.md)。
这里只放"怎么用"。

## 快速开始

```powershell
# (a') Windows 原生，不需要 WSL、不需要管理员
powershell -ExecutionPolicy Bypass -File .\build-zig-windows.ps1
```

```sh
# (a) Linux / WSL
sh build-zig.sh

# (b) Docker（需 Docker Desktop 已启动）
sh build-docker.sh            # Linux/macOS
```
```powershell
powershell -ExecutionPolicy Bypass -File .\build-docker.ps1   # Windows
```

## 校验产物（任何来源的 ELF）

```sh
sh verify-elf.sh out/hicar7-probe-zigwin-glibc227-strip   # 最高 GLIBC 版本 / NEEDED / 解释器 / 体积
sh analyze-size.sh                                        # 体积与"代码 vs 调试信息"
```

验收线：**最高 GLIBC 符号版本 ≤ 2.27**、x86-64、≤16 MiB。`verify-elf.sh` 会直接打印 `VERDICT: OK/FAIL`。

## 文件

| 文件 | 说明 |
|---|---|
| `src/target_probe.cpp` | 探针源码：4 线程 × 5 万次累加（mutex+atomic）、`<filesystem>` 建删目录、`<fstream>` 写读、结果自校验 |
| `src/CMakeLists.txt` | CMake 构建（GCC<9 自动链 `stdc++fs`） |
| `fetch-zig.sh` | 免安装获取 Zig（默认锁定 `0.17.1`，校验 sha256，缓存复用） |
| `build-zig.sh` | Zig 交叉编译 4 个变体（动态 glibc 2.27 / 静态 musl / 无调试信息 / strip） |
| `build-zig-windows.ps1` | 同上，Windows 原生（`-Wl,-s`） |
| `build-docker.ps1` / `build-docker.sh` | Docker 入口 |
| `container-build.sh` | 容器内执行：g++ 7.5 三种链接形态 + CMake + 在 glibc 2.27 上实跑 + gdb 反例 |
| `verify-elf.sh` / `analyze-size.sh` | 取证脚本 |
| `out/` | 日志与产物（可删） |

## 三条硬规则（实测得出）

1. **发布物必须 strip**：Zig 默认带 debug info，7.3 MB → 432 KB（代码其实只有 438 KB）。
2. **不用 `-static`（glibc 静态）**：实测 `std::thread::join()` 处 SIGSEGV。用动态 glibc + 静态 libstdc++（g++）或 Zig 的静态 libc++。
3. **GCC 7 没有 `<filesystem>`**：用 `__has_include` 回退 `<experimental/filesystem>`，并链 `-lstdc++fs`。

## 复现性

- Zig 版本默认锁定 `0.17.1`；`ZIG_VERSION=latest`（shell）或 `-ZigVersion latest`（PowerShell）可跟随最新稳定版。
- 三条路径都不需要宿主机装编译器，都不需要管理员权限。
- 需要网络：Zig → `ziglang.org`；Docker → Docker Hub + `archive.ubuntu.com`（EOL 时自动切 `old-releases.ubuntu.com`）。
