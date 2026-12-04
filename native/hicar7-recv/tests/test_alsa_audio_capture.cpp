// SPDX-License-Identifier: GPL-3.0-only
// ALSA 采集侧的用例：**假表驱动**，不需要声卡、不需要上车 ✓。
// 判据重点是"如实"：参数原样下发、读到多少算多少、缺符号/真错都明说，**不假装读到静音** ✗。
#include "media/alsa_audio_capture.h"

#include "check.h"

#include <cstdint>
#include <string>
#include <vector>

using hicar7::media::AlsaAudioCapture;
using hicar7::media::AlsaCaptureConfig;
using hicar7::media::AlsaFunctionTable;
using hicar7::media::AlsaApi;
using hicar7::media::SndPcm;

namespace {

/* 假 ALSA：记录每次调用，按脚本作答 */
struct FakeAlsa {
  int open_calls = 0;
  int open_stream = -1;
  std::string open_device;
  int set_params_calls = 0;
  unsigned set_rate = 0;
  unsigned set_channels = 0;
  int set_format = -1;
  int recover_calls = 0;
  std::vector<long> script;   // 依次作为 readi 的返回值
  std::size_t script_at = 0;
  long readi_frames_max = 0;

  static int pcm_open(SndPcm* pcm, const char* device, int stream, int mode) {
    (void)mode;
    FakeAlsa* self = current();
    self->open_calls += 1;
    self->open_stream = stream;
    self->open_device = device != nullptr ? device : "";
    *pcm = reinterpret_cast<SndPcm>(0x1);   // 假装给了个句柄
    return 0;
  }
  static int pcm_set_params(SndPcm pcm, int format, int access, unsigned channels, unsigned rate,
                            int soft_resample, unsigned latency) {
    (void)pcm; (void)access; (void)soft_resample; (void)latency;
    FakeAlsa* self = current();
    self->set_params_calls += 1;
    self->set_format = format;
    self->set_channels = channels;
    self->set_rate = rate;
    return 0;
  }
  static long pcm_readi(SndPcm pcm, void* buffer, unsigned long frames) {
    (void)pcm;
    FakeAlsa* self = current();
    self->readi_frames_max = static_cast<long>(frames);
    long value = 0;
    if (self->script_at < self->script.size()) value = self->script[self->script_at++];
    if (value > 0 && buffer != nullptr) {
      const std::size_t bytes = static_cast<std::size_t>(value) * 2u * 1u;   // 1 声道 16 位
      auto* out = static_cast<std::uint8_t*>(buffer);
      for (std::size_t i = 0; i < bytes; ++i) out[i] = static_cast<std::uint8_t>(i);
    }
    return value;
  }
  static int pcm_recover(SndPcm pcm, int err, int silent) {
    (void)pcm; (void)err; (void)silent;
    current()->recover_calls += 1;
    return 0;   // 恢复成功
  }
  static int pcm_close(SndPcm pcm) { (void)pcm; return 0; }
  static const char* strerror(int code) {
    (void)code;
    return "假 ALSA 错误";
  }

  static FakeAlsa*& slot() {
    static FakeAlsa* value = nullptr;
    return value;
  }
  static FakeAlsa* current() { return slot(); }

  AlsaFunctionTable table() {
    AlsaFunctionTable t;
    t.snd_pcm_open = &FakeAlsa::pcm_open;
    t.snd_pcm_set_params = &FakeAlsa::pcm_set_params;
    t.snd_pcm_close = &FakeAlsa::pcm_close;
    t.snd_pcm_recover = &FakeAlsa::pcm_recover;
    t.snd_strerror = &FakeAlsa::strerror;
    t.snd_pcm_readi = &FakeAlsa::pcm_readi;
    return t;
  }
};

AlsaAudioCapture make_capture(FakeAlsa& fake, const AlsaFunctionTable& table,
                              const std::string& device = "plughw:0,2") {
  AlsaApi api;
  api.use_table(table, "fake-alsa");
  AlsaCaptureConfig config;
  config.device = device;
  (void)fake;
  return AlsaAudioCapture(std::move(api), config);
}

} // namespace

HICAR7_TEST(alsa_capture_opens_the_device_with_our_parameters) {
  FakeAlsa fake;
  FakeAlsa::slot() = &fake;
  auto table = fake.table();
  auto capture = make_capture(fake, table, "plughw:0,2");

  CHECK_TRUE(capture.open(16000, 1));
  CHECK_TRUE(capture.device_open());
  CHECK_EQ(fake.open_calls, 1);
  CHECK_EQ(fake.open_stream, hicar7::media::kSndPcmStreamCapture);   // 必须是**采集**流
  CHECK_EQ(fake.open_device, std::string("plughw:0,2"));
  CHECK_EQ(fake.set_params_calls, 1);
  CHECK_EQ(static_cast<int>(fake.set_rate), 16000);
  CHECK_EQ(static_cast<int>(fake.set_channels), 1);
  CHECK_EQ(fake.set_format, hicar7::media::kSndPcmFormatS16Le);
  CHECK_EQ(capture.sample_rate(), 16000);
  CHECK_EQ(capture.channels(), 1);
}

HICAR7_TEST(alsa_capture_reads_frames_and_counts_honestly) {
  FakeAlsa fake;
  FakeAlsa::slot() = &fake;
  fake.script = {320, 160, 0};
  auto table = fake.table();
  auto capture = make_capture(fake, table);
  CHECK_TRUE(capture.open(16000, 1));

  std::uint8_t buffer[1024] = {};
  CHECK_EQ(capture.read_frames(buffer, 320), 320L);
  CHECK_EQ(capture.read_frames(buffer, 320), 160L);
  CHECK_EQ(capture.read_frames(buffer, 320), 0L);      // 0 = 这次没数据，不是错 ✓
  CHECK_EQ(capture.frames_read(), std::uint64_t{480});
  CHECK_EQ(capture.bytes_read(), std::uint64_t{480 * 2});   // 1 声道 × 16 位
  CHECK_EQ(capture.read_errors(), std::uint64_t{0});
  CHECK_TRUE(capture.last_error().empty());
  CHECK_TRUE(capture.describe().find("frames=480") != std::string::npos);
}

HICAR7_TEST(alsa_capture_missing_readi_is_reported_not_faked) {
  FakeAlsa fake;
  FakeAlsa::slot() = &fake;
  auto table = fake.table();
  table.snd_pcm_readi = nullptr;   // 这台机器的 alsa-lib 没绑上采集
  auto capture = make_capture(fake, table);

  CHECK_TRUE(!capture.open(16000, 1));           // 打开就明确拒绝 ✓
  CHECK_TRUE(capture.last_error().find("snd_pcm_readi") != std::string::npos);
  CHECK_EQ(fake.open_calls, 0);                  // 连设备都没开 ✓
  CHECK_TRUE(!capture.device_open());
}

HICAR7_TEST(alsa_capture_recovers_once_then_reports_real_errors) {
  FakeAlsa fake;
  FakeAlsa::slot() = &fake;
  fake.script = {-32, -5};   // 先 EPIPE（可恢复），再不可恢复
  auto table = fake.table();
  auto capture = make_capture(fake, table);
  CHECK_TRUE(capture.open(16000, 1));

  std::uint8_t buffer[512] = {};
  CHECK_EQ(capture.read_frames(buffer, 256), 0L);     // 恢复成功 ⇒ 当作"这次没数据"
  CHECK_EQ(capture.recoveries(), std::uint64_t{1});
  CHECK_EQ(capture.read_errors(), std::uint64_t{0});

  CHECK_EQ(capture.read_frames(buffer, 256), -1L);    // 不可恢复 ⇒ 明说
  CHECK_EQ(capture.read_errors(), std::uint64_t{1});
  CHECK_TRUE(capture.last_error().find("采集读取失败") != std::string::npos);
}

HICAR7_TEST(alsa_capture_rejects_invalid_parameters_and_unopened_reads) {
  FakeAlsa fake;
  FakeAlsa::slot() = &fake;
  auto table = fake.table();
  auto capture = make_capture(fake, table);

  CHECK_TRUE(!capture.open(0, 1));                   // 采样率非法
  CHECK_TRUE(capture.last_error().find("采样率") != std::string::npos);
  CHECK_TRUE(!capture.open(16000, 0));               // 声道非法
  CHECK_EQ(fake.open_calls, 0);

  std::uint8_t buffer[16] = {};
  CHECK_EQ(capture.read_frames(buffer, 8), -1L);     // 没打开就读 ⇒ 明确拒绝
  CHECK_TRUE(capture.last_error().find("还没打开") != std::string::npos);
}
