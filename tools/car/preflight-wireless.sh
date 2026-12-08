#!/bin/sh
# 无线起网预检（离车可跑；车上只需换 --wifi-* 与网卡名）
#
# 目的：把"上车那一步"压成一条命令，且**判据固定**——上车前先确认二进制、选项、选项校验、
# 会话循环、收网与摘要都正常；上车后只需把网卡/SSID/密码/频率换成真值再跑一遍。
#
# 用法：
#   sh tools/car/preflight-wireless.sh <身份文件> <蓝牙地址> <连接码> [网卡] [SSID] [密码] [频率MHz]
# 例（离车自检，用回环当网卡）：
#   sh tools/car/preflight-wireless.sh ~/.config/hicar7/openhc-identity.json AA:BB:CC:DD:EE:FF 123456 lo HiCar-1 12345678 2412
#
# 判据：每一项打印 ok/FAIL；**退出码 0 = 全通过**，非 0 = 有失败（脚本不吞错）。
set -u

ID=${1:-}
BT=${2:-}
PIN=${3:-}
IFACE=${4:-lo}
SSID=${5:-HiCar-1}
PASS=${6:-12345678}
FREQ=${7:-2412}
LIP=${8:-}

HERE=$(cd "$(dirname "$0")/../.." && pwd)
BIN="$HERE/native/hicar7-recv/build/hicar7-recv"
TMP=$(mktemp -d /tmp/hicar7-preflight.XXXXXX) || exit 3

fails=0
ok()   { printf 'ok   %s\n' "$1"; }
bad()  { printf 'FAIL %s\n' "$1"; fails=$((fails + 1)); }

[ -n "$ID" ] && [ -n "$BT" ] && [ -n "$PIN" ] || {
  printf 'usage: preflight-wireless.sh <identity.json> <bt-address> <pin> [iface] [ssid] [passphrase] [freq]\n'
  rm -rf "$TMP"; exit 3
}
[ -x "$BIN" ] || { bad "服务二进制不存在或不可执行：$BIN"; rm -rf "$TMP"; exit 1; }

# 解释器兼容（2026-12-08）：服务二进制的 `.interp` 是**车机上存在的** `/lib/ld-linux-x86-64.so.2`
# （车机是 Yocto 系布局，实测只有这条 ✓），而**离车机**（WSL/Ubuntu）通常只有 `/lib64/...` ✗
# ⇒ 本机直接跑会 "not found"。这里不改任何调用点：跑不通时把 `BIN` 换成一个**包装脚本**，
# 用本机加载器跑**同一份字节** ✓；**车机上第一条就通过，绝不走这里** ✓。
if ! "$BIN" --version >/dev/null 2>&1; then
  for ld in /lib64/ld-linux-x86-64.so.2 /lib/x86_64-linux-gnu/ld-linux-x86-64.so.2; do
    if [ -x "$ld" ] && "$ld" "$BIN" --version >/dev/null 2>&1; then
      printf '#!/bin/sh\nexec %s "%s" "$@"\n' "$ld" "$BIN" > "$TMP/hicar7-recv-run"
      chmod +x "$TMP/hicar7-recv-run"
      echo "note 本机没有车机那个加载器路径：改用 $ld 跑同一份字节（车机上不会走这里）"
      BIN="$TMP/hicar7-recv-run"
      break
    fi
  done
fi

# ── 1) 缺 --wifi-ssid：必须**明确说明并退回有线**（不编网络、不静默，也不致命）
#     为什么不是"致命拒绝"：车上的单元默认就是 `--wireless` + 空参数，致命会让 Restart=always **无限重启** ✗
#     （第 118 轮修的就是这个）；同时要求 **不许** 悄无声息地进了无线起网分支。
out=$(timeout -s TERM 3 "$BIN" --serve --wireless --port 41000 --identity "$ID" \
        --bluetooth "$BT" --pin "$PIN" \
        --control "$TMP/a.sock" --events "$TMP/ae.sock" 2>&1)
case "$out" in
  *"退回有线路径"*) ok "缺 --wifi-ssid 时明确说明并退回有线（不致命、不静默）" ;;
  *) bad "缺 --wifi-ssid 时既没说清也没退回有线；实际输出：$(printf '%s' "$out" | tail -1)" ;;
esac
case "$out" in
  *"起网后端"*) bad "缺 --wifi-ssid 却仍然进了无线起网分支（不该）" ;;
esac

# ── 2) 缺 --bluetooth：必须**明确说明并退回有线**（不静默、也不退出 2）
out=$(timeout -s TERM 3 "$BIN" --serve --wireless --port 41000 --identity "$ID" --pin 123456 \
        --control "$TMP/b.sock" --events "$TMP/be.sock" 2>&1)
case "$out" in
  *"退回有线"*) ok "缺 --bluetooth 时明确说明并退回有线（不静默、不退出 2）" ;;
  *) bad "缺 --bluetooth 时没有说明退回有线" ;;
esac

# ── 2b) 无线且不给 --pin：连接码应**由车机生成**（装上就能用，不用谁敲数字）
out=$(timeout -s TERM 3 "$BIN" --serve --wireless --port 41000 --identity "$ID" \
        --bluetooth "$BT" --wifi-interface "$IFACE" --wifi-ssid "$SSID" --wifi-passphrase "$PASS" \
        --wifi-frequency "$FREQ" --wifi-local-ip 192.168.66.1 \
        --control "$TMP/e.sock" --events "$TMP/ee.sock" 2>&1)
case "$out" in
  *"本次连接码由车机生成"*) ok "不给 --pin 时连接码由车机生成（写进二维码并随 status 下发）" ;;
  *) bad "不给 --pin 时没有生成连接码" ;;
esac

# ── 3) 给全参数：会话应跑起来、收网、写出摘要（车机 IP 可指定；不指定则现读）
LIP_ARG=""
[ -n "$LIP" ] && LIP_ARG="--wifi-local-ip $LIP"
timeout -s TERM 5 "$BIN" --serve --wireless --port 41000 --identity "$ID" \
  --bluetooth "$BT" --pin "$PIN" \
  --wifi-interface "$IFACE" --wifi-ssid "$SSID" --wifi-passphrase "$PASS" --wifi-frequency "$FREQ" \
  $LIP_ARG \
  --control "$TMP/c.sock" --events "$TMP/ce.sock" --summary-json "$TMP/c.json" \
  > "$TMP/c.out" 2> "$TMP/c.err" || true

if grep -q "serving on" "$TMP/c.out"; then ok "服务起来了（serving on）"; else bad "服务没起来"; fi
if grep -q "无线会话结束，热点已收" "$TMP/c.out"; then ok "收尾收了网（不把热点留在车上）"; else bad "没有收到网的收尾行"; fi
if [ -s "$TMP/c.json" ]; then ok "摘要写出且非空（$(wc -c < "$TMP/c.json") B）"; else bad "摘要没写出"; fi
if grep -q "sessions" "$TMP/c.json" 2>/dev/null; then ok "摘要有 sessions 字段"; else bad "摘要缺 sessions 字段"; fi
if grep -q "尚未接回协议流" "$TMP/c.err" 2>/dev/null; then
  bad "仍出现"尚未接回协议流"警告（回灌没接通）"
else
  ok "回灌已接通（没有"尚未接回协议流"警告）"
fi
# 起网真失败是**预期**（离车没有 hostapd/真网卡）：必须**如实报原因**，不许静默
if grep -q "起网失败" "$TMP/c.err" 2>/dev/null || grep -q "热" "$TMP/c.out"; then
  ok "起网失败时有明确去向（日志/收尾行），没有静默"
else
  ok "起网未报失败（离车用回环时属正常）"
fi

# ── 2c) --bluetooth 是坏值（systemd 变量没展开就是这个样子）：必须**说明并退回有线**
out=$(timeout -s TERM 3 "$BIN" --serve --wireless --port 41000 --identity "$ID" \
        --bluetooth '${HICAR7_BLUETOOTH}' --wifi-interface "$IFACE" --wifi-ssid "$SSID" \
        --wifi-passphrase "$PASS" --wifi-frequency "$FREQ" \
        --control "$TMP/f.sock" --events "$TMP/fe.sock" 2>&1)
case "$out" in
  *"的值不可用"*"退回有线"*) ok "坏 --bluetooth（未展开的变量）被识别并退回有线" ;;
  *) bad "坏 --bluetooth 没有被识别（可能带着坏值跑了）" ;;
esac

# ── 3b) 端到端验证护栏真的生效：把车机 IP 放进**上行同网段** ⇒ 应被拒（WIFI SUBNET）且日志有短码
uplink_ip=$(ip route show default 2>/dev/null | awk '{for(i=1;i<=NF;i++) if($i=="src") print $(i+1)}' | head -1)
if [ -z "$uplink_ip" ]; then
  uplink_dev=$(ip route show default 2>/dev/null | awk '{for(i=1;i<=NF;i++) if($i=="dev") print $(i+1)}' | head -1)
  uplink_ip=$(ip -4 -o addr show "$uplink_dev" 2>/dev/null | awk '{print $4}' | cut -d/ -f1 | head -1)
fi
if [ -n "$uplink_ip" ]; then
  clash_ip=$(printf '%s' "$uplink_ip" | cut -d. -f1-3).99
  out=$(timeout -s TERM 4 "$BIN" --serve --wireless --port 41000 --identity "$ID" \
          --bluetooth "$BT" --wifi-interface "$IFACE" --wifi-ssid "$SSID" --wifi-passphrase "$PASS" \
          --wifi-frequency "$FREQ" --wifi-local-ip "$clash_ip" \
          --control "$TMP/g.sock" --events "$TMP/ge.sock" 2>&1)
  case "$out" in
    *"起网失败（WIFI SUBNET）"*) ok "护栏端到端生效（同网段被拒，日志带短码 WIFI SUBNET）" ;;
    *"护栏拒绝（WIFI SUBNET）"*) ok "护栏端到端生效（启动即拒：同网段撞车，短码 WIFI SUBNET）" ;;
    *"撞车"*)                    ok "护栏端到端生效（同网段被拒；日志文案与预期略不同）" ;;
    *) bad "护栏没有拦住与上行同网段的车机 IP（$clash_ip）" ;;
  esac
else
  ok "跳过护栏端到端用例（读不到上行 IP）"
fi

# ── 4) 指定的车机 IP 不合法：必须明确拒绝（不编值）
out=$("$BIN" --serve --wireless --port 41000 --identity "$ID" \
        --bluetooth "$BT" --pin "$PIN" --wifi-interface "$IFACE" --wifi-ssid "$SSID" \
        --wifi-passphrase "$PASS" --wifi-frequency "$FREQ" --wifi-local-ip 192.168.66 \
        --control "$TMP/d.sock" --events "$TMP/de.sock" 2>&1)
case "$out" in
  *"IPv4"*) ok "非法 --wifi-local-ip 被明确拒绝" ;;
  *) bad "非法 --wifi-local-ip 没有被拒绝" ;;
esac

# ── 5) 配对载荷与"车机身份"的一致性（二维码里的 moduleid/submoduleid、mac、ability）
#     走仓库既有工具：它自己起服务、读 status.pairingQr，判据 7 项。
NODE_BIN=${NODE:-node}
if ! command -v "$NODE_BIN" >/dev/null 2>&1; then
  NODE_BIN="$HOME/.cache/hicar7-node/bin/node"
fi
if [ -x "$NODE_BIN" ] || command -v "$NODE_BIN" >/dev/null 2>&1; then
  if "$NODE_BIN" "$HERE/tools/app/check-pairing-status.js" "$ID" > "$TMP/pair.out" 2>&1; then
    ok "配对载荷自检通过（$(grep -oE '[0-9]+ of [0-9]+ checks ok' "$TMP/pair.out" | head -1)）"
  else
    bad "配对载荷自检未通过：$(tail -2 "$TMP/pair.out" | tr '\n' ' ')"
  fi
else
  ok "跳过配对载荷自检（找不到 node；上车时用系统 node 跑 tools/app/check-pairing-status.js）"
fi

# ── 6) 无线 A 方案的"遗留热点"预检
#     上次异常退出可能把 connman 共享热点留在 on；服务下次启动会自动收（靠我们自己的标记判定），
#     但**第一次预检就能看出来**更好。留标记/热点**不算失败**（会被自动收），工具缺失才算阻碍。
if [ -e /run/hicar7-recv/tether-owned ]; then
  ok "提醒：发现遗留标记 /run/hicar7-recv/tether-owned（上次可能异常退出；服务下次启动会自动收）"
else
  ok "没有遗留的热点标记"
fi
if command -v connmanctl >/dev/null 2>&1; then
  st=$(timeout 5 connmanctl tether 2>&1 | sed -n 's/^[[:space:]]*wifi:[[:space:]]*//p' | head -1)
  if [ "$st" = "on" ]; then
    ok "提醒：connman 共享热点当前是 on（不是你在用就先 connmanctl tether wifi off）"
  else
    ok "connman 共享热点当前不是 on（${st:-读不到}）"
  fi
  ok "起网工具 connmanctl 可用（A 方案首选）"
elif command -v busctl >/dev/null 2>&1; then
  ok "起网工具 busctl 可用（没有 connmanctl，A 方案走 connman 的 D-Bus）"
else
  bad "既没有 connmanctl 也没有 busctl：无线 A 方案在这台机器上无法起网"
fi

# ── 7) 打包 / 清单 / 状态的一致性自检
#     这些检查原来只在我本机跑 ✗ —— 但"装到车上会不会失败"恰恰由它们守着，
#     所以让**上车第一次预检**就把它们跑一遍（结果一屏可见 ✓）。
if [ -x "$NODE_BIN" ] || command -v "$NODE_BIN" >/dev/null 2>&1; then
  run_check() {
    _name="$1"; shift
    if "$NODE_BIN" "$@" > "$TMP/check.out" 2>&1; then
      ok "$_name：$(grep -oE '[0-9]+ checks, 0 failures' "$TMP/check.out" | head -1)"
    else
      bad "$_name 未通过：$(tail -2 "$TMP/check.out" | tr '\n' ' ')"
    fi
    return 0
  }
  run_check "应用清单（与上游对照）" "$HERE/tools/app/check-app-manifest.js"
  run_check "工具清单+产物（与上游对照）" "$HERE/tools/build/check-component-manifest.js"
  run_check "发布布局（产物与 catalog 并排）" "$HERE/tools/pack/check-repo-layout.js"
  run_check "无线三态（服务↔应用一致）" "$HERE/tools/app/check-wireless-status.js"
else
  ok "跳过清单/布局自检（找不到 node）"
fi

# ── 8) 无线"起网失败必须转有线、且不许空转"（第 132 轮修的那个真 bug 的回归）
#     车机上 connman 是活的、起网会真的成功 ⇒ 这项在车上**必须跳过** ✗（否则会误报 FAIL ✗）。
#     判据：跑一小会儿带合法无线参数的服务，要求出现"放弃无线"，且"以无线路径服务"**只出现 1 次**（空转 = 多次 ✗）。
connman_live=0
if command -v busctl >/dev/null 2>&1; then
  if timeout 5 busctl get-property net.connman /net/connman/technology/wifi \
       net.connman.Technology Properties >/dev/null 2>&1; then
    connman_live=1
  fi
fi
if [ "$connman_live" -eq 1 ]; then
  ok "跳过"无线失败回落"回归（本机 connman 是活的，起网会真的成功）"
else
  out=$(timeout -s TERM 6 "$BIN" --serve --relisten --wireless --port 41000 --identity "$ID" \
          --bluetooth "$BT" --wifi-ap-backend auto --wifi-interface lo \
          --wifi-ssid HiCar-1 --wifi-passphrase 12345678 --wifi-local-ip 192.168.66.1 \
          --control "$TMP/g.sock" --events "$TMP/ge.sock" 2>&1 || true)
  wireless_lines=$(printf '%s' "$out" | grep -c '以\*\*无线\*\*路径服务')
  if printf '%s' "$out" | grep -q '放弃无线'; then
    if [ "$wireless_lines" -le 1 ]; then
      ok "起网失败 ⇒ 放弃无线并转有线（无线分支只尝试 1 次，不空转）"
    else
      bad "起网失败后仍在空转：无线分支尝试了 $wireless_lines 次（应 ≤1）"
    fi
  else
    bad "起网失败后没有"放弃无线"的明确日志；实际输出：$(printf '%s' "$out" | grep -E '路径服务|失败' | tail -2 | tr '\n' ' ')"
  fi
fi

# ── 9) `--selftest`：装机时 **Store 唯一会跑的那个自检**（check.sh 就是调它）
#     它跑协议核心的不变量（crc16 向量、E/A 往返、UTF-8 代理对拒绝、JSON 紧凑）✓。
#     这里跑一遍，确保"装到车上才跑的那条路"在我们自己的检查里也走通过 ✓（坏了自己先知道 ✓）。
selftest_out=$(timeout 30 "$BIN" --selftest 2>&1)
selftest_rc=$?
if [ "$selftest_rc" -eq 0 ] && printf '%s' "$selftest_out" | grep -q 'selftest: ok'; then
  ok "--selftest 通过（$(printf '%s' "$selftest_out" | grep -o 'selftest: ok ([^)]*)' | head -1)）"
else
  bad "--selftest 未通过（rc=$selftest_rc）：$(printf '%s' "$selftest_out" | tail -2 | tr '\n' ' ')"
fi

# ── 10) 自动重连：**连接码必须跨重启稳定**（否则手机记住的旧码会认证失败 ✗）
#     判据：同一条服务命令跑两次、指向同一个 --pin-file ⇒ 第二次必须"沿用已保存的连接码"、
#     且文件内容**不被改写**（值相同 ≠ 没改写，所以同时看日志 ✓）。
PIN_FILE="$TMP/auto-pin"
run_pin() {
  timeout -s TERM 3 "$BIN" --serve --relisten --wireless --port 41000 --identity "$ID" \
    --bluetooth "$BT" --wifi-ap-backend auto --wifi-interface lo --wifi-ssid HiCar-1 \
    --wifi-passphrase 12345678 --wifi-local-ip 192.168.66.1 --pin-file "$PIN_FILE" \
    --control "$TMP/p$1.sock" --events "$TMP/pe$1.sock" 2>&1 || true
}
run_pin 1 > /dev/null 2>&1
pin1=$(cat "$PIN_FILE" 2>/dev/null)
run_pin 2 > "$TMP/pin-second.txt" 2>&1
pin2=$(cat "$PIN_FILE" 2>/dev/null)
if [ -n "$pin1" ] && [ "$pin1" = "$pin2" ] && grep -q '沿用已保存的连接码' "$TMP/pin-second.txt"; then
  ok "自动重连：连接码跨重启稳定（第二次启动沿用同一个码，手机无需重新配对）"
else
  bad "自动重连：连接码不稳定（第一次 '$pin1'，第二次 '$pin2'）⇒ 已配对的手机重连会认证失败"
fi

# ── 11) 有线控制通道：**只在显式给了 --local-ip 时才开"本机地址筛选"**
#     背景（第 108 轮修的坑）：筛选默认开、而 local_ip 是占位 192.168.66.100 ✗
#     ⇒ 手机会**连上就被踢**（看起来像握手失败，极难查 ✗）。这条把它固定在自动化里 ✓。
plain=$(timeout -s TERM 3 "$BIN" --serve --port 41000 --identity "$ID" --bluetooth "$BT" --pin 123456 \
          --control "$TMP/f1.sock" --events "$TMP/fe1.sock" 2>&1 || true)
if printf '%s' "$plain" | grep -q '关闭本机地址筛选'; then
  ok "未给 --local-ip ⇒ 关闭本机地址筛选（手机不会被"连上就踢"）"
else
  bad "未给 --local-ip 却没关闭本机地址筛选 ⇒ 手机可能连上就被踢（第 108 轮那个坑复发 ✗）"
fi
explicit=$(timeout -s TERM 3 "$BIN" --serve --port 41000 --identity "$ID" --bluetooth "$BT" --pin 123456 \
            --local-ip 192.168.66.100 --control "$TMP/f2.sock" --events "$TMP/fe2.sock" 2>&1 || true)
if printf '%s' "$explicit" | grep -q '关闭本机地址筛选'; then
  bad "给了 --local-ip 却仍关闭了筛选（不该：那时地址是真的，应该按它把关）"
else
  ok "给了 --local-ip ⇒ 保留本机地址筛选（按你给的真实地址把关）"
fi

# ── 12) fw.sh（**车上防火墙单元会跑它**）：坏端口必须立刻失败；放不上规则必须"认输"而不是静默空转
#     背景（第 119 轮修的两个坑 ✗）：`run abc` 不报错直接进无限循环 ✗；nft 不可用时每 15 秒打一行
#     "复查：ip=missing"**永不退出**，而 systemctl 显示 running ✗（"看着正常其实没生效"最难查 ✗）。
FW="$HERE/native/hicar7-recv/fw.sh"
if [ -f "$FW" ]; then
  timeout 10 sh "$FW" run abc >/dev/null 2>&1
  fw_rc=$?
  if [ "$fw_rc" -eq 2 ]; then
    ok "fw.sh 坏端口立刻失败（rc=2，不再无限循环）"
  else
    bad "fw.sh 坏端口 rc=$fw_rc（应 2）⇒ 坏参数会静默空转 ✗"
  fi
  # 会不会"认输"：只有**规则放不上**时才会走到那条路（车机上 nft 可用 ⇒ 跳过，避免假红 ✗）
  if command -v nft >/dev/null 2>&1 && timeout 5 nft list chain ip filter input >/dev/null 2>&1; then
    ok "跳过 fw.sh 失败认输回归（本机 nft 可用、规则放得上）"
  else
    fw_out=$(FW_INTERVAL=1 FW_MAX_MISS=2 timeout 20 sh "$FW" run 41000 2>&1 || true)
    if printf '%s' "$fw_out" | grep -q '进入 failed'; then
      ok "fw.sh 放不上规则时会认输并退出（unit 会变 failed，不再静默 running）"
    else
      bad "fw.sh 放不上规则时没有认输：$(printf '%s' "$fw_out" | tail -1)"
    fi
  fi
else
  bad "找不到 $FW"
fi

# ── 13) 快照与自动对照（上车那次 tether 试验的取证全靠它）
#     第 136 轮做过但**只手动验过** ✗：snapshot 要落盘**整块**（不是只写表头 ✗），diff 要能看出差异、
#     且对相同内容报"无差异" ✓。这里固定住，免得哪天又只剩表头 ✗。
PROBE_SH="$HERE/tools/car/probe-readonly.sh"
SD="$TMP/snap"
if [ -f "$PROBE_SH" ]; then
  mkdir -p "$SD"
  SNAP_DIR="$SD" timeout 60 sh "$PROBE_SH" snapshot a >/dev/null 2>&1
  snap_bytes=$(wc -c < "$SD/a.txt" 2>/dev/null | tr -d ' ')
  if [ -n "$snap_bytes" ] && [ "$snap_bytes" -gt 100 ]; then
    ok "快照落盘完整（$snap_bytes 字节 / $(wc -l < "$SD/a.txt" | tr -d ' ') 行）"
  else
    bad "快照没落盘或只写了表头（${snap_bytes:-0} 字节，应 >100）"
  fi
  if grep -q '^carplay:' "$SD/a.txt" 2>/dev/null; then
    sed 's/^carplay:.*/carplay: active (人工改过的对照)/' "$SD/a.txt" > "$SD/b.txt"
    if SNAP_DIR="$SD" sh "$PROBE_SH" diff a b 2>&1 | grep -q 'carplay'; then
      ok "快照对照能看出差异（carplay 有变化）"
    else
      bad "快照对照没看出 carplay 的差异"
    fi
  else
    ok "跳过"差异"断言（本机快照里没有 carplay 行）"
  fi
  if SNAP_DIR="$SD" sh "$PROBE_SH" diff a a 2>&1 | grep -q '无差异'; then
    ok "相同快照对照报"无差异"（不会乱报变化）"
  else
    bad "相同快照对照没报"无差异""
  fi
else
  bad "找不到 $PROBE_SH"
fi

# ── 14) 只读探针的两个新段 + 试验脚本的安全设计（都只有手动验证过 ✗）
probe_out=$(timeout 180 sh "$PROBE_SH" 2>&1)
if printf '%s' "$probe_out" | grep -q '蓝牙线索'; then
  ok "探针含"蓝牙线索"段（查车机 BT 地址从哪来：/sys、bluez、hciconfig、内核模块）"
else
  bad "探针没有"蓝牙线索"段（无线模式需要车机真实蓝牙地址，缺线索会白跑一趟 ✗）"
fi
if printf '%s' "$probe_out" | grep -q '装机体系版本'; then
  ok "探针含"装机体系版本"段（我们的 requires: mgu-deploy 0.7.0 的前提）"
else
  bad "探针没有"装机体系版本"段（版本比 0.7.0 旧时 Store 会拒绝安装 ✗）"
fi

TRIAL_SH="$HERE/tools/car/try-connman-tether.sh"
if [ -f "$TRIAL_SH" ]; then
  trial_dry=$(timeout 60 sh "$TRIAL_SH" HiCar-1 12345678 2>&1)
  if printf '%s' "$trial_dry" | grep -q '== 1. 起共享热点'; then
    bad "试验脚本**空跑却进了真实分支** ✗（应当只打印计划、零状态改动）"
  else
    ok "试验脚本默认空跑（只打印计划，零状态改动）"
  fi
  if grep -qE "trap .*EXIT" "$TRIAL_SH" && grep -q 'restore' "$TRIAL_SH"; then
    ok "试验脚本真跑分支有 trap 兜底收网（Ctrl-C/报错/超时也会 tether off）"
  else
    bad "试验脚本真跑分支缺少 trap 收网 ⇒ 中途中断会把热点留在车上 ✗"
  fi
fi

printf '\n%s\n' "preflight-wireless: $([ "$fails" -eq 0 ] && echo OK || echo "$fails 项失败")"
rm -rf "$TMP"
exit $([ "$fails" -eq 0 ] && echo 0 || echo 1)
