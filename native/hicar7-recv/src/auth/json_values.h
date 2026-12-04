// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/auth/hichain/JsonValues.kt（Apache-2.0 部分见上游文件头）。
//
// 认证消息里的 JSON 读写小工具。认证库消息（HiChain JSON）的读取规则与原库一致：
// 字段名不区分大小写、同名取第一个；数值字段按整数读取（非整数向零截断、越界饱和到 Int 范围）；
// 字节字段是偶数长度十六进制字符串（只认 ASCII），超上限或格式不对当作缺失。
// 外层消息与错误通知的识别字段区分大小写（用 exact_string）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "common/bytes.h"
#include "common/json.h"

namespace hicar7::auth::hichain {

using common::Bytes;
using common::JsonValue;

// 整段文本必须是一个 JSON 对象，否则抛 MalformedMessage（异常信息不带原文）。
JsonValue parse_json_object(const std::string& text, const std::string& what);

// 按字段名取值，ASCII 字母不区分大小写，多个匹配取第一个。找不到返回 nullptr。
const JsonValue* field(const JsonValue& object, const std::string& name);

// 数值字段：缺失/不是数值返回 nullopt；非整数向零截断，超出 int 范围饱和（Kotlin 的 numberAsInt）。
std::optional<std::int32_t> number_as_int(const JsonValue* value);
std::optional<std::int32_t> int_value(const JsonValue& object, const std::string& name);

// 严格整数：是数值、没有小数部分、在 int 范围内。
std::optional<std::int32_t> strict_int(const JsonValue* value);
std::optional<std::int32_t> strict_int_field(const JsonValue& object, const std::string& name);

std::optional<std::string> string_or_null(const JsonValue* value);
std::optional<std::string> string_value(const JsonValue& object, const std::string& name);
const JsonValue* object_value(const JsonValue& object, const std::string& name);
// 字段名区分大小写的字符串字段（外层消息用）。
std::optional<std::string> exact_string(const JsonValue& object, const std::string& name);

// 十六进制字节字段：长度奇数、含非 ASCII 十六进制字符、或解码后超过 max_bytes 时返回 nullopt。
std::optional<Bytes> decode_hex(const std::string& text, std::size_t max_bytes);
std::optional<Bytes> hex_value(const JsonValue& object, const std::string& name, std::size_t max_bytes);

// 从 start 起找一个完整 JSON 对象的结束位置（不含）；跳过字符串内的括号与转义。没闭合返回 -1。
int json_object_end(const std::string& text, int start);

// 紧凑 JSON 输出，逐字节对齐 Python json.dumps(obj, ensure_ascii=False, separators=(",", ":"))。
struct CompactJson {
  static std::string write(const JsonValue& element);
  static std::string write_string_map(const std::vector<std::pair<std::string, std::string>>& map);
  static std::string quote(const std::string& value);
};

} // namespace hicar7::auth::hichain
