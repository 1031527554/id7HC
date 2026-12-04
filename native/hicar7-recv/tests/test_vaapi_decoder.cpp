// SPDX-License-Identifier: GPL-3.0-only
// VA-API H.264 解码器的离线测试：**假函数表**驱动，不需要 GPU、不需要 libva。
// 覆盖：初始化调用序列、每帧的缓冲类型/尺寸、NV12 按 pitch 拷贝（非紧凑 stride）、
//       错误传播（带 VAStatus 文本）、不支持的 SPS 被明确拒绝、P 帧参考上一帧。
#include "media/vaapi_decoder.h"

#include "check.h"
#include "media/h264_nal.h"
#include "media/va_api.h"
#include "media/va_h264_types.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using hicar7::common::Bytes;
using hicar7::media::kBufferTypePictureParameter;
using hicar7::media::kBufferTypeSliceData;
using hicar7::media::kBufferTypeSliceParameter;
using hicar7::media::VaapiDecoder;
using hicar7::media::VaFunctionTable;
using hicar7::media::VaImage;
using hicar7::media::VASurfaceID;

namespace {

constexpr unsigned kWidth = 128;
constexpr unsigned kHeight = 96;
constexpr int kPitch = 192;   // 故意大于宽度：验证按 pitch 拷贝

struct FakeVa {
  std::vector<std::string> calls;
  int profile = -1;
  int entrypoint = -1;
  unsigned surfaces_w = 0;
  unsigned surfaces_h = 0;
  int surfaces_count = 0;
  std::vector<std::pair<int, unsigned>> buffers;   // (type, size)
  std::vector<Bytes> buffer_bytes;                 // 每次 CreateBuffer 的内容快照
  int begin_calls = 0;
  int render_calls = 0;
  int end_calls = 0;
  int sync_calls = 0;
  int destroy_buffer_calls = 0;
  bool fail_render = false;
  std::vector<std::uint8_t> image;
  VASurfaceID last_target = 0;
  VASurfaceID last_rendered_surface = 0;
};

FakeVa* g_va = nullptr;

int fake_create_config(void*, int profile, int entrypoint, void*, int, std::uint32_t* out) {
  if (g_va != nullptr) {
    g_va->calls.push_back("vaCreateConfig");
    g_va->profile = profile;
    g_va->entrypoint = entrypoint;
  }
  *out = 1;
  return 0;
}
int fake_create_surfaces(void*, int format, unsigned w, unsigned h, VASurfaceID* ids, int count, void*, int) {
  if (g_va != nullptr) {
    g_va->calls.push_back("vaCreateSurfaces");
    g_va->surfaces_w = w;
    g_va->surfaces_h = h;
    g_va->surfaces_count = count;
  }
  (void)format;
  for (int i = 0; i < count; ++i) ids[i] = static_cast<VASurfaceID>(100 + i);
  return 0;
}
int fake_create_context(void*, std::uint32_t, int, int, int, VASurfaceID*, int, std::uint32_t* out) {
  if (g_va != nullptr) g_va->calls.push_back("vaCreateContext");
  *out = 7;
  return 0;
}
int fake_create_buffer(void*, std::uint32_t, int type, unsigned size, unsigned, void* data,
                       std::uint32_t* out) {
  if (g_va != nullptr) {
    g_va->calls.push_back("vaCreateBuffer");
    g_va->buffers.emplace_back(type, size);
    Bytes snapshot(static_cast<const std::uint8_t*>(data),
                   static_cast<const std::uint8_t*>(data) + size);
    g_va->buffer_bytes.push_back(std::move(snapshot));
  }
  *out = static_cast<std::uint32_t>(1000 + (g_va != nullptr ? g_va->buffers.size() : 0));
  return 0;
}
int fake_destroy_buffer(void*, std::uint32_t) {
  if (g_va != nullptr) g_va->destroy_buffer_calls += 1;
  return 0;
}
int fake_begin_picture(void*, std::uint32_t, VASurfaceID target) {
  if (g_va != nullptr) {
    g_va->calls.push_back("vaBeginPicture");
    g_va->begin_calls += 1;
    g_va->last_target = target;
  }
  return 0;
}
int fake_render_picture(void*, std::uint32_t, std::uint32_t*, int count) {
  if (g_va != nullptr) {
    g_va->calls.push_back("vaRenderPicture");
    g_va->render_calls += 1;
    g_va->last_rendered_surface = static_cast<VASurfaceID>(count);
    if (g_va->fail_render) return 3;   // 非 0 的 VAStatus
  }
  return 0;
}
int fake_end_picture(void*, std::uint32_t) {
  if (g_va != nullptr) {
    g_va->calls.push_back("vaEndPicture");
    g_va->end_calls += 1;
  }
  return 0;
}
int fake_sync_surface(void*, VASurfaceID) {
  if (g_va != nullptr) {
    g_va->calls.push_back("vaSyncSurface");
    g_va->sync_calls += 1;
  }
  return 0;
}
int fake_derive_image(void*, VASurfaceID, VaImage* image) {
  if (g_va != nullptr) g_va->calls.push_back("vaDeriveImage");
  std::memset(image, 0, sizeof(VaImage));
  image->image_id = 5;
  image->buf = 6;
  image->format.fourcc = hicar7::media::kFourccNV12;
  image->format.bits_per_pixel = 12;
  image->width = kWidth;
  image->height = kHeight;
  image->num_planes = 2;
  image->pitches[0] = kPitch;
  image->pitches[1] = kPitch;
  image->offsets[0] = 0;
  image->offsets[1] = kPitch * kHeight;
  image->data_size = kPitch * kHeight * 3 / 2;
  return 0;
}
int fake_map_buffer(void*, std::uint32_t, void** out) {
  if (g_va != nullptr) g_va->calls.push_back("vaMapBuffer");
  *out = g_va != nullptr ? g_va->image.data() : nullptr;
  return 0;
}
int fake_unmap_buffer(void*, std::uint32_t) {
  if (g_va != nullptr) g_va->calls.push_back("vaUnmapBuffer");
  return 0;
}
int fake_destroy_image(void*, std::uint32_t) {
  if (g_va != nullptr) g_va->calls.push_back("vaDestroyImage");
  return 0;
}
const char* fake_error_str(int status) {
  return status == 0 ? "success" : (status == 3 ? "fake render failure" : "fake error");
}

VaFunctionTable make_table() {
  VaFunctionTable t;
  t.vaCreateConfig = &fake_create_config;
  t.vaCreateSurfaces = &fake_create_surfaces;
  t.vaCreateContext = &fake_create_context;
  t.vaCreateBuffer = &fake_create_buffer;
  t.vaDestroyBuffer = &fake_destroy_buffer;
  t.vaBeginPicture = &fake_begin_picture;
  t.vaRenderPicture = &fake_render_picture;
  t.vaEndPicture = &fake_end_picture;
  t.vaSyncSurface = &fake_sync_surface;
  t.vaDeriveImage = &fake_derive_image;
  t.vaMapBuffer = &fake_map_buffer;
  t.vaUnmapBuffer = &fake_unmap_buffer;
  t.vaDestroyImage = &fake_destroy_image;
  t.vaErrorStr = &fake_error_str;
  t.vaInitialize = [](void*, int* major, int* minor) { *major = 1; *minor = 9900; return 0; };
  t.vaTerminate = [](void*) { return 0; };
  t.vaGetDisplayDRM = [](int) -> void* { return reinterpret_cast<void*>(0x55); };
  t.vaDestroyConfig = [](void*, std::uint32_t) { return 0; };
  t.vaDestroyContext = [](void*, std::uint32_t) { return 0; };
  t.vaDestroySurfaces = [](void*, VASurfaceID*, int) { return 0; };
  return t;
}

/* ── 构造码流：位写入器 → SPS/PPS/slice ── */
class BitWriter {
public:
  void bits(std::uint32_t value, int count) {
    for (int i = count - 1; i >= 0; --i) {
      piece_ = static_cast<std::uint8_t>(piece_ | (((value >> i) & 1u) << (7 - used_)));
      if (++used_ == 8) {
        bytes_.push_back(piece_);
        piece_ = 0;
        used_ = 0;
      }
    }
  }
  void flag(bool v) { bits(v ? 1u : 0u, 1); }
  void ue(std::uint32_t v) {
    const std::uint32_t value = v + 1;
    int n = 0;
    for (std::uint32_t t = value; t > 1; t >>= 1) ++n;
    bits(0, n);
    bits(value, n + 1);
  }
  void se(std::int32_t v) { ue(v <= 0 ? static_cast<std::uint32_t>(-v) * 2 : static_cast<std::uint32_t>(v) * 2 - 1); }
  Bytes finish() {
    flag(true);
    if (used_ != 0) bytes_.push_back(piece_);
    return bytes_;
  }

private:
  Bytes bytes_;
  std::uint8_t piece_ = 0;
  int used_ = 0;
};

Bytes make_sps(int chroma_format_idc = 1, int profile = 66) {
  BitWriter w;
  w.bits(static_cast<std::uint32_t>(profile), 8);
  w.bits(0, 8);
  w.bits(31, 8);
  w.ue(0);                        // sps_id
  if (profile == 100) {
    w.ue(static_cast<std::uint32_t>(chroma_format_idc));
    if (chroma_format_idc == 3) w.flag(false);   // separate_colour_plane_flag（规范要求，漏了就会错位）
    w.ue(0);
    w.ue(0);
    w.flag(false);
    w.flag(false);
  }
  w.ue(0);                        // log2_max_frame_num_minus4
  w.ue(0);                        // pic_order_cnt_type
  w.ue(0);                        // log2_max_pic_order_cnt_lsb_minus4
  w.ue(1);                        // num_ref_frames
  w.flag(false);                  // gaps_in_frame_num
  w.ue(kWidth / 16 - 1);
  w.ue(kHeight / 16 - 1);
  w.flag(true);                   // frame_mbs_only
  w.flag(true);                   // direct_8x8
  w.flag(false);                  // cropping
  Bytes rbsp = w.finish();
  Bytes nal{(3 << 5) | 7};
  nal.insert(nal.end(), rbsp.begin(), rbsp.end());
  return nal;
}

Bytes make_pps() {
  BitWriter w;
  w.ue(0);        // pps_id
  w.ue(0);        // sps_id
  w.flag(false);  // entropy_coding_mode
  w.flag(false);  // bottom_field_pic_order_present
  w.ue(0);        // num_slice_groups_minus1
  w.ue(0);        // num_ref_idx_l0_default_active_minus1
  w.ue(0);        // num_ref_idx_l1_default_active_minus1
  w.flag(false);  // weighted_pred
  w.bits(0, 2);   // weighted_bipred_idc
  w.se(0);        // pic_init_qp_minus26
  w.se(0);        // pic_init_qs_minus26
  w.se(0);        // chroma_qp_index_offset
  w.flag(false);  // deblocking_filter_control_present
  w.flag(false);  // constrained_intra_pred
  w.flag(false);  // redundant_pic_cnt_present
  Bytes rbsp = w.finish();
  Bytes nal{(3 << 5) | 8};
  nal.insert(nal.end(), rbsp.begin(), rbsp.end());
  return nal;
}

/** IDR slice：I 片（slice_type=2，ue 编码为 3），后面接几个假字节当 slice data。 */
Bytes make_idr_slice() {
  BitWriter w;
  w.ue(0);        // first_mb_in_slice
  w.ue(2);        // slice_type = I
  w.ue(0);        // pps_id
  w.bits(0, 4);   // frame_num (log2_max_frame_num = 4)
  w.ue(0);        // idr_pic_id
  w.bits(0, 4);   // pic_order_cnt_lsb
  w.se(0);        // slice_qp_delta
  Bytes rbsp = w.finish();
  Bytes nal{(3 << 5) | 5};   // IDR
  nal.insert(nal.end(), rbsp.begin(), rbsp.end());
  // 假 slice data（假表不解码，只是让长度非零）
  nal.push_back(0x9A);
  nal.push_back(0xBC);
  return nal;
}

/** P slice：slice_type=0。 */
Bytes make_p_slice() {
  BitWriter w;
  w.ue(0);
  w.ue(0);        // slice_type = P
  w.ue(0);
  w.bits(0, 4);   // frame_num
  w.bits(0, 4);   // poc_lsb
  w.flag(false);  // num_ref_idx_active_override_flag
  w.se(0);        // slice_qp_delta
  Bytes rbsp = w.finish();
  Bytes nal{(2 << 5) | 1};   // 非 IDR 参考帧
  nal.insert(nal.end(), rbsp.begin(), rbsp.end());
  nal.push_back(0x11);
  nal.push_back(0x22);
  return nal;
}

Bytes with_start_code(const Bytes& nal) {
  Bytes out{0x00, 0x00, 0x00, 0x01};
  out.insert(out.end(), nal.begin(), nal.end());
  return out;
}

Bytes make_access_unit(bool idr) {
  Bytes au = with_start_code(make_sps());
  const Bytes pps = with_start_code(make_pps());
  au.insert(au.end(), pps.begin(), pps.end());
  const Bytes slice = with_start_code(idr ? make_idr_slice() : make_p_slice());
  au.insert(au.end(), slice.begin(), slice.end());
  return au;
}

/** 造一张"能识别的"NV12 图像：Y[row*pitch+col] = (row+col)&0xFF，UV 全 0x80。 */
void fill_image(FakeVa& va) {
  va.image.assign(static_cast<std::size_t>(kPitch) * kHeight * 3 / 2, 0);
  for (unsigned row = 0; row < kHeight; ++row) {
    for (unsigned col = 0; col < kWidth; ++col) {
      va.image[static_cast<std::size_t>(row) * kPitch + col] =
          static_cast<std::uint8_t>((row + col) & 0xFF);
    }
  }
  std::memset(va.image.data() + static_cast<std::size_t>(kPitch) * kHeight, 0x80,
              static_cast<std::size_t>(kPitch) * kHeight / 2);
}

struct Fixture {
  FakeVa state;
  hicar7::media::VaApi api;

  explicit Fixture(bool fail_render = false) {
    g_va = &state;
    state.fail_render = fail_render;
    fill_image(state);
    api.use_table(make_table(), "fake-libva");
    api.initialize_display(0, nullptr);
  }
  ~Fixture() { g_va = nullptr; }
};

} // namespace

HICAR7_TEST(vaapi_decoder_initializes_and_decodes_one_idr_frame) {
  Fixture fixture;
  VaapiDecoder decoder(std::move(fixture.api));
  const Bytes au = make_access_unit(true);
  Bytes frame;
  CHECK_TRUE(decoder.decode(au, frame));
  CHECK_EQ(frame.size(), static_cast<std::size_t>(kWidth) * kHeight * 3 / 2);
  CHECK_TRUE(decoder.initialized());
  CHECK_TRUE(decoder.describe().find("128x96") != std::string::npos);

  const FakeVa& s = fixture.state;
  // 初始化序列
  CHECK_EQ(s.calls.size() > 0 ? s.calls[0] : std::string(), std::string("vaCreateConfig"));
  CHECK_EQ(s.profile, 5);            // VAProfileH264Baseline
  CHECK_EQ(s.entrypoint, 1);         // VAEntrypointVLD
  CHECK_EQ(s.surfaces_w, kWidth);
  CHECK_EQ(s.surfaces_h, kHeight);
  CHECK_TRUE(s.surfaces_count >= 2);
  // 每帧：1 个 picture + 1 个 slice param + 1 个 slice data
  CHECK_EQ(s.buffers.size(), std::size_t{3});
  CHECK_EQ(s.buffers[0].first, kBufferTypePictureParameter);
  CHECK_EQ(s.buffers[0].second, sizeof(hicar7::media::VaPictureParameterBufferH264));
  CHECK_EQ(s.buffers[1].first, kBufferTypeSliceParameter);
  CHECK_EQ(s.buffers[1].second, sizeof(hicar7::media::VaSliceParameterBufferH264));
  CHECK_EQ(s.buffers[2].first, kBufferTypeSliceData);
  CHECK_EQ(s.begin_calls, 1);
  CHECK_EQ(s.render_calls, 1);
  CHECK_EQ(s.end_calls, 1);
  CHECK_EQ(s.sync_calls, 1);
  CHECK_EQ(s.destroy_buffer_calls, 3);
}

HICAR7_TEST(vaapi_decoder_copies_nv12_by_pitch_not_by_width) {
  Fixture fixture;
  VaapiDecoder decoder(std::move(fixture.api));
  const Bytes au = make_access_unit(true);
  Bytes frame;
  CHECK_TRUE(decoder.decode(au, frame));

  // 第 0 行第 0 列
  CHECK_EQ(int(frame[0]), int(fixture.state.image[0]));
  // 第 1 行第 0 列：紧凑布局里在 width 处，源数据里在 pitch 处 —— 按 width 拷会拿错
  CHECK_EQ(int(frame[kWidth]), int(fixture.state.image[kPitch]));
  CHECK_EQ(int(frame[kWidth + 5]), int(fixture.state.image[kPitch + 5]));
  // 最后一行也要对
  const std::size_t last = static_cast<std::size_t>(kHeight - 1) * kWidth;
  CHECK_EQ(int(frame[last]), int(fixture.state.image[static_cast<std::size_t>(kHeight - 1) * kPitch]));
  // UV 平面：紧凑布局在 w*h 处，源里在 offsets[1]
  CHECK_EQ(int(frame[static_cast<std::size_t>(kWidth) * kHeight]),
           int(fixture.state.image[static_cast<std::size_t>(kPitch) * kHeight]));
}

HICAR7_TEST(vaapi_decoder_second_frame_references_the_first) {
  Fixture fixture;
  VaapiDecoder decoder(std::move(fixture.api));
  Bytes frame;
  CHECK_TRUE(decoder.decode(make_access_unit(true), frame));    // IDR → surface 100
  fixture.state.buffer_bytes.clear();
  fixture.state.buffers.clear();
  CHECK_TRUE(decoder.decode(make_access_unit(false), frame));   // P 帧 → surface 101，参考 100

  // 第二个 slice param 缓冲里 RefPicList0[0] 应当是上一帧的表面 id
  bool found_reference = false;
  for (const Bytes& snapshot : fixture.state.buffer_bytes) {
    if (snapshot.size() == sizeof(hicar7::media::VaSliceParameterBufferH264)) {
      hicar7::media::VaSliceParameterBufferH264 sp{};
      std::memcpy(&sp, snapshot.data(), sizeof(sp));
      if (sp.RefPicList0[0].picture_id == 100) found_reference = true;
    }
  }
  CHECK_TRUE(found_reference);
  CHECK_EQ(fixture.state.last_target, VASurfaceID{101});   // 表面池轮转
}

HICAR7_TEST(vaapi_decoder_reports_render_failure_with_status_text) {
  Fixture fixture(/*fail_render=*/true);
  VaapiDecoder decoder(std::move(fixture.api));
  Bytes frame;
  CHECK_TRUE(!decoder.decode(make_access_unit(true), frame));
  CHECK_TRUE(decoder.last_error().find("vaRenderPicture") != std::string::npos);
  CHECK_TRUE(decoder.last_error().find("fake render failure") != std::string::npos);
}

HICAR7_TEST(vaapi_decoder_rejects_unsupported_sps) {
  Fixture fixture;
  VaapiDecoder decoder(std::move(fixture.api));
  // 4:4:4（chroma_format_idc=3）的 high profile SPS —— 明确拒绝而不是硬解出垃圾
  Bytes au = with_start_code(make_sps(/*chroma_format_idc=*/3, /*profile=*/100));
  const Bytes pps = with_start_code(make_pps());
  au.insert(au.end(), pps.begin(), pps.end());
  const Bytes slice = with_start_code(make_idr_slice());
  au.insert(au.end(), slice.begin(), slice.end());

  Bytes frame;
  CHECK_TRUE(!decoder.decode(au, frame));
  CHECK_TRUE(decoder.last_error().find("不支持") != std::string::npos);
}

HICAR7_TEST(vaapi_decoder_rejects_input_without_sps) {
  Fixture fixture;
  VaapiDecoder decoder(std::move(fixture.api));
  Bytes au = with_start_code(make_idr_slice());   // 只有 slice
  Bytes frame;
  CHECK_TRUE(!decoder.decode(au, frame));
  CHECK_TRUE(decoder.last_error().find("SPS/PPS") != std::string::npos);
  CHECK_TRUE(!decoder.decode(Bytes{}, frame));
  CHECK_TRUE(decoder.last_error().find("为空") != std::string::npos);
}
