#!/bin/sh
# hicar7-recv 的自检入口（装机程序用的那一支）。
#
# 为什么需要这个包装脚本：mgu-deploy 执行 check 的方式是
#     spawnSync(CFG.sh, [path.join(current, check[0]), ...check.slice(1)])
# 也就是**用 sh 跑 check[0]**（`.js` 结尾才改用 node）。如果直接写可执行文件本身，
# sh 会去解析 ELF 头并报 `Syntax error: "(" unexpected`，安装随即失败并回滚
# ——这一点是装机干跑（tools/build/install-dryrun.js）实测出来的。
#
# 这个脚本活在 current/ 里，所以用 $0 的目录找到同目录下的二进制。
set -e
here=$(dirname "$0")
exec "$here/hicar7-recv" --selftest
