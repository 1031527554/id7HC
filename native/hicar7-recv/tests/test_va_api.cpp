// SPDX-License-Identifier: GPL-3.0-only
// VA-API 动态绑定层的测试：库缺失/符号缺失时的**可定位错误**、注入表后的调用路径、
// 以及结构体尺寸（ABI 关键：小于驱动需要的尺寸 = 被读越界）。
#include "media/va_api.h"

#include "check.h"

#include <cstdint>
#include <string>

using hicar7::media::VaApi;
using hicar7::media::VaFunctionTable;
using hicar7::media::VaImage;
using hicar7::media::VaImageFormat;

namespace {

struct FakeState {
  int init_calls = 0;
  int terminate_calls = 0;
  int last_major = 0;
  int last_minor = 0;
};

FakeState* g_state = nullptr;

int fake_initialize(void* display, int* major, int* minor) {
  (void)display;
  if (g_state != nullptr) {
    g_state->init_calls += 1;
    *major = 1;
    *minor = 9900;
    g_state->last_major = *major;
    g_state->last_minor = *minor;
  }
  return 0;
}

int fake_terminate(void* display) {
  (void)display;
  if (g_state != nullptr) g_state->terminate_calls += 1;
  return 0;
}

void* fake_get_display_drm(int fd) {
  (void)fd;
  return reinterpret_cast<void*>(0x1234);   // 假装拿到 display
}

const char* fake_error_str(int status) {
  return status == 0 ? "success" : "fake error";
}

} // namespace

HICAR7_TEST(va_driver_candidates_respects_the_operator_and_falls_back) {
  using hicar7::media::va_driver_candidates;
  /* 操作者明确指定了驱动 ⇒ 只用它（尊重现场判断，不偷偷换） */
  const auto only_965 = va_driver_candidates(std::string("i965"));
  CHECK_EQ(only_965.size(), std::size_t{1});
  CHECK_EQ(only_965[0], std::string("i965"));

  /* 没指定 ⇒ 依次 iHD → i965 → 空串（让 libva 自选）；真车实测车机上两者都在 */
  const auto defaults = va_driver_candidates(std::nullopt);
  CHECK_EQ(defaults.size(), std::size_t{3});
  CHECK_EQ(defaults[0], std::string("iHD"));
  CHECK_EQ(defaults[1], std::string("i965"));
  CHECK_EQ(defaults[2], std::string(""));

  /* 空串当"没指定"处理 */
  const auto empty_env = va_driver_candidates(std::string(""));
  CHECK_EQ(empty_env.size(), std::size_t{3});
}

HICAR7_TEST(va_api_load_reports_missing_library_by_name) {
  VaApi api;
  std::string error;
  // 这个库名肯定不存在——错误里必须**带上库名**，而不是笼统的"加载失败"
  CHECK_TRUE(!api.load(&error, "libva.so.999-nonexistent", "libva-drm.so.999-nonexistent"));
  CHECK_TRUE(error.find("libva.so.999-nonexistent") != std::string::npos);
  CHECK_TRUE(!api.loaded());
  CHECK_EQ(api.label(), std::string("unloaded"));
}

HICAR7_TEST(va_api_load_reports_first_missing_symbol) {
  VaApi api;
  std::string error;
  // libc 存在，但没有 vaInitialize 等符号 → 错误里应点名第一个缺失的符号
  CHECK_TRUE(!api.load(&error, "libc.so.6", "libc.so.6"));
  CHECK_TRUE(error.find("缺少符号") != std::string::npos);
  CHECK_TRUE(error.find("vaInitialize") != std::string::npos);
  CHECK_TRUE(!api.loaded());
}

HICAR7_TEST(va_api_injected_table_drives_display_lifecycle) {
  FakeState state;
  g_state = &state;

  VaFunctionTable table;
  table.vaGetDisplayDRM = &fake_get_display_drm;
  table.vaInitialize = &fake_initialize;
  table.vaTerminate = &fake_terminate;
  table.vaErrorStr = &fake_error_str;

  VaApi api;
  api.use_table(table, "fake-libva");
  CHECK_TRUE(api.loaded());
  CHECK_EQ(api.label(), std::string("fake-libva"));
  CHECK_TRUE(!api.initialized());

  std::string error;
  CHECK_TRUE(api.initialize_display(7, &error));
  CHECK_TRUE(api.initialized());
  CHECK_EQ(state.init_calls, 1);
  CHECK_EQ(api.version_major(), 1);
  CHECK_EQ(api.version_minor(), 9900);
  CHECK_EQ(api.status_text(0), std::string("success"));

  api.close();
  CHECK_EQ(state.terminate_calls, 1);
  CHECK_TRUE(!api.initialized());
  CHECK_TRUE(!api.loaded());
  g_state = nullptr;
}

HICAR7_TEST(va_api_initialize_without_loader_reports_clear_error) {
  VaApi api;                       // 什么都没加载
  std::string error;
  CHECK_TRUE(!api.initialize_display(-1, &error));
  CHECK_TRUE(error.find("没有加载") != std::string::npos);

  // 有表但缺 vaGetDisplayDRM（只有 libva 本体、没有 libva-drm）
  VaFunctionTable table;
  table.vaInitialize = &fake_initialize;
  VaApi api2;
  api2.use_table(table, "fake-partial");
  std::string error2;
  CHECK_TRUE(!api2.initialize_display(-1, &error2));
  CHECK_TRUE(error2.find("vaGetDisplayDRM") != std::string::npos);
}

HICAR7_TEST(va_api_struct_sizes_match_the_abi_superset) {
  /* 这两条是"读越界"的第一道防线：
     · VaImageFormat 两代一致 = 32 字节；
     · VaImage 取 1.x/新版超集 = 152 字节（新版 104 字节，尾部把 palette[16] 换成 va_reserved[4]）。 */
  CHECK_EQ(sizeof(VaImageFormat), std::size_t{32});
  CHECK_EQ(sizeof(VaImage), std::size_t{152});
  CHECK_EQ(offsetof(VaImage, buf), std::size_t{36});      // buf 在第三位（不是最后！）
  CHECK_EQ(offsetof(VaImage, pitches), std::size_t{52});
  CHECK_EQ(offsetof(VaImage, offsets), std::size_t{64});
  CHECK_EQ(hicar7::media::kFourccNV12, std::uint32_t{0x3231564E});
}
