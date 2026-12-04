// SPDX-License-Identifier: GPL-3.0-only
#include "media/h264_nal.h"

#include <cstring>

namespace hicar7::media {
namespace {

/* 起始码：00 00 01 或 00 00 00 01（允许更多前导零）。返回起始码长度，0 = 不是起始码。 */
std::size_t start_code_length(const std::uint8_t* data, std::size_t at, std::size_t size) {
  std::size_t i = at;
  while (i < size && data[i] == 0x00) ++i;
  if (i + 1 >= size || data[i] != 0x01) return 0;
  const std::size_t zeros = i - at;
  if (zeros < 2) return 0;                 // 至少两个零字节
  return zeros + 1;                        // 零字节 + 0x01
}

} // namespace

std::vector<NalUnit> split_annexb(const std::uint8_t* data, std::size_t size) {
  std::vector<NalUnit> units;
  if (data == nullptr || size < 3) return units;

  /* 先找第一个起始码；起始码之前的垃圾字节直接忽略（按 Annex-B 的容错做法）。 */
  std::size_t at = 0;
  std::size_t code = 0;
  while (at < size) {
    code = start_code_length(data, at, size);
    if (code != 0) break;
    ++at;
  }
  if (code == 0) return units;             // 没有任何起始码

  std::size_t nal_start = at + code;
  at = nal_start;
  while (at < size) {
    const std::size_t next = start_code_length(data, at, size);
    if (next != 0) {
      /* [nal_start, at) 是上一个 NAL：但要砍掉紧邻起始码的前导零（它们不属于 NAL 负载）。
         起始码可能带 1 个额外的零（4 字节形式），那些零归起始码，不归 NAL。 */
      std::size_t end = at;
      while (end > nal_start && data[end - 1] == 0x00) --end;
      if (end > nal_start) {
        NalUnit unit;
        unit.offset = nal_start;
        unit.size = end - nal_start;
        unit.type = static_cast<std::uint8_t>(data[nal_start] & 0x1F);
        unit.ref_idc = static_cast<std::uint8_t>((data[nal_start] >> 5) & 0x03);
        units.push_back(unit);
      }
      nal_start = at + next;
      at = nal_start;
      continue;
    }
    ++at;
  }
  /* 最后一个 NAL（到缓冲末尾）。 */
  std::size_t end = size;
  while (end > nal_start && data[end - 1] == 0x00) --end;
  if (end > nal_start) {
    NalUnit unit;
    unit.offset = nal_start;
    unit.size = end - nal_start;
    unit.type = static_cast<std::uint8_t>(data[nal_start] & 0x1F);
    unit.ref_idc = static_cast<std::uint8_t>((data[nal_start] >> 5) & 0x03);
    units.push_back(unit);
  }
  return units;
}

bool remove_emulation_prevention(const std::uint8_t* data, std::size_t size, common::Bytes* out) {
  if (data == nullptr || out == nullptr) return false;
  out->clear();
  out->reserve(size);
  std::size_t zeros = 0;
  for (std::size_t i = 0; i < size; ++i) {
    const std::uint8_t byte = data[i];
    if (zeros >= 2 && byte == 0x03) {
      /* 00 00 03 → 跳过这个 03；其后必须跟 00/01/02/03 才是合法的防竞争序列。 */
      if (i + 1 >= size) return false;
      const std::uint8_t next = data[i + 1];
      if (next > 0x03) return false;
      zeros = 0;
      continue;
    }
    out->push_back(byte);
    zeros = byte == 0x00 ? zeros + 1 : 0;
  }
  return true;
}

bool BitReader::read_bits(int count, std::uint32_t* out) {
  if (count <= 0 || count > 32 || out == nullptr) return false;
  if (bits_left() < static_cast<std::size_t>(count)) return false;
  std::uint32_t value = 0;
  for (int i = 0; i < count; ++i) {
    const std::size_t byte = bit_ / 8;
    const int shift = 7 - static_cast<int>(bit_ % 8);
    value = (value << 1) | ((data_[byte] >> shift) & 0x01);
    ++bit_;
  }
  *out = value;
  return true;
}

bool BitReader::read_flag(bool* out) {
  std::uint32_t value = 0;
  if (!read_bits(1, &value)) return false;
  *out = value != 0;
  return true;
}

bool BitReader::skip_bits(std::size_t count) {
  if (bits_left() < count) return false;
  bit_ += count;
  return true;
}

bool BitReader::read_ue(std::uint32_t* out) {
  int zeros = 0;
  for (;;) {
    std::uint32_t bit = 0;
    if (!read_bits(1, &bit)) return false;
    if (bit != 0) break;
    ++zeros;
    if (zeros > 31) return false;          // 退化成垃圾数据
  }
  std::uint32_t rest = 0;
  if (zeros > 0) {
    if (!read_bits(zeros, &rest)) return false;
  }
  *out = ((static_cast<std::uint32_t>(1) << zeros) - 1) + rest;
  return true;
}

bool BitReader::read_se(std::int32_t* out) {
  std::uint32_t code = 0;
  if (!read_ue(&code)) return false;
  const std::int32_t value = (code % 2 == 0) ? -static_cast<std::int32_t>(code / 2)
                                             : static_cast<std::int32_t>((code + 1) / 2);
  *out = value;
  return true;
}

namespace {

/* 跳过 scaling list（scaling_list_present_flag 为真时）。 */
bool skip_scaling_list(BitReader& reader, int size) {
  std::int32_t last_scale = 8;
  std::int32_t next_scale = 8;
  for (int j = 0; j < size; ++j) {
    if (next_scale != 0) {
      std::int32_t delta = 0;
      if (!reader.read_se(&delta)) return false;
      next_scale = (last_scale + delta + 256) % 256;
    }
    last_scale = next_scale == 0 ? last_scale : next_scale;
  }
  return true;
}

} // namespace

bool parse_sps(const std::uint8_t* nal, std::size_t size, SpsInfo* out) {
  if (nal == nullptr || out == nullptr || size < 4) return false;
  const std::uint8_t type = static_cast<std::uint8_t>(nal[0] & 0x1F);
  if (type != 7) return false;

  common::Bytes payload;
  if (!remove_emulation_prevention(nal + 1, size - 1, &payload)) return false;

  BitReader reader(payload.data(), payload.size());
  SpsInfo info;
  std::uint32_t value = 0;
  bool flag = false;

  if (!reader.read_bits(8, &value)) return false;
  info.profile_idc = static_cast<int>(value);
  if (!reader.read_bits(8, &value)) return false;
  info.constraint_flags = static_cast<int>(value);
  if (!reader.read_bits(8, &value)) return false;
  info.level_idc = static_cast<int>(value);
  if (!reader.read_ue(&value)) return false;
  info.seq_parameter_set_id = static_cast<int>(value);

  const int profile = info.profile_idc;
  const bool high_profile = profile == 100 || profile == 110 || profile == 122 || profile == 244 ||
                            profile == 44 || profile == 83 || profile == 86 || profile == 118 ||
                            profile == 128 || profile == 138 || profile == 139 || profile == 134 ||
                            profile == 135;
  if (high_profile) {
    if (!reader.read_ue(&value)) return false;
    info.chroma_format_idc = static_cast<int>(value);
    if (info.chroma_format_idc == 3) {
      if (!reader.read_flag(&flag)) return false;
      info.separate_colour_plane = flag;
    }
    if (!reader.read_ue(&value)) return false;
    info.bit_depth_luma = 8 + static_cast<int>(value);
    if (!reader.read_ue(&value)) return false;
    info.bit_depth_chroma = 8 + static_cast<int>(value);
    if (!reader.read_flag(&flag)) return false;              // qpprime_y_zero_transform_bypass
    if (!reader.read_flag(&flag)) return false;              // seq_scaling_matrix_present
    info.has_scaling_matrix = flag;
    if (flag) {
      const int lists = info.chroma_format_idc == 3 ? 12 : 8;
      for (int i = 0; i < lists; ++i) {
        bool present = false;
        if (!reader.read_flag(&present)) return false;
        if (present && !skip_scaling_list(reader, i < 6 ? 16 : 64)) return false;
      }
    }
  }

  if (!reader.read_ue(&value)) return false;
  info.log2_max_frame_num = static_cast<int>(value) + 4;
  if (!reader.read_ue(&value)) return false;
  info.pic_order_cnt_type = static_cast<int>(value);
  if (info.pic_order_cnt_type == 0) {
    if (!reader.read_ue(&value)) return false;
    info.log2_max_pic_order_cnt_lsb = static_cast<int>(value) + 4;
  } else if (info.pic_order_cnt_type == 1) {
    if (!reader.read_flag(&flag)) return false;
    info.delta_pic_order_always_zero = flag;
    if (!reader.read_se(&info.offset_for_non_ref_pic)) return false;
    if (!reader.read_se(&info.offset_for_top_to_bottom_field)) return false;
    if (!reader.read_ue(&value)) return false;
    const std::uint32_t cycles = value;
    if (cycles > 255) return false;
    for (std::uint32_t i = 0; i < cycles; ++i) {
      std::int32_t ignored = 0;
      if (!reader.read_se(&ignored)) return false;
    }
  }

  if (!reader.read_ue(&value)) return false;
  info.num_ref_frames = static_cast<int>(value);
  if (!reader.read_flag(&flag)) return false;                // gaps_in_frame_num_value_allowed
  if (!reader.read_ue(&value)) return false;
  const std::uint32_t width_mbs = value + 1;
  if (!reader.read_ue(&value)) return false;
  const std::uint32_t height_map_units = value + 1;
  if (!reader.read_flag(&flag)) return false;
  info.frame_mbs_only = flag;
  if (!info.frame_mbs_only) {
    if (!reader.read_flag(&flag)) return false;
    info.mb_adaptive_frame_field = flag;
  }
  if (!reader.read_flag(&flag)) return false;                 // direct_8x8_inference
  if (!reader.read_flag(&flag)) return false;                 // frame_cropping_flag
  if (flag) {
    std::uint32_t crop[4] = {0, 0, 0, 0};
    for (int i = 0; i < 4; ++i) {
      if (!reader.read_ue(&crop[i])) return false;
    }
    info.crop_left = static_cast<int>(crop[0]);
    info.crop_right = static_cast<int>(crop[1]);
    info.crop_top = static_cast<int>(crop[2]);
    info.crop_bottom = static_cast<int>(crop[3]);
  }

  /* 尺寸：mbs → 像素，再按裁剪修正（裁剪单位按色度格式定）。 */
  const std::uint32_t frame_mbs_only_factor = info.frame_mbs_only ? 1u : 2u;
  std::int64_t width = static_cast<std::int64_t>(width_mbs) * 16;
  std::int64_t height = static_cast<std::int64_t>(height_map_units) * 16 * frame_mbs_only_factor;

  std::int64_t crop_unit_x = 1;
  std::int64_t crop_unit_y = 2 - static_cast<std::int64_t>(frame_mbs_only_factor);
  if (info.chroma_format_idc == 0) {                          // 单色：单位 ×1
    crop_unit_x = 1;
    crop_unit_y = 2 - static_cast<std::int64_t>(frame_mbs_only_factor);
  } else if (info.chroma_format_idc == 1) {                   // 4:2:0：单位 ×2
    crop_unit_x = 2;
    crop_unit_y = 2 * (2 - static_cast<std::int64_t>(frame_mbs_only_factor));
  } else if (info.chroma_format_idc == 2) {                   // 4:2:2：x=2, y=1
    crop_unit_x = 2;
    crop_unit_y = 2 - static_cast<std::int64_t>(frame_mbs_only_factor);
  } else {                                                    // 4:4:4：x=1
    crop_unit_x = 1;
    crop_unit_y = 2 - static_cast<std::int64_t>(frame_mbs_only_factor);
  }
  width -= (info.crop_left + info.crop_right) * crop_unit_x;
  height -= (info.crop_top + info.crop_bottom) * crop_unit_y;

  if (width <= 0 || height <= 0 || width > 16384 || height > 16384) return false;
  info.width = static_cast<int>(width);
  info.height = static_cast<int>(height);
  *out = info;
  return true;
}

bool parse_pps_id(const std::uint8_t* nal, std::size_t size, int* pps_id) {
  if (nal == nullptr || pps_id == nullptr || size < 2) return false;
  if ((nal[0] & 0x1F) != 8) return false;
  common::Bytes payload;
  if (!remove_emulation_prevention(nal + 1, size - 1, &payload)) return false;
  BitReader reader(payload.data(), payload.size());
  std::uint32_t value = 0;
  if (!reader.read_ue(&value)) return false;
  *pps_id = static_cast<int>(value);
  return true;
}

} // namespace hicar7::media
