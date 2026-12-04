// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/hisight/control/ParameterText.kt。
//
// GET_PARAMETER / SET_PARAMETER 的正文格式：每行以 CRLF 结束；GET 每行一个查询名，
// SET 每行 `名字: 值`。末尾允许多余的空行，中间不允许空行。
//
// 上游用 LinkedHashMap：同名不重复，且**保持正文里的出现顺序**——诊断说明里列出的名字/项要按原文顺序，
// 所以这里用「有序小表」而不是 std::map。
#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "common/bytes.h"

namespace hicar7::hisight {

// 有序的「名字 → 值」表（插入顺序，同名不重复；重复由调用方检测并报错）。
class OrderedFields {
public:
  bool contains(const std::string& name) const { return find(name) != nullptr; }
  const std::string* find(const std::string& name) const {
    for (const auto& item : items_) {
      if (item.first == name) return &item.second;
    }
    return nullptr;
  }
  const std::string& get(const std::string& name) const {
    const std::string* value = find(name);
    if (value != nullptr) return *value;
    static const std::string kEmpty;
    return kEmpty;
  }
  void put(const std::string& name, std::string value) { items_.emplace_back(name, std::move(value)); }
  std::size_t size() const { return items_.size(); }
  bool empty() const { return items_.empty(); }
  const std::vector<std::pair<std::string, std::string>>& items() const { return items_; }
  std::vector<std::string> names() const {
    std::vector<std::string> out;
    out.reserve(items_.size());
    for (const auto& item : items_) out.push_back(item.first);
    return out;
  }

private:
  std::vector<std::pair<std::string, std::string>> items_;
};

// 有序的「名字 → 非负整数」表（同上）。
class OrderedIntFields {
public:
  const int* find(const std::string& name) const {
    for (const auto& item : items_) {
      if (item.first == name) return &item.second;
    }
    return nullptr;
  }
  bool contains(const std::string& name) const { return find(name) != nullptr; }
  int get_or(const std::string& name, int fallback) const {
    const int* value = find(name);
    return value == nullptr ? fallback : *value;
  }
  void put(const std::string& name, int value) { items_.emplace_back(name, value); }
  std::size_t size() const { return items_.size(); }
  const std::vector<std::pair<std::string, int>>& items() const { return items_; }

private:
  std::vector<std::pair<std::string, int>> items_;
};

class ParameterText {
public:
  static const std::vector<std::string>& capability_fields();
  static const std::vector<std::string>& metadata_fields();
  static const char* trigger() { return "his_trigger_method"; }

  // 按 CRLF 切行：末尾允许多余空行；中间的空行、单独的 CR/LF、非 ASCII、控制字符都报错。
  static std::vector<std::string> lines(const common::Bytes& body);

  // GET 的查询名：行尾可带一个冒号；名字是小写字母开头的 [a-z0-9_]，不得重复。
  static std::vector<std::string> query_names(const common::Bytes& body);

  // SET 的键值：名字转小写，值去掉两端空格和 TAB。缺冒号/名字未知/重复都报错；
  // unknown 非空时，不认识的「名字: 值」记进去（值截短）并跳过。
  static OrderedFields parameters(const common::Bytes& body, std::vector<std::string>* unknown);

  // 分号分隔的 `名字 整数` 列表（末尾分号可有可无）；lenient 里的名字跳过不合规项而不报错。
  static OrderedIntFields integer_fields(const std::string& value, const std::vector<std::string>& known,
                                         const std::vector<std::string>& lenient);

  static std::string trim_space_tab(const std::string& text);
};

} // namespace hicar7::hisight
