// SPDX-License-Identifier: GPL-3.0-only
// VA-API 的 H.264 解码结构体（**超集布局**）。
//
// 权威来源：上游 vaapi/libva 的 `va/va.h`（master 已把 H.264 解码结构体并入该文件；MIT）。
// 车机是 `libva.so.1`（1.x ABI 世代），新版给部分结构体加了 `va_reserved[VA_PADDING_*]`：
// **这里保留新版的所有填充字段**（超集）——结构体比驱动需要的更大是安全的，更小会被读越界。
//
// 字段顺序严格照抄，不重排、不省略：ABI 由声明决定，同样的字段同样的顺序 = 同样的布局。
#pragma once

#include <cstdint>

#include "media/va_api.h"

namespace hicar7::media {

constexpr int kVaPaddingLow = 4;
constexpr int kVaPaddingMedium = 8;

struct VaPictureH264 {
  VASurfaceID picture_id = 0;
  std::uint32_t frame_idx = 0;
  std::uint32_t flags = 0;
  std::int32_t TopFieldOrderCnt = 0;
  std::int32_t BottomFieldOrderCnt = 0;
  std::uint32_t va_reserved[kVaPaddingLow] = {0};
};

/** VA_PICTURE_H264 的 flags 位（va.h） */
constexpr std::uint32_t kPictureFlagInvalid = 0x01;
constexpr std::uint32_t kPictureFlagShortTermReference = 0x02;
constexpr std::uint32_t kPictureFlagLongTermReference = 0x04;

struct VaPictureParameterBufferH264 {
  VaPictureH264 CurrPic{};
  VaPictureH264 ReferenceFrames[16]{};
  std::uint16_t picture_width_in_mbs_minus1 = 0;
  std::uint16_t picture_height_in_mbs_minus1 = 0;
  std::uint8_t bit_depth_luma_minus8 = 0;
  std::uint8_t bit_depth_chroma_minus8 = 0;
  std::uint8_t num_ref_frames = 0;
  union {
    struct {
      std::uint32_t chroma_format_idc : 2;
      std::uint32_t residual_colour_transform_flag : 1;
      std::uint32_t gaps_in_frame_num_value_allowed_flag : 1;
      std::uint32_t frame_mbs_only_flag : 1;
      std::uint32_t mb_adaptive_frame_field_flag : 1;
      std::uint32_t direct_8x8_inference_flag : 1;
      std::uint32_t MinLumaBiPredSize8x8 : 1;
      std::uint32_t log2_max_frame_num_minus4 : 4;
      std::uint32_t pic_order_cnt_type : 2;
      std::uint32_t log2_max_pic_order_cnt_lsb_minus4 : 4;
      std::uint32_t delta_pic_order_always_zero_flag : 1;
    } bits;
    std::uint32_t value;
  } seq_fields{};
  std::uint8_t num_slice_groups_minus1 = 0;   // FMO 不支持，恒为 0
  std::uint8_t slice_group_map_type = 0;
  std::uint16_t slice_group_change_rate_minus1 = 0;
  std::int8_t pic_init_qp_minus26 = 0;
  std::int8_t pic_init_qs_minus26 = 0;
  std::int8_t chroma_qp_index_offset = 0;
  std::int8_t second_chroma_qp_index_offset = 0;
  union {
    struct {
      std::uint32_t entropy_coding_mode_flag : 1;
      std::uint32_t weighted_pred_flag : 1;
      std::uint32_t weighted_bipred_idc : 2;
      std::uint32_t transform_8x8_mode_flag : 1;
      std::uint32_t field_pic_flag : 1;
      std::uint32_t constrained_intra_pred_flag : 1;
      std::uint32_t pic_order_present_flag : 1;
      std::uint32_t deblocking_filter_control_present_flag : 1;
      std::uint32_t redundant_pic_cnt_present_flag : 1;
      std::uint32_t reference_pic_flag : 1;
    } bits;
    std::uint32_t value;
  } pic_fields{};
  std::uint16_t frame_num = 0;
  std::uint32_t va_reserved[kVaPaddingMedium] = {0};
};

struct VaSliceParameterBufferH264 {
  std::uint32_t slice_data_size = 0;
  std::uint32_t slice_data_offset = 0;
  std::uint32_t slice_data_flag = 0;
  std::uint16_t slice_data_bit_offset = 0;
  std::uint16_t first_mb_in_slice = 0;
  std::uint8_t slice_type = 0;
  std::uint8_t direct_spatial_mv_pred_flag = 0;
  std::uint8_t num_ref_idx_l0_active_minus1 = 0;
  std::uint8_t num_ref_idx_l1_active_minus1 = 0;
  std::uint8_t cabac_init_idc = 0;
  std::int8_t slice_qp_delta = 0;
  std::uint8_t disable_deblocking_filter_idc = 0;
  std::int8_t slice_alpha_c0_offset_div2 = 0;
  std::int8_t slice_beta_offset_div2 = 0;
  VaPictureH264 RefPicList0[32]{};
  VaPictureH264 RefPicList1[32]{};
  std::uint8_t luma_log2_weight_denom = 0;
  std::uint8_t chroma_log2_weight_denom = 0;
  std::uint8_t luma_weight_l0_flag = 0;
  std::int16_t luma_weight_l0[32] = {0};
  std::int16_t luma_offset_l0[32] = {0};
  std::uint8_t chroma_weight_l0_flag = 0;
  std::int16_t chroma_weight_l0[32][2] = {{0, 0}};
  std::int16_t chroma_offset_l0[32][2] = {{0, 0}};
  std::uint8_t luma_weight_l1_flag = 0;
  std::int16_t luma_weight_l1[32] = {0};
  std::int16_t luma_offset_l1[32] = {0};
  std::uint8_t chroma_weight_l1_flag = 0;
  std::int16_t chroma_weight_l1[32][2] = {{0, 0}};
  std::int16_t chroma_offset_l1[32][2] = {{0, 0}};
  std::uint32_t va_reserved[kVaPaddingLow] = {0};
};

/** VA_SLICE_DATA_FLAG_ALL = 0：整个 slice 数据都在这一块缓冲里。 */
constexpr std::uint32_t kSliceDataFlagAll = 0;

} // namespace hicar7::media
