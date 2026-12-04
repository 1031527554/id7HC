// SPDX-License-Identifier: GPL-3.0-only
// 镜像 OpenHC (GPL-3.0-only) core/common/identity/IdentityAssetsTest.kt：
// parsesSample、keyMaterialIsNotPrinted、keyMaterialIsDefensivelyCopied、rejectsBadInput（14 例）。
// 全是假值：仓库里任何地方都不能出现真实的车型编号或密钥材料。
#include "common/bytes.h"
#include "common/error.h"
#include "common/identity.h"

#include "check.h"

#include <string>
#include <vector>

using hicar7::common::Bytes;
using hicar7::common::IdentityAssets;
using hicar7::common::RangeError;
using hicar7::common::to_hex;

namespace {

const char* kSample = R"JSON({
  "format": 1,
  "host": { "modelId": "abcdef", "subModelId": "01", "brand": "OpenHC", "deviceName": "OpenHC Car" },
  "nearbyKeys": { "rootKey": "AAECAwQFBgc=", "constA": "CAkKCwwNDg8=", "constB": "EBESExQVFhc=" },
  "authService": { "packageName": "org.example.auth", "serviceType": "EXAMPLE", "envelopeVersion": "X_0@00000000000000" }
})JSON";

std::string replace_all(std::string text, const std::string& from, const std::string& to) {
  if (from.empty()) return text;
  std::size_t at = 0;
  while ((at = text.find(from, at)) != std::string::npos) {
    text.replace(at, from.size(), to);
    at += to.size();
  }
  return text;
}

} // namespace

HICAR7_TEST(identity_parses_sample) {
  const IdentityAssets assets = IdentityAssets::parse(kSample);
  CHECK_EQ(assets.host().model_id, std::string("ABCDEF")); // 上游会转成大写
  CHECK_EQ(assets.host().sub_model_id, std::string("01"));
  CHECK_EQ(assets.host().model_id + assets.host().sub_model_id, std::string("ABCDEF01"));
  CHECK_EQ(assets.host().brand, std::string("OpenHC"));
  CHECK_EQ(assets.host().device_name, std::string("OpenHC Car"));

  Bytes expected_root(8);
  Bytes expected_a(8);
  Bytes expected_b(8);
  for (int i = 0; i < 8; ++i) {
    expected_root[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i);
    expected_a[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i + 8);
    expected_b[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i + 16);
  }
  CHECK_EQ(to_hex(assets.nearby_keys().root_key()), to_hex(expected_root));
  CHECK_EQ(to_hex(assets.nearby_keys().const_a()), to_hex(expected_a));
  CHECK_EQ(to_hex(assets.nearby_keys().const_b()), to_hex(expected_b));

  CHECK_TRUE(assets.auth_service() == hicar7::common::AuthServiceIdentity::make("org.example.auth", "EXAMPLE"));
  CHECK_EQ(assets.auth_envelope_version(), std::string("X_0@00000000000000"));
  CHECK_EQ(std::string(IdentityAssets::asset_file_name()), std::string("openhc-identity.json"));
  CHECK_EQ(IdentityAssets::FORMAT, 1);
}

HICAR7_TEST(identity_key_material_is_not_printed) {
  const std::string text = IdentityAssets::parse(kSample).nearby_keys().describe();
  CHECK_TRUE(text.find("AAECAw") == std::string::npos);
}

HICAR7_TEST(identity_key_material_has_no_alias) {
  // C++ 侧访问器返回 const 引用（结构上不可改）：取一份拷贝改它，原对象不受影响。
  const IdentityAssets assets = IdentityAssets::parse(kSample);
  Bytes copy = assets.nearby_keys().root_key();
  copy[0] = 99;
  CHECK_EQ(assets.nearby_keys().root_key()[0], std::uint8_t{0});
  const std::string root_hex = to_hex(assets.nearby_keys().root_key()); // 具名：不要对临时串取下标
  CHECK_EQ(root_hex[0], '0');
}

HICAR7_TEST(identity_parses_upstream_example) {
  // 上游 docs/identity.example.json 的原文：真实部署会照这个格式填，必须能解析。
  const char* example = R"JSON({
  "format": 1,
  "host": {
    "modelId": "000000",
    "subModelId": "00",
    "brand": "car",
    "deviceName": "OpenHC"
  },
  "nearbyKeys": {
    "rootKey": "AAAAAAAAAAAAAAAAAAAAAA==",
    "constA": "AAAAAAAAAAAAAAAAAAAAAA==",
    "constB": "AAAAAAAAAAAAAAAAAAAAAA=="
  },
  "authService": {
    "packageName": "example.package",
    "serviceType": "EXAMPLE",
    "envelopeVersion": "example"
  }
})JSON";
  const IdentityAssets assets = IdentityAssets::parse(example);
  CHECK_EQ(assets.host().model_id, std::string("000000"));
  CHECK_EQ(assets.host().sub_model_id, std::string("00"));
  CHECK_EQ(assets.host().brand, std::string("car"));
  CHECK_EQ(assets.host().device_name, std::string("OpenHC"));
  CHECK_EQ(assets.nearby_keys().root_key().size(), std::size_t{16});
  CHECK_EQ(assets.auth_service().service_type, std::string("EXAMPLE"));
  CHECK_EQ(assets.auth_envelope_version(), std::string("example"));
}

HICAR7_TEST(identity_rejects_bad_input) {
  const std::string sample(kSample);
  std::vector<std::string> cases;
  cases.push_back(replace_all(sample, "\"format\": 1", "\"format\": 2"));
  cases.push_back(replace_all(sample, "\"abcdef\"", "\"abcde\""));
  cases.push_back(replace_all(sample, "\"01\"", "\"1\""));
  cases.push_back(replace_all(sample, "\"OpenHC\"", "\"  \""));          // 全空白
  cases.push_back(replace_all(sample, "\"EBESExQVFhc=\"", "\"CAkK\""));
  cases.push_back(replace_all(replace_all(replace_all(sample, "\"AAECAwQFBgc=\"", "\"AAECAw==\""),
                                          "\"CAkKCwwNDg8=\"", "\"BAUGBw==\""),
                              "\"EBESExQVFhc=\"", "\"CAkKCw==\""));     // 三段都短于 5 字节
  cases.push_back(replace_all(sample, "\"AAECAwQFBgc=\"", "\"not base64!\""));
  cases.push_back(replace_all(sample, "\"rootKey\"", "\"rootkey\""));
  cases.push_back(replace_all(sample, "\"EXAMPLE\"", "\"\""));
  cases.push_back(replace_all(sample, "\"authService\"", "\"authservice\""));
  cases.push_back(replace_all(sample, "\"X_0@00000000000000\"", "\" \""));
  cases.push_back(replace_all(sample, "\"envelopeVersion\"", "\"version\""));
  cases.push_back("[]");
  cases.push_back("{");

  for (const std::string& json : cases) {
    CHECK_THROWS(RangeError, IdentityAssets::parse(json));
  }
}

HICAR7_TEST(identity_format_field_must_be_matching_number) {
  // 缺 format 也要拒
  CHECK_THROWS(RangeError, IdentityAssets::parse("{\"host\":{}}"));
  // format 是字符串 "1"（上游 intOrNull 也接受）→ 应当通过 format 这一关，随后因缺 host 字段而失败
  const std::string with_string_format =
      replace_all(replace_all(std::string(kSample), "\"format\": 1", "\"format\": \"1\""),
                  "\"nearbyKeys\"", "\"nearbykeys\"");
  CHECK_THROWS(RangeError, IdentityAssets::parse(with_string_format));
}
