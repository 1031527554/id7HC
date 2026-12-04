// SPDX-License-Identifier: GPL-3.0-only
#include "media/vaapi_decoder.h"

#include <fcntl.h>
#include <unistd.h>

#include <cstring>
#include <utility>

#include "media/va_h264_types.h"

namespace hicar7::media {
namespace {

constexpr VASurfaceID kNoSurface = 0xFFFFFFFFu;

/** PPS 里解码器需要的字段（比 SPS 少，但 slice 头解析与参数缓冲都要）。 */
struct PpsInfo {
  int id = 0;
  int sps_id = 0;
  bool entropy_coding_mode = false;
  bool bottom_field_pic_order_present = false;
  int num_slice_groups_minus1 = 0;
  int num_ref_idx_l0_default_active_minus1 = 0;
  int num_ref_idx_l1_default_active_minus1 = 0;
  bool weighted_pred = false;
  int weighted_bipred_idc = 0;
  int pic_init_qp_minus26 = 0;
  int pic_init_qs_minus26 = 0;
  int chroma_qp_index_offset = 0;
  bool deblocking_filter_control_present = false;
  bool constrained_intra_pred = false;
  bool redundant_pic_cnt_present = false;
  bool transform_8x8_mode = false;
};

/** slice header 解析结果（我们支持的子集）。 */
struct SliceInfo {
  int first_mb_in_slice = 0;
  int slice_type = 0;                 // 0..9（5..9 = 对应的全部 slice）
  int pps_id = 0;
  int frame_num = 0;
  std::uint32_t idr_pic_id = 0;
  int pic_order_cnt_lsb = 0;
  int num_ref_idx_l0_active_minus1 = 0;
  int num_ref_idx_l1_active_minus1 = 0;
  int cabac_init_idc = 0;
  int slice_qp_delta = 0;
  int disable_deblocking_filter_idc = 0;
  int slice_alpha_c0_offset_div2 = 0;
  int slice_beta_offset_div2 = 0;
  std::size_t rbsp_bits_consumed = 0;  // 去 EPB 后的 RBSP 里 slice_header 占的位数
};

/** 解析 PPS（只取需要的字段；任何不认识的语法元素按规范跳过）。 */
bool parse_pps(const std::uint8_t* nal, std::size_t size, PpsInfo* out) {
  if (nal == nullptr || out == nullptr || size < 2) return false;
  if ((nal[0] & 0x1F) != 8) return false;
  common::Bytes rbsp;
  if (!remove_emulation_prevention(nal + 1, size - 1, &rbsp)) return false;
  BitReader reader(rbsp.data(), rbsp.size());
  PpsInfo pps;
  std::uint32_t v = 0;
  if (!reader.read_ue(&v)) return false;
  pps.id = static_cast<int>(v);
  if (!reader.read_ue(&v)) return false;
  pps.sps_id = static_cast<int>(v);
  bool flag = false;
  if (!reader.read_flag(&flag)) return false;
  pps.entropy_coding_mode = flag;
  if (!reader.read_flag(&flag)) return false;
  pps.bottom_field_pic_order_present = flag;
  if (!reader.read_ue(&v)) return false;
  pps.num_slice_groups_minus1 = static_cast<int>(v);
  if (pps.num_slice_groups_minus1 != 0) return false;   // 不支持 FMO
  if (!reader.read_ue(&v)) return false;                // num_ref_idx_l0_default_active_minus1
  pps.num_ref_idx_l0_default_active_minus1 = static_cast<int>(v);
  if (!reader.read_ue(&v)) return false;
  pps.num_ref_idx_l1_default_active_minus1 = static_cast<int>(v);
  if (!reader.read_flag(&flag)) return false;
  pps.weighted_pred = flag;
  if (!reader.read_bits(2, &v)) return false;
  pps.weighted_bipred_idc = static_cast<int>(v);
  std::int32_t se = 0;
  if (!reader.read_se(&se)) return false;
  pps.pic_init_qp_minus26 = se;
  if (!reader.read_se(&se)) return false;
  pps.pic_init_qs_minus26 = se;
  if (!reader.read_se(&se)) return false;
  pps.chroma_qp_index_offset = se;
  if (!reader.read_flag(&flag)) return false;
  pps.deblocking_filter_control_present = flag;
  if (!reader.read_flag(&flag)) return false;
  pps.constrained_intra_pred = flag;
  if (!reader.read_flag(&flag)) return false;
  pps.redundant_pic_cnt_present = flag;
  *out = pps;
  return true;
}

/** 解析 slice header（支持的子集）。**必须把 slice_header 读完**，否则 slice_data_bit_offset 会错、
    驱动会从错的位置开始解析——所以这里把规范里该读的都读了（不支持的组合明确失败）。 */
bool parse_slice_header(const std::uint8_t* nal, std::size_t size, const SpsInfo& sps,
                        const PpsInfo& pps, SliceInfo* out, std::string* why) {
  if (nal == nullptr || out == nullptr || size < 2) return false;
  common::Bytes rbsp;
  if (!remove_emulation_prevention(nal + 1, size - 1, &rbsp)) {
    if (why != nullptr) *why = "slice 的防竞争字节非法";
    return false;
  }
  BitReader reader(rbsp.data(), rbsp.size());
  SliceInfo info;
  info.num_ref_idx_l0_active_minus1 = pps.num_ref_idx_l0_default_active_minus1;
  info.num_ref_idx_l1_active_minus1 = pps.num_ref_idx_l1_default_active_minus1;
  std::uint32_t v = 0;
  if (!reader.read_ue(&v)) return false;
  info.first_mb_in_slice = static_cast<int>(v);
  if (!reader.read_ue(&v)) return false;
  info.slice_type = static_cast<int>(v);
  if (info.slice_type > 9) {
    if (why != nullptr) *why = "slice_type 越界";
    return false;
  }
  if (!reader.read_ue(&v)) return false;
  info.pps_id = static_cast<int>(v);
  if (!reader.read_bits(sps.log2_max_frame_num, &v)) return false;
  info.frame_num = static_cast<int>(v);
  if (!sps.frame_mbs_only) {
    bool field_pic = false;
    if (!reader.read_flag(&field_pic)) return false;
    if (field_pic) {
      if (why != nullptr) *why = "不支持场编码";
      return false;
    }
  }
  const bool is_idr = (nal[0] & 0x1F) == 5;
  if (is_idr) {
    if (!reader.read_ue(&info.idr_pic_id)) return false;
  }
  if (sps.pic_order_cnt_type == 0) {
    if (!reader.read_bits(sps.log2_max_pic_order_cnt_lsb, &v)) return false;
    info.pic_order_cnt_lsb = static_cast<int>(v);
  } else if (sps.pic_order_cnt_type == 1 && !sps.delta_pic_order_always_zero) {
    std::int32_t se = 0;
    if (!reader.read_se(&se)) return false;
  }

  const int type_mod = info.slice_type % 5;   // 0=P 1=B 2=I 3=SP 4=SI
  const bool is_p = type_mod == 0;
  const bool is_b = type_mod == 1;
  const bool is_i = type_mod == 2;
  const bool is_sp = type_mod == 3;
  const bool is_si = type_mod == 4;
  if (is_p || is_b || is_sp) {
    bool override_flag = false;
    if (!reader.read_flag(&override_flag)) return false;
    if (override_flag) {
      if (!reader.read_ue(&v)) return false;
      info.num_ref_idx_l0_active_minus1 = static_cast<int>(v);
      if (is_b) {
        if (!reader.read_ue(&v)) return false;
        info.num_ref_idx_l1_active_minus1 = static_cast<int>(v);
      }
    }
  }
  if (pps.entropy_coding_mode && !is_i && !is_si) {
    if (!reader.read_ue(&v)) return false;
    info.cabac_init_idc = static_cast<int>(v);
  }
  std::int32_t se = 0;
  if (!reader.read_se(&se)) return false;
  info.slice_qp_delta = se;
  if (pps.deblocking_filter_control_present) {
    if (!reader.read_ue(&v)) return false;
    info.disable_deblocking_filter_idc = static_cast<int>(v);
    if (info.disable_deblocking_filter_idc != 1) {
      if (!reader.read_se(&se)) return false;
      info.slice_alpha_c0_offset_div2 = se;
      if (!reader.read_se(&se)) return false;
      info.slice_beta_offset_div2 = se;
    }
  } else {
    /* 规范 §7.4.3：没有该标志时 disable_deblocking_filter_idc 推断为 1 */
    info.disable_deblocking_filter_idc = 1;
  }

  /* 去 EPB 后的 RBSP 里 slice_header 占了多少位（+ NAL 头 1 字节 = slice_data_bit_offset） */
  info.rbsp_bits_consumed = rbsp.size() * 8 - reader.bits_left();
  *out = info;
  (void)is_p;
  return true;
}

} // namespace

struct VaapiDecoder::Impl {
  VaapiDecoderConfig config;
  SpsInfo sps{};
  PpsInfo pps{};
  bool have_sps = false;
  bool have_pps = false;
  VAConfigID config_id = 0;
  VAContextID context_id = 0;
  bool config_created = false;
  bool context_created = false;
  std::vector<VASurfaceID> surfaces;
  std::size_t next_surface = 0;
  VASurfaceID last_reference = kNoSurface;
  std::uint32_t frame_idx = 0;
  bool first_slice_of_picture_done = false;
};

std::unique_ptr<VaapiDecoder> VaapiDecoder::create(const VaapiDecoderConfig& config,
                                                  std::string* error) {
  VaApi api;
  if (!api.load(error, config.va_library, config.va_drm_library)) return nullptr;
  if (config.drm_fd < 0) {
    if (error != nullptr) *error = "缺少 DRM 设备 fd（应打开 /dev/dri/renderD128）";
    return nullptr;
  }
  if (!api.initialize_display(config.drm_fd, error)) return nullptr;
  auto decoder = std::make_unique<VaapiDecoder>(std::move(api));
  decoder->impl_->config = config;
  return decoder;
}

VaapiDecoder::VaapiDecoder(VaApi api) : impl_(std::make_unique<Impl>()), api_(std::move(api)) {}

VaapiDecoder::~VaapiDecoder() {
  const VaFunctionTable& t = api_.table();
  if (impl_->context_created && t.vaDestroyContext != nullptr) t.vaDestroyContext(api_.display(), impl_->context_id);
  if (!impl_->surfaces.empty() && t.vaDestroySurfaces != nullptr) {
    t.vaDestroySurfaces(api_.display(), impl_->surfaces.data(), static_cast<int>(impl_->surfaces.size()));
  }
  if (impl_->config_created && t.vaDestroyConfig != nullptr) t.vaDestroyConfig(api_.display(), impl_->config_id);
}

std::string VaapiDecoder::describe() const {
  std::string text = "VA-API H.264 (" + api_.label() + ")";
  if (impl_->have_sps) {
    text += " " + std::to_string(impl_->sps.width) + "x" + std::to_string(impl_->sps.height);
  }
  return text;
}

bool VaapiDecoder::decode(const common::Bytes& access_unit, common::Bytes& out_frame) {
  last_error_.clear();
  const VaFunctionTable& table = api_.table();
  if (!api_.loaded() || !api_.initialized()) {
    last_error_ = "VA-API 未就绪";
    return false;
  }
  if (access_unit.empty()) {
    last_error_ = "访问单元为空";
    return false;
  }

  const std::vector<NalUnit> units = split_annexb(access_unit.data(), access_unit.size());
  if (units.empty()) {
    last_error_ = "访问单元里没有 Annex-B NAL";
    return false;
  }

  /* 1) 先消化 SPS/PPS（可能和 slice 在同一个 AU 里） */
  std::vector<NalUnit> slices;
  for (const NalUnit& unit : units) {
    const std::uint8_t* nal = access_unit.data() + unit.offset;
    if (nal_is_sps(unit)) {
      SpsInfo info;
      if (!parse_sps(nal, unit.size, &info)) {
        last_error_ = "SPS 解析失败";
        return false;
      }
      if (info.chroma_format_idc != 1 || info.bit_depth_luma != 8 || info.bit_depth_chroma != 8 ||
          info.separate_colour_plane || info.has_scaling_matrix || !info.frame_mbs_only) {
        last_error_ = "不支持的 SPS（只支持 4:2:0 / 8bit / 帧编码 / 无 scaling list）";
        return false;
      }
      impl_->sps = info;
      impl_->have_sps = true;
    } else if (nal_is_pps(unit)) {
      PpsInfo pps;
      if (!parse_pps(nal, unit.size, &pps)) {
        last_error_ = "PPS 解析失败（或用了不支持的 FMO）";
        return false;
      }
      if (pps.weighted_pred) {
        last_error_ = "不支持加权预测（weighted_pred=1）";
        return false;
      }
      impl_->pps = pps;
      impl_->have_pps = true;
    } else if (nal_is_slice(unit)) {
      slices.push_back(unit);
    }
  }

  if (!impl_->have_sps || !impl_->have_pps) {
    last_error_ = "还没有可用的 SPS/PPS";
    return false;
  }
  if (slices.empty()) {
    last_error_ = "访问单元里没有 slice";
    return false;
  }

  const SpsInfo& sps = impl_->sps;
  const std::uint32_t width = static_cast<std::uint32_t>(sps.width);
  const std::uint32_t height = static_cast<std::uint32_t>(sps.height);

  /* 2) 首次（或尺寸变化）建立 config / surface / context */
  const int profile = sps.profile_idc == 66   ? kProfileH264Baseline
                      : sps.profile_idc == 77 ? kProfileH264Main
                      : sps.profile_idc == 100 ? kProfileH264High
                                               : -1;
  if (profile < 0) {
    last_error_ = "不支持的 H.264 profile（idc=" + std::to_string(sps.profile_idc) + "）";
    return false;
  }
  if (!impl_->config_created) {
    VAConfigID config_id = 0;
    VAStatus status = table.vaCreateConfig(api_.display(), profile, kEntrypointVLD, nullptr, 0, &config_id);
    if (status != kVaStatusSuccess) {
      last_error_ = "vaCreateConfig 失败：" + api_.status_text(status);
      return false;
    }
    impl_->config_id = config_id;
    impl_->config_created = true;

    const std::uint32_t count = impl_->config.surface_count < 2 ? 2 : impl_->config.surface_count;
    impl_->surfaces.assign(count, 0);
    status = table.vaCreateSurfaces(api_.display(), static_cast<int>(kFourccNV12), width, height,
                                    impl_->surfaces.data(), static_cast<int>(count), nullptr, 0);
    if (status != kVaStatusSuccess) {
      last_error_ = "vaCreateSurfaces 失败：" + api_.status_text(status);
      return false;
    }
    VAContextID context_id = 0;
    status = table.vaCreateContext(api_.display(), impl_->config_id, static_cast<int>(width),
                                   static_cast<int>(height), 0, impl_->surfaces.data(),
                                   static_cast<int>(count), &context_id);
    if (status != kVaStatusSuccess) {
      last_error_ = "vaCreateContext 失败：" + api_.status_text(status);
      return false;
    }
    impl_->context_id = context_id;
    impl_->context_created = true;
    context_created_ = true;
  }

  const VASurfaceID target = impl_->surfaces[impl_->next_surface];
  impl_->next_surface = (impl_->next_surface + 1) % impl_->surfaces.size();

  /* 3) 填参数缓冲并解码 */
  VaPictureParameterBufferH264 picture{};
  picture.CurrPic.picture_id = target;
  picture.CurrPic.frame_idx = impl_->frame_idx;
  picture.CurrPic.flags = kPictureFlagShortTermReference;
  picture.ReferenceFrames[0].picture_id = impl_->last_reference;
  picture.ReferenceFrames[0].flags = impl_->last_reference == kNoSurface ? kPictureFlagInvalid
                                                                        : kPictureFlagShortTermReference;
  for (int i = 1; i < 16; ++i) picture.ReferenceFrames[i].flags = kPictureFlagInvalid;
  picture.picture_width_in_mbs_minus1 = static_cast<std::uint16_t>(width / 16 - 1);
  picture.picture_height_in_mbs_minus1 = static_cast<std::uint16_t>(height / 16 - 1);
  picture.bit_depth_luma_minus8 = static_cast<std::uint8_t>(sps.bit_depth_luma - 8);
  picture.bit_depth_chroma_minus8 = static_cast<std::uint8_t>(sps.bit_depth_chroma - 8);
  picture.num_ref_frames = static_cast<std::uint8_t>(sps.num_ref_frames);
  picture.seq_fields.bits.chroma_format_idc = 1;
  picture.seq_fields.bits.frame_mbs_only_flag = 1;
  picture.seq_fields.bits.direct_8x8_inference_flag = 1;
  picture.seq_fields.bits.log2_max_frame_num_minus4 = static_cast<std::uint32_t>(sps.log2_max_frame_num - 4);
  picture.seq_fields.bits.pic_order_cnt_type = static_cast<std::uint32_t>(sps.pic_order_cnt_type);
  picture.seq_fields.bits.log2_max_pic_order_cnt_lsb_minus4 =
      static_cast<std::uint32_t>(sps.log2_max_pic_order_cnt_lsb - 4);
  picture.pic_fields.bits.entropy_coding_mode_flag = impl_->pps.entropy_coding_mode ? 1 : 0;
  picture.pic_fields.bits.weighted_pred_flag = 0;
  picture.pic_fields.bits.transform_8x8_mode_flag = impl_->pps.transform_8x8_mode ? 1 : 0;
  picture.pic_fields.bits.constrained_intra_pred_flag = impl_->pps.constrained_intra_pred ? 1 : 0;
  picture.pic_fields.bits.deblocking_filter_control_present_flag =
      impl_->pps.deblocking_filter_control_present ? 1 : 0;
  picture.pic_fields.bits.reference_pic_flag = 1;
  picture.frame_num = 0;

  VABufferID picture_buffer = 0;
  VAStatus status = table.vaCreateBuffer(api_.display(), impl_->context_id, kBufferTypePictureParameter,
                                         sizeof(picture), 1, &picture, &picture_buffer);
  if (status != kVaStatusSuccess) {
    last_error_ = "vaCreateBuffer(picture) 失败：" + api_.status_text(status);
    return false;
  }

  std::vector<VABufferID> buffers{picture_buffer};
  bool ok = true;
  for (const NalUnit& unit : slices) {
    const std::uint8_t* nal = access_unit.data() + unit.offset;
    SliceInfo slice;
    std::string why;
    if (!parse_slice_header(nal, unit.size, sps, impl_->pps, &slice, &why)) {
      last_error_ = "slice 头解析失败：" + (why.empty() ? std::string("格式不支持") : why);
      ok = false;
      break;
    }
    VaSliceParameterBufferH264 sp{};
    sp.slice_data_size = static_cast<std::uint32_t>(unit.size);
    sp.slice_data_offset = 0;
    sp.slice_data_flag = kSliceDataFlagAll;
    sp.slice_data_bit_offset = static_cast<std::uint16_t>(8 + slice.rbsp_bits_consumed);
    sp.first_mb_in_slice = static_cast<std::uint16_t>(slice.first_mb_in_slice);
    sp.slice_type = static_cast<std::uint8_t>(slice.slice_type % 5);
    sp.num_ref_idx_l0_active_minus1 = static_cast<std::uint8_t>(slice.num_ref_idx_l0_active_minus1);
    sp.num_ref_idx_l1_active_minus1 = static_cast<std::uint8_t>(slice.num_ref_idx_l1_active_minus1);
    sp.cabac_init_idc = static_cast<std::uint8_t>(slice.cabac_init_idc);
    sp.slice_qp_delta = static_cast<std::int8_t>(slice.slice_qp_delta);
    sp.disable_deblocking_filter_idc = static_cast<std::uint8_t>(slice.disable_deblocking_filter_idc);
    sp.slice_alpha_c0_offset_div2 = static_cast<std::int8_t>(slice.slice_alpha_c0_offset_div2);
    sp.slice_beta_offset_div2 = static_cast<std::int8_t>(slice.slice_beta_offset_div2);
    for (int i = 0; i < 32; ++i) sp.RefPicList0[i].flags = kPictureFlagInvalid;
    for (int i = 0; i < 32; ++i) sp.RefPicList1[i].flags = kPictureFlagInvalid;
    if (impl_->last_reference != kNoSurface) {
      sp.RefPicList0[0].picture_id = impl_->last_reference;
      sp.RefPicList0[0].flags = kPictureFlagShortTermReference;
    }

    VABufferID slice_param = 0;
    status = table.vaCreateBuffer(api_.display(), impl_->context_id, kBufferTypeSliceParameter,
                                  sizeof(sp), 1, &sp, &slice_param);
    if (status != kVaStatusSuccess) {
      last_error_ = "vaCreateBuffer(slice) 失败：" + api_.status_text(status);
      ok = false;
      break;
    }
    VABufferID slice_data = 0;
    status = table.vaCreateBuffer(api_.display(), impl_->context_id, kBufferTypeSliceData,
                                  static_cast<unsigned int>(unit.size), 1,
                                  const_cast<std::uint8_t*>(nal), &slice_data);
    if (status != kVaStatusSuccess) {
      last_error_ = "vaCreateBuffer(slice data) 失败：" + api_.status_text(status);
      table.vaDestroyBuffer(api_.display(), slice_param);
      ok = false;
      break;
    }
    buffers.push_back(slice_param);
    buffers.push_back(slice_data);
  }

  if (ok) {
    status = table.vaBeginPicture(api_.display(), impl_->context_id, target);
    if (status != kVaStatusSuccess) {
      last_error_ = "vaBeginPicture 失败：" + api_.status_text(status);
      ok = false;
    }
  }
  if (ok) {
    status = table.vaRenderPicture(api_.display(), impl_->context_id, buffers.data(),
                                   static_cast<int>(buffers.size()));
    if (status != kVaStatusSuccess) {
      last_error_ = "vaRenderPicture 失败：" + api_.status_text(status);
      ok = false;
    }
  }
  if (ok) {
    status = table.vaEndPicture(api_.display(), impl_->context_id);
    if (status != kVaStatusSuccess) {
      last_error_ = "vaEndPicture 失败：" + api_.status_text(status);
      ok = false;
    }
  }
  for (VABufferID buffer : buffers) table.vaDestroyBuffer(api_.display(), buffer);
  if (!ok) return false;

  status = table.vaSyncSurface(api_.display(), target);
  if (status != kVaStatusSuccess) {
    last_error_ = "vaSyncSurface 失败：" + api_.status_text(status);
    return false;
  }

  /* 4) 读回 NV12：按 pitch 逐行拷成紧凑布局 */
  VaImage image{};
  status = table.vaDeriveImage(api_.display(), target, &image);
  if (status != kVaStatusSuccess) {
    last_error_ = "vaDeriveImage 失败：" + api_.status_text(status);
    return false;
  }
  if (image.format.fourcc != kFourccNV12 && image.format.fourcc != va_fourcc('N', 'V', '1', '2')) {
    last_error_ = "读回的图像不是 NV12（fourcc=0x" + std::to_string(image.format.fourcc) + "）";
    table.vaDestroyImage(api_.display(), image.image_id);
    return false;
  }
  void* mapped = nullptr;
  status = table.vaMapBuffer(api_.display(), image.buf, &mapped);
  if (status != kVaStatusSuccess || mapped == nullptr) {
    last_error_ = "vaMapBuffer 失败：" + api_.status_text(status);
    table.vaDestroyImage(api_.display(), image.image_id);
    return false;
  }

  const std::uint8_t* base = static_cast<const std::uint8_t*>(mapped);
  /* 边界校验：驱动给的 pitch/offset 必须真能容纳我们要拷的每一行，否则宁可失败也不越界读 */
  if (image.num_planes < 2 || image.pitches[0] < width || image.pitches[1] < width ||
      height % 2 != 0) {
    last_error_ = "读回的 NV12 布局不可用（plane 数/pitch/高度）";
    table.vaUnmapBuffer(api_.display(), image.buf);
    table.vaDestroyImage(api_.display(), image.image_id);
    return false;
  }
  const std::size_t y_span = static_cast<std::size_t>(height - 1) * image.pitches[0] + width;
  const std::size_t uv_span = static_cast<std::size_t>(height / 2 - 1) * image.pitches[1] + width;
  if (static_cast<std::size_t>(image.offsets[0]) + y_span > image.data_size ||
      static_cast<std::size_t>(image.offsets[1]) + uv_span > image.data_size) {
    last_error_ = "读回的 NV12 数据范围超出缓冲（data_size 不足）";
    table.vaUnmapBuffer(api_.display(), image.buf);
    table.vaDestroyImage(api_.display(), image.image_id);
    return false;
  }

  const std::size_t y_size = static_cast<std::size_t>(width) * height;
  out_frame.assign(y_size + y_size / 2, 0);
  const std::uint32_t y_pitch = image.pitches[0];
  for (std::uint32_t row = 0; row < height; ++row) {
    std::memcpy(out_frame.data() + static_cast<std::size_t>(row) * width,
                base + image.offsets[0] + static_cast<std::size_t>(row) * y_pitch, width);
  }
  const std::uint32_t uv_pitch = image.pitches[1];
  const std::size_t uv_offset = y_size;
  for (std::uint32_t row = 0; row < height / 2; ++row) {
    std::memcpy(out_frame.data() + uv_offset + static_cast<std::size_t>(row) * width,
                base + image.offsets[1] + static_cast<std::size_t>(row) * uv_pitch, width);
  }

  table.vaUnmapBuffer(api_.display(), image.buf);
  table.vaDestroyImage(api_.display(), image.image_id);

  impl_->last_reference = target;
  impl_->frame_idx += 1;
  return true;
}

} // namespace hicar7::media
