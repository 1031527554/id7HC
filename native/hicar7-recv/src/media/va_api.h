// SPDX-License-Identifier: GPL-3.0-only
// VA-API 的**动态绑定**：车机上有 libva/libva-drm，但**没有开发头文件**，交叉编译环境也没有，
// 所以这里自己声明所需类型 + 运行时 dlopen 加载，并按需取函数指针。
//
// 类型/字段布局的权威来源：intel/libva（及上游 vaapi/libva）的 `va/va.h`。
// 注意：新版 `va.h` 给部分结构体加了 `va_reserved[VA_PADDING_*]` 填充，而车机是 `libva.so.1`
// （1.x ABI 世代）——这个年代差异必须在车上实证（见 docs/vaapi-decoder.md 的"ABI 年代"一节）。
//
// 设计：函数指针放在一张**可注入的表**里 —— 生产用 dlopen 填，测试用假表填，
// 于是解码逻辑可以在没有 GPU、没有 libva 的机器上被完整测到。
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace hicar7::media {

/* ── 不透明句柄（VA-API 里都是整型句柄，VADisplay 是指针） ── */
using VADisplay = void*;
using VAConfigID = std::uint32_t;
using VAContextID = std::uint32_t;
using VASurfaceID = std::uint32_t;
using VABufferID = std::uint32_t;
using VAImageID = std::uint32_t;
using VAStatus = int;

constexpr VAStatus kVaStatusSuccess = 0;
constexpr int kVaStatusErrorInvalidDisplay = 4;   // 只用于给错误分类，不追求穷举

/* VA_IMAGE_FORMAT 的 fourcc 由四个字符拼成（'N','V','1','2' → NV12） */
constexpr std::uint32_t va_fourcc(char a, char b, char c, char d) {
  return static_cast<std::uint32_t>(a) | (static_cast<std::uint32_t>(b) << 8) |
         (static_cast<std::uint32_t>(c) << 16) | (static_cast<std::uint32_t>(d) << 24);
}
constexpr std::uint32_t kFourccNV12 = va_fourcc('N', 'V', '1', '2');

/* ── 结构体（字段顺序严格照 va.h；用 static_assert 锁住大小） ── */
struct VaImageFormat {
  std::uint32_t fourcc = 0;
  std::uint32_t byte_order = 0;
  std::uint32_t bits_per_pixel = 0;
  std::uint32_t depth = 0;
  std::uint32_t red_mask = 0;
  std::uint32_t green_mask = 0;
  std::uint32_t blue_mask = 0;
  std::uint32_t alpha_mask = 0;
};
static_assert(sizeof(VaImageFormat) == 32, "VAImageFormat 必须是 32 字节");

/* va.h: image_id, format, buf, width, height, data_size, num_planes, pitches[3], offsets[3],
   num_palette_entries, entry_bytes, component_order[4]，然后是尾部——**两代不同**：
     · 1.x（车机是 SONAME `libva.so.1`）：`int32_t palette[16]` → 结构体 152 字节
     · 新版：把 palette 段换成 `uint32_t va_reserved[4]` → 104 字节
   这里取**超集**（保留 palette[16]）：字段偏移在两代里到 component_order 为止完全一致，
   而尾部只在调色板格式下才被读（我们只用 NV12）。结构体"比驱动需要的更大"是安全的，
   "更小"才会被读越界。 */
struct VaImage {
  VAImageID image_id = 0;
  VaImageFormat format{};
  VABufferID buf = 0;
  std::uint16_t width = 0;
  std::uint16_t height = 0;
  std::uint32_t data_size = 0;
  std::uint32_t num_planes = 0;
  std::uint32_t pitches[3] = {0, 0, 0};
  std::uint32_t offsets[3] = {0, 0, 0};
  std::int32_t num_palette_entries = 0;
  std::int32_t entry_bytes = 0;
  std::int8_t component_order[4] = {0, 0, 0, 0};
  std::int32_t palette[16] = {0};
};
static_assert(sizeof(VaImage) == 152, "VAImage 取两代超集 = 152 字节");

/* 用到的 VAProfile / VAEntrypoint 值（va.h 的枚举值，编号稳定） */
constexpr int kProfileH264Baseline = 5;
constexpr int kProfileH264Main = 6;
constexpr int kProfileH264High = 7;
constexpr int kEntrypointVLD = 1;

/* 用到的 VABufferType 值（va.h） */
constexpr int kBufferTypePictureParameter = 11;
constexpr int kBufferTypeSliceParameter = 9;
constexpr int kBufferTypeSliceData = 10;   // VASliceDataBufferType
constexpr int kBufferTypeIQMatrix = 12;

/** dlopen 出来的函数指针表；测试可以直接填假函数。 */
struct VaFunctionTable {
  VAStatus (*vaInitialize)(VADisplay, int*, int*) = nullptr;
  VAStatus (*vaTerminate)(VADisplay) = nullptr;
  VADisplay (*vaGetDisplayDRM)(int) = nullptr;   // 来自 libva-drm
  VAStatus (*vaCreateConfig)(VADisplay, int, int, void*, int, VAConfigID*) = nullptr;
  VAStatus (*vaDestroyConfig)(VADisplay, VAConfigID) = nullptr;
  VAStatus (*vaCreateSurfaces)(VADisplay, int, unsigned int, unsigned int, VASurfaceID*, int, void*, int) = nullptr;
  VAStatus (*vaDestroySurfaces)(VADisplay, VASurfaceID*, int) = nullptr;
  VAStatus (*vaCreateContext)(VADisplay, VAConfigID, int, int, int, VASurfaceID*, int, VAContextID*) = nullptr;
  VAStatus (*vaDestroyContext)(VADisplay, VAContextID) = nullptr;
  VAStatus (*vaCreateBuffer)(VADisplay, VAContextID, int, unsigned int, unsigned int, void*, VABufferID*) = nullptr;
  VAStatus (*vaDestroyBuffer)(VADisplay, VABufferID) = nullptr;
  VAStatus (*vaBeginPicture)(VADisplay, VAContextID, VASurfaceID) = nullptr;
  VAStatus (*vaRenderPicture)(VADisplay, VAContextID, VABufferID*, int) = nullptr;
  VAStatus (*vaEndPicture)(VADisplay, VAContextID) = nullptr;
  VAStatus (*vaSyncSurface)(VADisplay, VASurfaceID) = nullptr;
  VAStatus (*vaDeriveImage)(VADisplay, VASurfaceID, VaImage*) = nullptr;
  VAStatus (*vaDestroyImage)(VADisplay, VAImageID) = nullptr;
  VAStatus (*vaMapBuffer)(VADisplay, VABufferID, void**) = nullptr;
  VAStatus (*vaUnmapBuffer)(VADisplay, VABufferID) = nullptr;
  const char* (*vaErrorStr)(VAStatus) = nullptr;
};

/** 加载结果：要么拿到可用的库，要么给出**说清缺什么**的错误。 */
class VaApi {
public:
  VaApi() = default;
  ~VaApi();
  VaApi(const VaApi&) = delete;
  VaApi& operator=(const VaApi&) = delete;
  VaApi(VaApi&& other) noexcept;
  VaApi& operator=(VaApi&& other) noexcept;

  /** 从 dlopen 的库填函数表。`va_lib` 默认 "libva.so.1"，`va_drm_lib` 默认 "libva-drm.so.1"。
      失败时返回 false 并填 error（列出**第一个缺失的符号**，而不是只说"加载失败"）。 */
  bool load(std::string* error, const std::string& va_lib = "libva.so.1",
            const std::string& va_drm_lib = "libva-drm.so.1");

  /** 直接用注入的表（测试用）。 */
  void use_table(const VaFunctionTable& table, std::string label);

  bool loaded() const { return loaded_; }
  const std::string& label() const { return label_; }
  const VaFunctionTable& table() const { return table_; }

  /** 人类可读的 VAStatus 文本（有 vaErrorStr 就用它，否则给数字）。 */
  std::string status_text(VAStatus status) const;

/** 初始化显示（生产路径：vaGetDisplayDRM(fd) → vaInitialize，按上面的顺序试驱动）。
    返回 false 时填 error；多个驱动都失败时，error 里会列出**每一次**的失败原因。 */
  bool initialize_display(int drm_fd, std::string* error);
  bool initialized() const { return display_ != nullptr; }
  VADisplay display() const { return display_; }
  int version_major() const { return version_major_; }
  int version_minor() const { return version_minor_; }
  void close();

private:
  void* va_handle_ = nullptr;
  void* drm_handle_ = nullptr;
  VaFunctionTable table_{};
  VADisplay display_ = nullptr;
  int version_major_ = 0;
  int version_minor_ = 0;
  bool loaded_ = false;
  bool owns_display_ = false;
  std::string label_ = "unloaded";
};

/** 驱动尝试顺序：操作者若已设 `LIBVA_DRIVER_NAME` 就**只用它**（他的选择优先）；
    否则依次试 `iHD` → `i965` → `""`（空串 = 不设该变量，让 libva 自己选）。
    为什么需要：车机上 `/usr/lib/dri/` 里 **i965 与 iHD 都在**（真车实测），
    而 Apollo Lake 上 iHD 打不开是有可能发生的 —— 明确回退比"报一句失败"有用得多。 */
std::vector<std::string> va_driver_candidates(const std::optional<std::string>& env_value);

} // namespace hicar7::media
