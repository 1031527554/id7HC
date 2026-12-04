// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/auth/crypto/AuthCrypto.kt 的 Hkdf。
//
// HKDF-SHA256（RFC 5869）：extract 得 PRK，再用 expand 拉出 out_len 字节。
#pragma once

#include <cstddef>

#include "common/bytes.h"

namespace hicar7::auth {

struct Hkdf {
  // salt 为空时按 RFC 5869 用全零（长度 = 哈希长度）。
  // out_len 上限 255 * 32（RFC 5869 的 L 限制），超出抛 RangeError。
  static common::Bytes sha256(const common::Bytes& ikm, const common::Bytes& salt,
                              const common::Bytes& info, std::size_t out_len);
};

} // namespace hicar7::auth
