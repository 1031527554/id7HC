// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/auth/crypto/AuthCrypto.kt 的 Hkdf。
#include "auth/hkdf.h"

#include "common/error.h"
#include "common/sha256.h"

#include <algorithm>
#include <string>

namespace hicar7::auth {

common::Bytes Hkdf::sha256(const common::Bytes& ikm, const common::Bytes& salt,
                           const common::Bytes& info, std::size_t out_len) {
  using common::Bytes;
  using common::Sha256;
  constexpr std::size_t kHashLen = Sha256::DIGEST_BYTES;
  if (out_len > 255 * kHashLen) {
    throw common::RangeError("HKDF 输出过长: " + std::to_string(out_len));
  }

  // extract：salt 为空 → 全零串
  Bytes salt_used = salt;
  if (salt_used.empty()) salt_used.assign(kHashLen, 0);
  const Bytes prk = Sha256::hmac(salt_used, ikm);

  // expand：T(n) = HMAC(PRK, T(n-1) || info || n)
  Bytes out;
  out.reserve(out_len);
  Bytes t;
  for (std::uint8_t counter = 1; out.size() < out_len; ++counter) {
    Bytes block;
    block.reserve(t.size() + info.size() + 1);
    block.insert(block.end(), t.begin(), t.end());
    block.insert(block.end(), info.begin(), info.end());
    block.push_back(counter);
    t = Sha256::hmac(prk, block);
    const std::size_t take = std::min(t.size(), out_len - out.size());
    out.insert(out.end(), t.begin(), t.begin() + static_cast<std::ptrdiff_t>(take));
  }
  return out;
}

} // namespace hicar7::auth
