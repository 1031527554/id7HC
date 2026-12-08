#!/bin/sh
# hicar7-recv 的自检入口（装机程序用的那一支）。
#
# 为什么需要这个包装脚本：mgu-deploy 执行 check 的方式是
#     spawnSync(CFG.sh, [path.join(current, check[0]), ...check.slice(1)])
# 也就是**用 sh 跑 check[0]**（`.js` 结尾才改用 node）。如果直接写可执行文件本身，
# sh 会去解析 ELF 头并报 `Syntax error: "(" unexpected`，安装随即失败并回滚
# ——这一点是装机干跑（tools/build/install-dryrun.js）实测出来的。
#
# 2026-12-08 车上实测后的**第二版**：那次报的是
#     .../check.sh: exec: line 13: 已安装 /var/opt/hicar7-recv/current/hicar7-recv: not found
# ——`not found` 有两种完全不同的原因，而旧版只 `exec`、**什么也不说** ✗：
#     (a) 文件不在 / 没有执行位；
#     (b) 文件在、也有执行位，但 **ELF 解释器（动态加载器）不在**（内核直接 ENOENT，shell 就报 not found）。
# 所以这一版：不用 `exec`、先自己诊断，并把"它到底想要哪个加载器"从 ELF 里抠出来打给装机程序看 ✓。
# 另外：**可执行行只用 ASCII**（中文只出现在注释里）—— 车机是 busybox sh，少给它出谜题的机会。
set -e

BIN=/var/opt/hicar7-recv/current/hicar7-recv
if [ ! -x "$BIN" ]; then
  # current/ 是安装器的稳定入口；万一 $0 不在 current/ 下，退回脚本同目录
  #（装到车上时二进制就在 check.sh 旁边 ✓；在仓库里则位于 build/ ✓ —— 后者只为离车侧自测方便）
  HERE=$(dirname "$0")
  BIN="$HERE/hicar7-recv"
  [ -x "$BIN" ] || BIN="$HERE/build/hicar7-recv"
fi

if [ ! -e "$BIN" ]; then
  echo "check: FAIL binary missing: $BIN" >&2
  ls -l "$BIN" >&2 2>/dev/null || true
  exit 1
fi
if [ ! -x "$BIN" ]; then
  echo "check: FAIL binary not executable: $BIN" >&2
  ls -l "$BIN" >&2 2>/dev/null || true
  exit 1
fi

# 注意 `rc` 的取法：**不能**写成
#     if "$BIN" --selftest; then exit 0; fi
#     rc=$?                      # ✗ 这里是 0！POSIX：条件为假且无 else 时，if 语句本身返回 0
# 2026-12-08 实测踩到：那样写会把"跑不起来"误报成 rc=0 ✗。必须在 else 分支里取 ✓。
if "$BIN" --selftest; then
  exit 0
else
  rc=$?
fi
if [ "$rc" = 127 ]; then
  # 本机（WSL/Ubuntu）没有车机那个 /lib 加载器路径，但**同一份字节**可以用本机加载器跑 ✓
  for loader in /lib64/ld-linux-x86-64.so.2 /lib/x86_64-linux-gnu/ld-linux-x86-64.so.2; do
    if [ -x "$loader" ] && "$loader" "$BIN" --selftest; then
      exit 0
    fi
  done
fi
echo "check: FAIL '$BIN --selftest' rc=$rc" >&2
if [ "$rc" = 127 ]; then
  echo "check: rc=127 = the shell could not run it -> almost always the ELF interpreter is missing." >&2
  echo "check: this binary asks for:" >&2
  # 从文件里抠出 .interp 的字符串（不依赖 readelf/file：车机没有它们）
  head -c 4096 "$BIN" 2>/dev/null | tr -d '\000' | grep -o '/lib[A-Za-z0-9._/-]*ld[A-Za-z0-9._-]*' | head -1 >&2 || true
  echo "check: on this unit the loader is /lib/ld-linux-x86-64.so.2 (glibc 2.27)." >&2
  echo "check: rebuild with DYNAMIC_LINKER=/lib/ld-linux-x86-64.so.2 (native/hicar7-recv/build-service-zig.sh)." >&2
fi
ls -l "$BIN" >&2 2>/dev/null || true
exit "$rc"
