// SPDX-License-Identifier: GPL-3.0-only
// 生产层组合（`ProductionLayers`）的接线测试：确认投屏层给的是**真的** hisight 实现，
// 而不是"未移植"占位层。占位层的语义是"被要求投屏时诚实结束"，真层会真的开始协商——
// 两者最干净的区分点是：**真层要求会话密钥必须 16 字节**（占位层根本不看密钥）。
#include "session/layers.h"

#include "check.h"
#include "auth/random.h"
#include "auth/trust_store.h"
#include "common/bytes.h"
#include "common/error.h"
#include "common/identity.h"
#include "session/receiver_config.h"

#include <cstdint>
#include <string>
#include <vector>

using hicar7::auth::FixedRandom;
using hicar7::auth::InMemoryTrustStore;
using hicar7::common::AuthServiceIdentity;
using hicar7::common::Bytes;
using hicar7::common::HostIdentity;
using hicar7::common::IdentityAssets;
using hicar7::common::NearbyKeyMaterial;
using hicar7::common::RangeError;
using hicar7::session::DisplaySettings;
using hicar7::session::ProductionLayers;
using hicar7::session::ReceiverConfig;
using hicar7::session::VideoSink;

namespace {

// 视频回调在这里不关心内容，只关心"层有没有把帧交出来"。
class NullSink : public VideoSink {
public:
  void on_access_unit(const hicar7::session::AccessUnit& /*unit*/) override { ++received; }
  int received = 0;
};

IdentityAssets synthetic_identity() {
  const HostIdentity host = HostIdentity::make("ABCDEF", "01", "OpenHC", "OpenHC Car");
  NearbyKeyMaterial keys(Bytes(16, 1), Bytes(16, 2), Bytes(16, 3));
  const AuthServiceIdentity service = AuthServiceIdentity::make("org.example.auth", "EXAMPLE");
  return IdentityAssets(host, std::move(keys), service, "X_0@00000000000000");
}

DisplaySettings display_settings() {
  DisplaySettings display;
  display.width = 1280;
  display.height = 720;
  display.fps = 30;
  display.dpi = 160;
  display.density = 1.0;
  return display;
}

} // namespace

HICAR7_TEST(production_layers_hisight_is_the_real_receiver) {
  InMemoryTrustStore store;
  // 每段 4096 字节、共 8 段：构造与协商期间要多少给多少
  FixedRandom random(std::vector<Bytes>(8, Bytes(4096, 0x5A)));
  ReceiverConfig config(synthetic_identity(), std::nullopt, "192.168.66.100", 41000,
                        display_settings(), store, random);
  ProductionLayers layers(config);
  NullSink sink;

  // ① 密钥长度不对：真层抛 RangeError；占位层不会（它连密钥都不看）→ 这一条就证明是真层
  CHECK_THROWS(RangeError, layers.hisight(Bytes(15, 7), sink));

  // ② 合规密钥：拿到一个非空层
  hicar7::session::HiSightLayer* layer = layers.hisight(Bytes(16, 9), sink);
  CHECK_TRUE(layer != nullptr);
}

HICAR7_TEST(production_layers_config_is_validated_at_construction) {
  InMemoryTrustStore store;
  FixedRandom random(std::vector<Bytes>(8, Bytes(4096, 0x5A)));
  // 屏幕参数非法（0）必须在**构造配置**时就报错，而不是等到投屏那一刻
  DisplaySettings bad;
  CHECK_THROWS(RangeError, ReceiverConfig(synthetic_identity(), std::nullopt, "192.168.66.100", 41000,
                                          bad, store, random));
}

// ── 麦克风"声明与能力一致"（第 170 轮）：只有采集真的就绪（set_mic_profile_json 被调用 ✓）
// 才会在设备会话配置里出现 MicConfig ⇒ 手机才会看到 mic1 与属性 2102 ✓；默认**不声明** ✓。
#include "dmsdp/audio/mic_stream.h"

HICAR7_TEST(receiver_config_declares_mic_only_when_capture_is_ready) {
  InMemoryTrustStore store;
  FixedRandom random(std::vector<Bytes>(4, Bytes(4096, 0x5A)));
  ReceiverConfig config(synthetic_identity(), std::nullopt, "192.168.66.100", 41000,
                        display_settings(), store, random);

  /* ① 默认（采集未就绪 / 不带 --mic）：**不声明**麦克风 ✓ */
  const hicar7::dmsdp::DmsdpConfig off = config.dmsdp_config("192.168.66.2", std::nullopt);
  CHECK_TRUE(!off.mic().has_value());

  /* ② 采集打开成功 ⇒ 服务侧调用 set_mic_profile_json ⇒ 声明出现 ✓，且 2102 就是那份 profile ✓ */
  const std::string profile = hicar7::dmsdp::audio::MicProfile::pcm_16k_mono().json();
  config.set_mic_profile_json(profile);
  const hicar7::dmsdp::DmsdpConfig on = config.dmsdp_config("192.168.66.2", std::nullopt);
  CHECK_TRUE(on.mic().has_value());
  if (on.mic().has_value()) {
    CHECK_TRUE(on.mic()->profile().has_value());
    if (on.mic()->profile().has_value()) CHECK_EQ(*on.mic()->profile(), profile);
  }

  /* ③ 声明的内容与"手机侧会落到 PCM"这个前提一致 ✓（16k 单声道、16 位 ⇒ 率×声道×位深=256000 ≤ 520000） */
  CHECK_TRUE(profile.find("\"sampleRate\":16000") != std::string::npos);
  CHECK_TRUE(profile.find("\"channel\":16") != std::string::npos);
  CHECK_TRUE(profile.find("\"codecs\":[1]") != std::string::npos);
}