// SPDX-License-Identifier: GPL-3.0-only
// H.264 Annex-B 解析：切 NAL、去防竞争字节、读 SPS。
//
// 为什么自己写：车机侧虽然有硬解（VA-API + Intel iHD），但**没有 libva 的开发头文件**，
// 交叉编译环境也没有；而 VA-API 的 `VAPictureParameterBufferH264` 需要 SPS 里的一大堆字段
// （profile/level/帧尺寸/参考帧数/log2_max_frame_num/poc 类型/裁剪…），所以这层解析必须自备。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "common/bytes.h"

namespace hicar7::media {

/** 一个 NAL 单元在原始缓冲里的位置（含起始码之后的头字节）。 */
struct NalUnit {
  std::size_t offset = 0;              // 指向 NAL 头字节（不含起始码）
  std::size_t size = 0;                // NAL 字节数（含头字节）
  std::uint8_t type = 0;               // nal_unit_type（低 5 位）
  std::uint8_t ref_idc = 0;            // nal_ref_idc（高 2 位）
};

/** 把 Annex-B 字节流切成 NAL 单元。容忍 3 字节/4 字节起始码与前导零。 */
std::vector<NalUnit> split_annexb(const std::uint8_t* data, std::size_t size);

/** 该 NAL 是不是 SPS/PPS/IDR（解码器要按顺序喂给 VA-API）。 */
inline bool nal_is_sps(const NalUnit& nal) { return nal.type == 7; }
inline bool nal_is_pps(const NalUnit& nal) { return nal.type == 8; }
inline bool nal_is_idr(const NalUnit& nal) { return nal.type == 5; }
inline bool nal_is_slice(const NalUnit& nal) { return nal.type == 1 || nal.type == 5; }
inline bool nal_is_sei(const NalUnit& nal) { return nal.type == 6; }

/** 去掉防竞争字节（00 00 03 → 00 00）。失败（非法序列）返回 false。 */
bool remove_emulation_prevention(const std::uint8_t* data, std::size_t size, common::Bytes* out);

/** 位读取器（大端，H.264 的 all-ones 前缀）。越界即失败，不抛异常。 */
class BitReader {
public:
  BitReader(const std::uint8_t* data, std::size_t size) : data_(data), size_(size) {}

  bool read_bits(int count, std::uint32_t* out);   // count ≤ 32
  bool read_flag(bool* out);
  bool read_ue(std::uint32_t* out);                // 无符号指数哥伦布
  bool read_se(std::int32_t* out);                 // 有符号指数哥伦布
  bool skip_bits(std::size_t count);
  std::size_t bits_left() const { return size_ * 8 - bit_; }

private:
  const std::uint8_t* data_;
  std::size_t size_;
  std::size_t bit_ = 0;
};

/** SPS 里解码器需要的字段（VA-API 的 picture 参数缓冲要用）。 */
struct SpsInfo {
  int profile_idc = 0;
  int level_idc = 0;
  int constraint_flags = 0;
  int seq_parameter_set_id = 0;
  int chroma_format_idc = 1;      // 默认 4:2:0
  int bit_depth_luma = 8;
  int bit_depth_chroma = 8;
  int log2_max_frame_num = 4;     // = log2_max_frame_num_minus4 + 4
  int pic_order_cnt_type = 0;
  int log2_max_pic_order_cnt_lsb = 4;
  bool delta_pic_order_always_zero = false;
  std::int32_t offset_for_non_ref_pic = 0;
  std::int32_t offset_for_top_to_bottom_field = 0;
  int num_ref_frames = 1;
  bool frame_mbs_only = true;
  bool mb_adaptive_frame_field = false;
  bool separate_colour_plane = false;
  int width = 0;                  // 已含裁剪
  int height = 0;                 // 已含裁剪（按帧计）
  int crop_left = 0, crop_right = 0, crop_top = 0, crop_bottom = 0;
  bool has_scaling_matrix = false;
  int pps_id_seen = -1;           // 最近一次 PPS 的 pic_parameter_set_id（-1 = 没见过）

  /** NV12 帧字节数（4:2:0） */
  std::size_t nv12_bytes() const {
    return static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3 / 2;
  }
};

/** 解析一个 SPS NAL（传入去掉起始码的 NAL，含头字节）。成功返回 true。 */
bool parse_sps(const std::uint8_t* nal, std::size_t size, SpsInfo* out);

/** 解析一个 PPS NAL，取出 pic_parameter_set_id（供 slice 参数缓冲用）。 */
bool parse_pps_id(const std::uint8_t* nal, std::size_t size, int* pps_id);

} // namespace hicar7::media
