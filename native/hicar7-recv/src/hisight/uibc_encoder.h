// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/hisight/input/UibcEncoder.kt。
//
// 回控连接上的输入封包（UIBC）。每个包：
//   0x00 | 类别(1) | BE16 包总长 | IV16 ‖ AES-CTR( FF×6 ‖ 正文 )
// 类别：通用输入（触摸、按键）为 0，成文输入为 2。
// 正文：触摸 = 动作(0 按下/1 抬起/2 移动) | BE16(1+5N+补齐) | N | N×(编号, BE16 x, BE16 y) | 补齐；
//       按键 = 动作(3 按下/4 抬起) | BE16 9 | 0 | BE16 键码 | BE16 0 | BE32 修饰位；
//       成文 = 0 | BE16(2+n+补齐) | BE16 n | UTF-8 n 字节 | 补齐。
//
// 状态（按下中的触点快照、按下的键）在生成包时更新；调用方必须按顺序把包发出去，发送失败就关闭回控连接，
// 不要重发，以免手机收到重复的按下。
#pragma once

#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "common/aes_ctr.h"
#include "common/bytes.h"
#include "hisight/input.h"

namespace hicar7::hisight {

class UibcEncoder {
public:
  static constexpr const char* TEXT_VENDOR = "input_content";
  // 手机按安卓键码（含修饰位）解释按键包的源设备类型。
  static constexpr int SOURCE_ANDROID_KEYS = 7;

  // 手机没选源设备类型 7 时还能发的基础键（安卓键码）。
  static const std::set<int>& basic_key_codes();

  // session_key 必须 16 字节。events/vendors 是本次协商允许的事件/厂商集合；
  // source_device_type 为 nullptr 表示手机没选源设备类型。
  UibcEncoder(const std::uint8_t* session_key, std::size_t key_size, common::RandomSource& random,
              std::set<std::string> events, std::set<std::string> vendors,
              const int* source_device_type);
  UibcEncoder(const common::Bytes& session_key, common::RandomSource& random,
              std::set<std::string> events, std::set<std::string> vendors,
              const int* source_device_type)
      : UibcEncoder(session_key.data(), session_key.size(), random, std::move(events),
                    std::move(vendors), source_device_type) {}

  // 编码一个输入。未被允许/状态不对时抛 RangeError（用法错误）或 StateError（状态不符）。
  common::Bytes encode(const Input& input);

  // 收尾：取最后一次快照里编号最小的触点，在原位置发 1 点的 UP（手机随之抬起整组），
  // 再按按下的逆序抬起所有键。
  std::vector<common::Bytes> release();

  // 连接已断：丢掉按下状态，不再生成释放包。
  void clear();

private:
  struct Gesture {
    int width = 0;
    int height = 0;
    std::vector<Point> points;
  };

  common::Bytes touch(Touch::Action action, std::vector<Point> points, int width, int height);
  common::Bytes key(Key::Action action, int code, std::uint32_t meta);
  common::Bytes text(const std::string& text);
  common::Bytes wrap(int category, const common::Bytes& body);

  common::AesCtr cipher_;
  common::RandomSource& random_;
  std::set<std::string> events_;
  std::set<std::string> vendors_;
  const int* source_device_type_ = nullptr;

  bool has_gesture_ = false;
  Gesture gesture_;
  // 按下的键：保持首次按下顺序（重复按下更新修饰位但不改变顺序）。
  std::vector<std::pair<int, std::uint32_t>> pressed_keys_;
};

} // namespace hicar7::hisight
