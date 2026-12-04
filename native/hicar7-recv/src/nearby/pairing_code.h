// SPDX-License-Identifier: GPL-3.0-only
// 配对连接码（6 位数字）。
//
// 为什么需要：有线流程里连接码由**手机**在配对时给出（见 ServeOptions::pin 的注释），车机只负责显示；
// 而无线流程没有蓝牙握手，车机必须在二维码里**预先**把码给手机 —— 所以无线模式下由车机自己生成一个，
// 既写进二维码，也随 status 下发给应用显示。这样装上去就能用，不需要谁在车机上敲数字。
#pragma once

#include <functional>
#include <string>

namespace hicar7::nearby {

/** 生成 6 位连接码（字符串，**允许前导 0**）。digit 每次返回 0..9；允许前导 0 是刻意的。 */
std::string generate_pin_code(const std::function<int()>& digit);

/** 恰好 6 位十进制数字。 */
bool is_valid_pin_code(const std::string& code);

} // namespace hicar7::nearby
