// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/hisight/input/UibcEncoder.kt。
#include "hisight/uibc_encoder.h"

#include "common/error.h"
#include "common/utf8.h"

#include <algorithm>
#include <string>

namespace hicar7::hisight {
namespace {

constexpr int kCategoryGeneric = 0;
constexpr int kCategoryVendor = 2;
constexpr std::size_t kMaxPoints = 10;
constexpr std::size_t kMaxTextBytes = 472;

void put_be16(common::Bytes& b, std::size_t at, int value) {
  b[at] = static_cast<std::uint8_t>(value >> 8);
  b[at + 1] = static_cast<std::uint8_t>(value);
}

bool contains(const std::set<std::string>& set, const std::string& value) {
  return set.find(value) != set.end();
}

} // namespace

const std::set<int>& UibcEncoder::basic_key_codes() {
  static const std::set<int> codes = {4,  5,  6,  19, 20, 21, 22,  23,  24,
                                      25, 85, 86, 87, 88, 89, 90, 126, 127};
  return codes;
}

UibcEncoder::UibcEncoder(const std::uint8_t* session_key, std::size_t key_size,
                         common::RandomSource& random, std::set<std::string> events,
                         std::set<std::string> vendors, const int* source_device_type)
    : cipher_(session_key, key_size),
      random_(random),
      events_(std::move(events)),
      vendors_(std::move(vendors)),
      source_device_type_(source_device_type) {
  if (key_size != common::AesCtr::KEY_BYTES) {
    throw common::RangeError("会话密钥必须是 16 字节: " + std::to_string(key_size));
  }
}

common::Bytes UibcEncoder::encode(const Input& input) {
  if (const Touch* t = std::get_if<Touch>(&input)) {
    return touch(t->action, t->points, t->width, t->height);
  }
  if (const Key* k = std::get_if<Key>(&input)) {
    return key(k->action, k->key_code, k->meta_state);
  }
  return text(std::get<Text>(input).text);
}

std::vector<common::Bytes> UibcEncoder::release() {
  std::vector<common::Bytes> out;
  if (has_gesture_) {
    std::vector<Point> first{gesture_.points.front()};
    out.push_back(touch(Touch::Action::UP, first, gesture_.width, gesture_.height));
  }
  for (std::size_t i = pressed_keys_.size(); i > 0; --i) {
    const auto& kv = pressed_keys_[i - 1];
    out.push_back(key(Key::Action::UP, kv.first, kv.second));
  }
  return out;
}

void UibcEncoder::clear() {
  has_gesture_ = false;
  gesture_ = Gesture{};
  pressed_keys_.clear();
}

common::Bytes UibcEncoder::touch(Touch::Action action, std::vector<Point> points, int width,
                                 int height) {
  const char* event = nullptr;
  switch (action) {
  case Touch::Action::DOWN:
    event = "left_point_down";
    break;
  case Touch::Action::UP:
    event = "left_point_up";
    break;
  case Touch::Action::MOVE:
    event = "left_move";
    break;
  }
  if (!contains(events_, event)) throw common::RangeError("触摸事件未经本次协商允许");
  if (width < 1 || width > 65535 || height < 1 || height > 65535) {
    throw common::RangeError("视频宽高必须是 1..65535");
  }
  if (points.empty() || points.size() > kMaxPoints) {
    throw common::RangeError("触点数必须是 1..10");
  }
  for (const Point& p : points) {
    if (p.id < 0 || p.id > 31 || p.x < 0 || p.x >= width || p.y < 0 || p.y >= height) {
      throw common::RangeError("触点编号或坐标超出范围");
    }
  }
  std::sort(points.begin(), points.end(), [](const Point& a, const Point& b) { return a.id < b.id; });
  for (std::size_t i = 1; i < points.size(); ++i) {
    if (points[i].id == points[i - 1].id) throw common::RangeError("触点编号重复");
  }
  switch (action) {
  case Touch::Action::DOWN:
    if (has_gesture_) throw common::StateError("还有按下的触点时不能再按下");
    break;
  case Touch::Action::MOVE:
    if (!has_gesture_) throw common::StateError("移动前必须先按下");
    break;
  case Touch::Action::UP: {
    if (points.size() != 1) throw common::RangeError("抬起只能带一个触点");
    bool found = false;
    if (has_gesture_) {
      for (const Point& p : gesture_.points) {
        if (p.id == points[0].id) found = true;
      }
    }
    if (!found) throw common::StateError("抬起的触点不在当前按下的触点里");
    break;
  }
  }

  const std::size_t n = points.size();
  const std::size_t padding = (4 + 5 * n) % 2;
  common::Bytes body(4 + 5 * n + padding, 0);
  body[0] = (action == Touch::Action::DOWN) ? 0 : (action == Touch::Action::UP ? 1 : 2);
  put_be16(body, 1, static_cast<int>(1 + 5 * n + padding));
  body[3] = static_cast<std::uint8_t>(n);
  std::size_t at = 4;
  for (const Point& p : points) {
    body[at] = static_cast<std::uint8_t>(p.id);
    put_be16(body, at + 1, p.x);
    put_be16(body, at + 3, p.y);
    at += 5;
  }
  common::Bytes packet = wrap(kCategoryGeneric, body);
  if (action == Touch::Action::UP) {
    has_gesture_ = false;
    gesture_ = Gesture{};
  } else {
    has_gesture_ = true;
    gesture_.width = width;
    gesture_.height = height;
    gesture_.points = points;
  }
  return packet;
}

common::Bytes UibcEncoder::key(Key::Action action, int code, std::uint32_t meta) {
  const char* event = (action == Key::Action::DOWN) ? "left_key_down" : "left_key_up";
  if (!contains(events_, event)) throw common::RangeError("按键未经本次协商允许");
  if (code < 0 || code > 0xFFFF) throw common::RangeError("键码或修饰位超出范围");
  const bool android_keys = source_device_type_ != nullptr && *source_device_type_ == SOURCE_ANDROID_KEYS;
  if (!android_keys && (basic_key_codes().find(code) == basic_key_codes().end() || meta != 0)) {
    throw common::RangeError("手机没选源设备类型 7，只能发基础键、修饰位为 0");
  }
  auto find_code = [&]() -> std::vector<std::pair<int, std::uint32_t>>::iterator {
    return std::find_if(pressed_keys_.begin(), pressed_keys_.end(),
                        [&](const std::pair<int, std::uint32_t>& kv) { return kv.first == code; });
  };
  if (action == Key::Action::UP) {
    if (find_code() == pressed_keys_.end()) throw common::StateError("按键抬起前必须已经按下");
  }
  common::Bytes body(12, 0);
  body[0] = (action == Key::Action::DOWN) ? 3 : 4;
  put_be16(body, 1, 9);
  put_be16(body, 4, code);
  for (int i = 0; i < 4; ++i) {
    body[8 + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(meta >> (24 - 8 * i));
  }
  common::Bytes packet = wrap(kCategoryGeneric, body);
  auto it = find_code();
  if (action == Key::Action::DOWN) {
    if (it == pressed_keys_.end()) {
      pressed_keys_.emplace_back(code, meta);
    } else {
      it->second = meta;
    }
  } else {
    pressed_keys_.erase(it);
  }
  return packet;
}

common::Bytes UibcEncoder::text(const std::string& text) {
  if (!contains(vendors_, TEXT_VENDOR)) throw common::RangeError("成文输入未经本次协商允许");
  if (text.find('\0') != std::string::npos) throw common::RangeError("成文输入不能含 NUL");
  // 严格校验 UTF-8（对应上游 CharsetEncoder 的 REPORT 策略）
  try {
    (void)common::Utf8::decode_strict(common::Utf8::encode(text));
  } catch (const common::Utf8Error&) {
    throw common::RangeError("成文输入含无法编码的字符");
  }
  const common::Bytes raw = common::Utf8::encode(text);
  if (raw.empty() || raw.size() > kMaxTextBytes) {
    throw common::RangeError("成文输入的 UTF-8 字节数必须是 1..472");
  }
  const std::size_t padding = (5 + raw.size()) % 2;
  common::Bytes body(5 + raw.size() + padding, 0);
  put_be16(body, 1, static_cast<int>(2 + raw.size() + padding));
  put_be16(body, 3, static_cast<int>(raw.size()));
  std::copy(raw.begin(), raw.end(), body.begin() + 5);
  return wrap(kCategoryVendor, body);
}

common::Bytes UibcEncoder::wrap(int category, const common::Bytes& body) {
  common::Bytes plain(6 + body.size(), 0);
  for (std::size_t i = 0; i < 6; ++i) plain[i] = 0xFF;
  std::copy(body.begin(), body.end(), plain.begin() + 6);
  const common::Bytes sealed = cipher_.seal(random_, plain);
  common::Bytes packet(4 + sealed.size(), 0);
  packet[1] = static_cast<std::uint8_t>(category);
  put_be16(packet, 2, static_cast<int>(packet.size()));
  std::copy(sealed.begin(), sealed.end(), packet.begin() + 4);
  return packet;
}

} // namespace hicar7::hisight
