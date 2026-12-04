# container-build.sh — 在 ubuntu:18.04（glibc 2.27）容器内执行，由 build-docker.ps1 / build-docker.sh 调用
#
# 需要环境变量：SRC（源码文件）、SRC_DIR（含 CMakeLists.txt 的目录）、OUT（输出目录）
# 只在容器内装包（g++ 7.5 / cmake / make / gdb），宿主机的 WSL 与 Windows 都不动。
#
# 本脚本刻意把三条链接方式都跑一遍，并把"会崩的那条"当作证据记录下来：
#   b1 动态链 libstdc++        → 需要车机有 libstdc++.so.6（GLIBCXX_3.4.25）
#   b2 -static-libstdc++ -static-libgcc → 只依赖车机 glibc（推荐给 g++ 路径）
#   b3 -static（glibc 也静态） → 实测 segfault，是反例，不作为交付形态
set -euo pipefail

SRC=${SRC:-/work/src/target_probe.cpp}
SRC_DIR=${SRC_DIR:-/work/src}
OUT=${OUT:-/work/out}
mkdir -p "$OUT"

echo "==== 容器环境（这是目标 ABI 的基准）"
grep -E 'PRETTY_NAME|VERSION_ID' /etc/os-release || true
ldd --version | head -1
uname -m

echo "==== 安装 g++ / cmake / make / binutils / gdb（仅容器内）"
export DEBIAN_FRONTEND=noninteractive
if ! apt-get update -qq 2>/dev/null; then
    echo "(archive.ubuntu.com 不可用，切到 old-releases.ubuntu.com —— bionic 已 EOL)"
    sed -i 's|http://archive.ubuntu.com/ubuntu|http://old-releases.ubuntu.com/ubuntu|g; s|http://security.ubuntu.com/ubuntu|http://old-releases.ubuntu.com/ubuntu|g' /etc/apt/sources.list
    apt-get update -qq
fi
apt-get install -y -qq --no-install-recommends g++ cmake make binutils file gdb ca-certificates >/dev/null
g++ --version | head -1
cmake --version | head -1
make --version | head -1

# GCC < 9 的 std::filesystem（或 experimental/filesystem）在单独的库里
GCC_MAJOR=$(g++ -dumpversion | cut -d. -f1)
FSLIB=""
if [ "$GCC_MAJOR" -lt 9 ]; then FSLIB="-lstdc++fs"; fi
echo "(GCC $GCC_MAJOR → filesystem 链接库: ${FSLIB:-无})"

echo "==== (b1) g++ 默认（动态链 libstdc++/libgcc）"
g++ -std=c++17 -O2 -Wall -Wextra -pthread "$SRC" -o "$OUT/hicar7-probe-gcc75-dynamic" $FSLIB

echo "==== (b2) g++ -static-libstdc++ -static-libgcc（只依赖车机 glibc）"
g++ -std=c++17 -O2 -pthread -static-libstdc++ -static-libgcc "$SRC" -o "$OUT/hicar7-probe-gcc75-nostdcxx" $FSLIB

echo "==== (b3) g++ 完全静态（-static，glibc 也静态）—— 预期会崩，作为反例记录"
if g++ -std=c++17 -O2 -pthread -static "$SRC" -o "$OUT/hicar7-probe-gcc75-static" $FSLIB; then
    echo "(b3 编译成功，下面实测运行)"
else
    echo "(b3 编译失败)"
fi

echo "==== 运行验证 1：本容器编译的动态版本（真 glibc 2.27 上运行）"
"$OUT/hicar7-probe-gcc75-dynamic" /tmp/probe-gcc75 && echo "RUN gcc75-dynamic: OK"

echo "==== 运行验证 2：静态 libstdc++ 版本（推荐给 g++ 路径的形态）"
"$OUT/hicar7-probe-gcc75-nostdcxx" /tmp/probe-nostdcxx && echo "RUN gcc75-nostdcxx: OK"

echo "==== 运行验证 3：Zig 交叉编译的产物在 glibc 2.27 上运行（跨工具链 ABI 验证）"
if [ -f "$OUT/hicar7-probe-zig-glibc227" ]; then
    "$OUT/hicar7-probe-zig-glibc227" /tmp/probe-zig && echo "RUN zig-glibc227: OK"
else
    echo "(未找到 zig 产物，先跑 build-zig.sh)"
fi

echo "==== 运行验证 4：完全静态版本（反例）"
if [ -f "$OUT/hicar7-probe-gcc75-static" ]; then
    if "$OUT/hicar7-probe-gcc75-static" /tmp/probe-static; then
        echo "RUN gcc75-static: OK（与预期不同，说明该组合在你的环境可用）"
    else
        echo "RUN gcc75-static: FAILED (exit $?)，下面是 gdb 回溯"
        gdb -batch -nx -ex run -ex 'bt 12' --args "$OUT/hicar7-probe-gcc75-static" /tmp/probe-static 2>&1 | head -40 || true
    fi
fi

echo "==== CMake 构建路径（真实项目会用 CMake）"
rm -rf /tmp/cmake-build && mkdir -p /tmp/cmake-build && cd /tmp/cmake-build
cmake -DCMAKE_BUILD_TYPE=Release "$SRC_DIR" >/dev/null
cmake --build . -- -j"$(nproc)" >/dev/null
ls -l hicar7-probe-cmake && ./hicar7-probe-cmake /tmp/probe-cmake && echo "CMAKE build+run: OK"
cd "$OUT"

echo "==== 证据（容器内 readelf）"
for f in "$OUT"/hicar7-probe-gcc75-dynamic "$OUT"/hicar7-probe-gcc75-nostdcxx "$OUT"/hicar7-probe-gcc75-static "$OUT"/hicar7-probe-zig-glibc227; do
    [ -f "$f" ] || continue
    echo "---- $f"
    printf 'size_bytes: %s\n' "$(wc -c < "$f")"
    file "$f"
    echo -n "MAX_GLIBC="; readelf --version-info "$f" 2>/dev/null | grep -oE 'GLIBC_[0-9]+(\.[0-9]+)*' | sort -uV | tail -1 || echo "(none)"
    echo -n "MAX_GLIBCXX="; readelf --version-info "$f" 2>/dev/null | grep -oE 'GLIBCXX_[0-9]+(\.[0-9]+)*' | sort -uV | tail -1 || echo "(none)"
    echo -n "MAX_CXXABI="; readelf --version-info "$f" 2>/dev/null | grep -oE 'CXXABI_[0-9]+(\.[0-9]+)*' | sort -uV | tail -1 || echo "(none)"
    echo "NEEDED:"; readelf -d "$f" 2>/dev/null | grep NEEDED || echo "  (none)"
done
echo "==== container build done"
