#!/bin/sh
# auth-vector-mutation.sh — 验证 auth 向量确实被逐字节比对（不是"跑了但没比"）。
# 做法：把 oracle-auth.tsv 复制一份、改动其中一条的期望值，只喂这一份给回放器；
# 期望结果：恰好 1 条失败，且失败行指向被改的那条用例。
set -eu
# 路径按**脚本自身位置**推（不许写死某台机器的绝对路径 ✗：公开仓库里那是隐私 + 死链）
HERE=$(cd "$(dirname "$0")" && pwd)
NATIVE=${HICAR7_NATIVE:-$(cd "$HERE/../../native/hicar7-recv" && pwd)}
V="$NATIVE/tests/vectors/oracle-auth.tsv"
BIN="${HICAR7_TESTS_BIN:-$NATIVE/build/hicar7_tests_isolated}"
MUT=/tmp/auth-mut.tsv

[ -x "$BIN" ] || { echo "missing binary: $BIN" >&2; exit 1; }
cp "$V" "$MUT"
python3 - "$MUT" <<'PY'
import sys
p = sys.argv[1]
lines = open(p, encoding='utf-8').read().split('\n')
mutated = 0
out = []
for ln in lines:
    if ln.startswith('aes_gcm_encrypt\t'):
        f = ln.split('\t')
        e = list(f[3])
        e[0] = '0' if e[0] != '0' else '1'
        f[3] = ''.join(e)
        ln = '\t'.join(f)
        mutated += 1
    out.append(ln)
open(p, 'w', encoding='utf-8', newline='\n').write('\n'.join(out))
print('mutated rows:', mutated)
PY

echo "=== auth only, unmutated ==="
"$BIN" "$V" | tail -2

echo "=== auth only, one expected value flipped ==="
set +e
"$BIN" "$MUT" >/tmp/auth-mut.out 2>&1
rc=$?
set -e
echo "exit=$rc"
# 注意：回放器把单元测试写 stdout（重定向后是块缓冲）、把 FAIL 写 stderr（无缓冲），
# 所以 FAIL 文本可能落在某行中间——用 -a 且不锚定行首来找。
echo "--- failure line (vector label) ---"
grep -a 'aes_gcm_encrypt/aes-gcm-encrypt' /tmp/auth-mut.out | head -2
echo "--- any got=/expected= payload ---"
grep -a 'got=' /tmp/auth-mut.out | head -2
echo "--- summary ---"
tail -2 /tmp/auth-mut.out
rm -f "$MUT" /tmp/auth-mut.out
