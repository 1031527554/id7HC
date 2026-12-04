// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/hisight/AccessUnit.kt。
#include "hisight/access_unit.h"

namespace hicar7::hisight {

std::string VideoGap::to_string() const {
  std::string out = "序号 " + std::to_string(expected_sequence) + " 处收到 " +
                    std::to_string(received_sequence);
  if (jumps > 1) out += "（共跳变 " + std::to_string(jumps) + " 次）";
  out += "，按序号推算手机少发 " + std::to_string(packets_lost) + " 包，本机丢掉 " +
         std::to_string(packets_discarded) + " 包";
  return out;
}

std::vector<int> AccessUnit::nal_types() const {
  std::vector<int> types;
  const std::size_t end = offset + length;
  std::size_t i = offset;
  while (i + 2 < end) {
    if (data[i] == 0 && data[i + 1] == 0) {
      std::size_t start_code_end = 0;
      if (i + 3 < end && data[i + 2] == 0 && data[i + 3] == 1) {
        start_code_end = i + 4;
      } else if (data[i + 2] == 1) {
        start_code_end = i + 3;
      } else {
        start_code_end = static_cast<std::size_t>(-1);
      }
      if (start_code_end != static_cast<std::size_t>(-1)) {
        if (start_code_end < end) types.push_back(data[start_code_end] & 0x1F);
        i = start_code_end;
        continue;
      }
    }
    ++i;
  }
  return types;
}

} // namespace hicar7::hisight
