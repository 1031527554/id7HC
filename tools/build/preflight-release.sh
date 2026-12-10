#!/bin/sh
# 离车"发布就绪"自检：一条命令跑完所有离车验证，最后给一个结论与退出码。
#
# 为什么需要：这些检查分散在 10 多个脚本里，每轮手工拼命令既慢又容易漏、还容易因为引号写错而看错结果 ✗
# （我自己就踩过好几次）。合成一条命令后，"基线有没有退化"就是跑一次、看最后一行 ✓。
#
# 用法（在 WSL 里）：  sh tools/build/preflight-release.sh
# 退出码：0 = 全部就绪；非 0 = 有失败（逐项打印 ok/FAIL，不吞错）。
set -u

HERE=$(cd "$(dirname "$0")/../.." && pwd)
# 身份文件**在仓库之外**（绝不入库）。默认按 $HOME 找；找不到再在 WSL 的 /mnt/c/Users/*/ 下通配找一遍
# （**不写死任何用户名/绝对路径** ✗ —— 公开仓库里那种字符串既泄隐私又是死链）。机器不同就显式给 HICAR7_IDENTITY。
ID=${HICAR7_IDENTITY:-$HOME/.config/hicar7/openhc-identity.json}
if [ ! -f "$ID" ]; then
  for c in /mnt/c/Users/*/.config/hicar7/openhc-identity.json; do
    [ -f "$c" ] && { ID=$c; break; }
  done
fi
if [ ! -f "$ID" ]; then
  echo "  warn 找不到身份文件（$ID）：设 HICAR7_IDENTITY=<路径> 再跑（配对载荷那项会红）" >&2
fi
NODE_BIN=${NODE:-}
if [ -z "$NODE_BIN" ]; then
  for c in "$HOME/.cache/hicar7-node/bin/node" node; do
    if command -v "$c" >/dev/null 2>&1; then NODE_BIN=$c; break; fi
  done
fi

export ZIG_GLOBAL_CACHE_DIR=${ZIG_GLOBAL_CACHE_DIR:-$HOME/.cache/zig-lead-global}
export ZIG_LOCAL_CACHE_DIR=${ZIG_LOCAL_CACHE_DIR:-$HOME/.cache/zig-lead-local}
export ZIG_ROOT=${ZIG_ROOT:-$HOME/.cache/hicar7-zig-lead}

TMP=$(mktemp -d /tmp/hicar7-release-XXXXXX)
fails=0
ok() { printf '  ok   %s\n' "$*"; return 0; }
bad() { printf '  FAIL %s\n' "$*"; fails=$((fails + 1)); return 0; }

# 跑一个 JS 检查并核对"N checks, 0 failures"
js_check() {
  name="$1"; script="$2"
  if "$NODE_BIN" "$HERE/$script" > "$TMP/out.txt" 2>&1; then
    # 两种计数风格都要认：`N checks, 0 failures` 与 `N of N checks ok`（否则名字后面空着 ✗）
    ok "$name（$(grep -oE '([0-9]+ checks, 0 failures|[0-9]+ of [0-9]+ checks ok)' "$TMP/out.txt" | head -1)）"
  else
    bad "$name 未通过：$(tail -2 "$TMP/out.txt" | tr '\n' ' ')"
  fi
}

printf '== 离车发布就绪自检 ==\n'
printf -- '-- 1) C++ 构建 + 单测 + 向量回放\n'
( cd "$HERE/native/hicar7-recv" && timeout 900 sh build-zig.sh ) > "$TMP/cpp.log" 2>&1
diag=$(grep -cE 'error:|warning:' "$TMP/cpp.log")
summary=$(grep -E 'checks,' "$TMP/cpp.log" | tail -1)
if [ "$diag" -eq 0 ] && printf '%s' "$summary" | grep -q '0 failures'; then
  ok "C++：$summary（诊断 0）"
else
  bad "C++：诊断=$diag  $summary"
fi
# 本次实测计数（下面用它们核对 tools/build/baseline.json；"改了用例忘了改基线/文档"不能再静默通过 ✗）
cpp_checks=$(printf '%s' "$summary" | grep -oE '^[0-9]+ checks' | grep -oE '^[0-9]+')
cpp_cases=$(printf '%s' "$summary" | grep -oE '[0-9]+ cases' | grep -oE '^[0-9]+')

printf -- '-- 2) 服务构建（装机用的那个二进制）\n'
( cd "$HERE/native/hicar7-recv" && timeout 1500 sh build-service-zig.sh ) > "$TMP/svc.log" 2>&1
if grep -qE 'error:' "$TMP/svc.log"; then
  bad "服务构建有错误：$(grep -E 'error:' "$TMP/svc.log" | head -1)"
else
  ok "服务构建通过"
fi

printf -- '-- 3) 应用与一致性自检\n'
js_check "应用套件" tools/app/run-tests.js
# 应用套件的**本次实测**计数（js_check 把它写在 $TMP/out.txt 里）—— 基线核对放到 §4（那里两个干跑也跑完了，
# 就能把 C++/应用/装机/链接四个计数一起交给 check-baseline.js ✓）
app_checks=$(grep -E '^[0-9]+ checks, 0 failures' "$TMP/out.txt" | tail -1 | grep -oE '^[0-9]+')
js_check "常驻/会话（--relisten）回归" tools/app/regression-relisten.js
# 应用"查看日志"浮层的端到端判据：真起服务、真走 unix socket，验证 {"op":"logs"} 的回包形状与边界
js_check "日志 op（应用取最近日志）" tools/app/check-logs-op.js
js_check "无线三态一致" tools/app/check-wireless-status.js
js_check "应用清单（与上游对照）" tools/app/check-app-manifest.js
# 中文字模覆盖：界面文案 + **服务日志字面量**（注释不算）的每个字都要有 16×16 字模，
# 否则日志浮层里的中文会被逐字画成 `?` ✗（清单与两套独立抽取必须逐项一致 ⇒ 见该脚本注释）
js_check "中文字模覆盖（UI + 服务日志字面量）" tools/app/check-cjk-coverage.js
js_check "工具清单+产物（与上游对照）" tools/build/check-component-manifest.js
js_check "发布布局（产物与 catalog 并排）" tools/pack/check-repo-layout.js
# mgu-repo.json（分支通道的仓库描述 + 人读 service 块）：**此前没有任何门禁** ✗ ⇒ 2026-12-10 补。
# 守住三件事：条目 version ↔ 各自清单一致、app 的 requires ↔ 我们自己的 tool 条目一致、
# tool 的 service 块 ↔ 随包 unit 逐条一致（含 `After=` 两向集合相等）。
js_check "mgu-repo.json（条目/依赖/unit 三方一致）" tools/pack/check-repo-manifest.js
js_check "起网短码一致" tools/app/check-wifi-codes.js
# 文档与代码一致：防止"XX 还没做/未移植"这类断言在代码做完之后留在文档里 ✗
#（本仓库实测清过 20 处 —— 例如"hisight 还没移植"✗ 而 `src/hisight/` 有 19 个文件 ✓）。
js_check "文档与代码一致（过期断言/基线）" tools/docs/check-doc-consistency.js
# 行尾：索引里所有被跟踪的文本文件必须 LF（2026-12-04 加入 —— 我用 PowerShell 重写文档时把它们变成了 CRLF，
# 而 doc-consistency 用 /\r?\n/ 切分**看不见**这个漂移 ✗）。车机脚本经 `ssh "sh -s"` 喂入，CRLF 会真的出问题 ✗。
js_check "行尾（索引全 LF）" tools/docs/check-line-endings.js
if "$NODE_BIN" "$HERE/tools/app/check-qr-display.js" > "$TMP/qr.txt" 2>&1; then
  ok "二维码位图（$(tail -1 "$TMP/qr.txt")）"
else
  bad "二维码位图未通过"
fi
if "$NODE_BIN" "$HERE/tools/app/check-pairing-status.js" "$ID" > "$TMP/pair.txt" 2>&1; then
  ok "配对载荷（$(tail -1 "$TMP/pair.txt")）"
else
  bad "配对载荷未通过"
fi
if ( cd "$HERE/apps/hicar7_app" && "$NODE_BIN" tools/test_rhmi.js ) > "$TMP/rhmi.txt" 2>&1; then
  ok "RHMI（$(tail -1 "$TMP/rhmi.txt" | grep -oE '[0-9]+ checks pass' | head -1)）"
else
  bad "RHMI 未通过"
fi

printf -- '-- 4) 装机/链接干跑与 catalog\n'
  # 包里的二进制必须与**刚构建的**二进制逐字节一致 ✗。2026-12-02 踩过：build-zig.sh 只出**测试**二进制，
  # 服务二进制要用 native/hicar7-recv/build-service-zig.sh 单独构建；漏了那一步时 make-dist 会**安静地**
  # 把旧二进制打进包（尺寸/sha 与上次完全相同 ⇒ 从目录摘要上看不出来 ✗）。这条检查就是为此。
  if [ -f "$HERE/native/hicar7-recv/build/hicar7-recv" ]; then
    rm -rf "$TMP/pkgcheck"; mkdir -p "$TMP/pkgcheck"
    tar xzf "$HERE"/dist/hicar7-recv@*.tgz -C "$TMP/pkgcheck" 2>/dev/null
    PKGBIN=$(find "$TMP/pkgcheck" -name "hicar7-recv" -type f | head -1)
    if [ -n "${PKGBIN:-}" ] && cmp -s "$PKGBIN" "$HERE/native/hicar7-recv/build/hicar7-recv"; then
      ok "产物二进制 = 构建产物（逐字节）"
    else
      bad "产物二进制与构建产物不一致（先跑 native/hicar7-recv/build-service-zig.sh 再重新打包）"
    fi
  else
    bad "缺少 native/hicar7-recv/build/hicar7-recv（先跑 build-service-zig.sh）"
  fi
if "$NODE_BIN" "$HERE/tools/build/install-dryrun.js" > "$TMP/i.txt" 2>&1; then
  ok "装机干跑：$(tail -1 "$TMP/i.txt")"
else
  bad "装机干跑未通过：$(tail -1 "$TMP/i.txt")"
fi
if "$NODE_BIN" "$HERE/tools/build/app-link-dryrun.js" > "$TMP/l.txt" 2>&1; then
  ok "链接干跑：$(tail -1 "$TMP/l.txt")"
else
  bad "链接干跑未通过：$(tail -1 "$TMP/l.txt")"
fi
# 基线核对（放在这里，因为四个计数现在都拿到了）：docs 里的数字由 doc-consistency 的 R4d 与 baseline.json 比；
# 而 baseline.json 与**本次真跑**比 ⇒ "改了用例/产物忘了同步"三层都过不去 ✓
install_checks=$(grep -oE '^[0-9]+ of [0-9]+ checks ok' "$TMP/i.txt" | head -1 | grep -oE '^[0-9]+')
link_checks=$(grep -oE '^[0-9]+ of [0-9]+ checks ok' "$TMP/l.txt" | head -1 | grep -oE '^[0-9]+')
if [ -n "$cpp_checks" ] && [ -n "$cpp_cases" ] && [ -n "$app_checks" ] && [ -n "$install_checks" ] && [ -n "$link_checks" ]; then
  printf '{"cpp_checks":%s,"cpp_cases":%s,"app_checks":%s,"install_dryrun_checks":%s,"app_link_checks":%s}\n' \
    "$cpp_checks" "$cpp_cases" "$app_checks" "$install_checks" "$link_checks" > "$TMP/actual-baseline.json"
  if "$NODE_BIN" "$HERE/tools/build/check-baseline.js" --actual "$TMP/actual-baseline.json" > "$TMP/base.txt" 2>&1; then
    ok "基线数字（baseline.json ↔ 本次实测）：C++ $cpp_checks/$cpp_cases、应用 $app_checks、装机 $install_checks、链接 $link_checks"
  else
    bad "基线数字与实测不一致：$(grep '^FAIL' "$TMP/base.txt" | head -1)"
  fi
else
  bad "总闸没能解析出全部实测计数（cpp=$cpp_checks/$cpp_cases app=$app_checks 装机=$install_checks 链接=$link_checks）—— 解析规则要跟着输出格式改 ✗"
fi
if "$NODE_BIN" "$HERE/tools/pack/validate-catalog.js" > "$TMP/c.txt" 2>&1; then
  ok "catalog ↔ 产物：$(tail -1 "$TMP/c.txt")"
else
  bad "catalog 与产物不一致：$(tail -1 "$TMP/c.txt")"
fi
# 发布源形态：artifact.url 必须是我们支持的两种之一（就地文件名 / Release 绝对 URL），
# 且 Release 形态要指到 github.com 且文件名与 name 一致（2026-12-04 加入）
js_check "发布源形态（catalog 的 artifact.url）" tools/pack/set-release-urls.js
# 发布暂存：上传给 GitHub Release 的三个资产与 catalog 的 size/sha256 逐个对齐（2026-12-04 加入）
js_check "发布暂存（Release 资产与 catalog 对齐）" tools/pack/stage-release.js

printf -- '-- 5) 上车脚本（语法 + 只读预检）\n'
for s in tools/car/probe-readonly.sh tools/car/probe-audio-path.sh tools/car/preflight-wireless.sh tools/car/try-connman-tether.sh; do
  if sh -n "$HERE/$s" 2>/dev/null; then ok "$(basename "$s") 语法"; else bad "$(basename "$s") 语法"; fi
done
# 静态守"只有真车才会暴露"的两个坑 ✗：车机 **没有 coreutils timeout**（裸用法在车上 not found ⇒ 命令根本不跑，
# 却会照样打印结论 = 假通过）与 **CRLF**（经 ssh "sh -s" 喂入时 sh 会把 \r 当命令的一部分）。2026-12-04 上车实测踩到。
js_check "上车脚本（LF / 车机侧无裸 timeout + 有兜底）" tools/car/check-oncar-scripts.js
if timeout 900 sh "$HERE/tools/car/preflight-wireless.sh" "$ID" AA:BB:CC:DD:EE:FF 123456 lo \
     HiCar-1 12345678 2412 192.168.66.1 > "$TMP/pf.txt" 2>&1; then
  ok "车身预检：$(tail -1 "$TMP/pf.txt")（ok=$(grep -c 'ok ' "$TMP/pf.txt")）"
else
  bad "车身预检未通过：$(tail -1 "$TMP/pf.txt")"
fi

printf -- '-- 6) 产物与发布布局\n'
if [ -f "$HERE/dist/catalog.json" ] && ls "$HERE"/dist/*.tgz >/dev/null 2>&1; then
  ok "dist/ 可当源：catalog + $(ls "$HERE"/dist/*.tgz | wc -l | tr -d ' ') 个产物"
else
  bad "dist/ 不可当源（缺 catalog.json 或产物）：先跑 tools/pack/make-dist.ps1"
fi
upstream_state() {
  dir="$1"; name="$2"
  [ -d "$dir/.git" ] || return 0
  # 注意：**WSL 里对 Windows(NTFS) 检出跑 git 会因 autocrlf 差异把整仓报成"都改了"** ✗
  # （本轮实测：raw 与 fileMode=false 都是 455 处，全是 ` M`；而 Windows 侧 git 是 0 ✓）。
  # 原因是磁盘上是 CRLF、索引里已按 .gitattributes 归一化成 LF ⇒ 必须用 Windows 那套配置复核：
  #   -c core.autocrlf=true（等价于 Windows 侧默认）⇒ 计数才与 Windows 一致 ✓
  n=$(git -C "$dir" -c core.fileMode=false -c core.autocrlf=true status --porcelain 2>/dev/null | wc -l | tr -d ' ')
  if [ "$n" = "0" ]; then
    ok "上游 $name 零改动"
  else
    printf '  warn 上游 %s 报出 %s 处改动 —— 请用 Windows 侧 git 复核（WSL 读 NTFS 检出可能误报 ✗）\n' "$name" "$n"
  fi
}
upstream_state "$HERE/src/mgu-store" mgu-store
upstream_state "$HERE/src/OpenHC" OpenHC

rm -rf "$TMP"
printf '\npreflight-release: %s\n' "$([ "$fails" -eq 0 ] && echo '全部就绪 ✓' || echo "$fails 项未通过")"
exit "$([ "$fails" -eq 0 ] && echo 0 || echo 1)"
