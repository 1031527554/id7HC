// SPDX-License-Identifier: GPL-3.0-only
// 服务自检（--selfcheck）：一条命令在**车机上**核对已移植模块（公开向量），
// 用于上车第一步"这台机器上还对不对"，以及排查 glibc/字节序/文件系统差异。
#pragma once

namespace hicar7::service {

// 0 = 全部通过；1 = 有失败（细节打印到 stdout）。
int run_selfcheck();

} // namespace hicar7::service
