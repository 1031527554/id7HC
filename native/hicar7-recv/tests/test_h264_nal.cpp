// SPDX-License-Identifier: GPL-3.0-only
// H.264 Annex-B 解析的测试：用**位写入器构造已知 SPS**（而不是抄一段来路不明的字节），
// 逐字段与尺寸断言；再覆盖 NAL 切分与防竞争字节的边界。
#include "media/h264_nal.h"

#include "check.h"
#include "common/bytes.h"

#include <cstdint>
#include <vector>

using hicar7::common::Bytes;
using hicar7::media::parse_pps_id;
using hicar7::media::parse_sps;
using hicar7::media::remove_emulation_prevention;
using hicar7::media::split_annexb;
using hicar7::media::SpsInfo;

namespace {

/** H.264 的位写入器（按构造断言，避免"抄来的魔法字节"）。 */
class BitWriter {
public:
  void bits(std::uint32_t value, int count) {
    for (int i = count - 1; i >= 0; --i) {
      const std::uint32_t bit = (value >> i) & 1u;
      /* 先攒在当前字节里，凑满 8 位才落盘 —— 不要在写 1 位时重复压入同一个字节。 */
      piece_ = static_cast<std::uint8_t>(piece_ | (bit << (7 - used_)));
      if (++used_ == 8) {
        bytes_.push_back(piece_);
        piece_ = 0;
        used_ = 0;
      }
    }
  }
  void flag(bool value) { bits(value ? 1u : 0u, 1); }
  void ue(std::uint32_t value) {
    const std::uint32_t v = value + 1;
    int bits_count = 0;
    for (std::uint32_t t = v; t > 1; t >>= 1) ++bits_count;
    bits(0, bits_count);
    bits(v, bits_count + 1);
  }
  void se(std::int32_t value) {
    const std::uint32_t code =
        value <= 0 ? static_cast<std::uint32_t>(-value) * 2 : static_cast<std::uint32_t>(value) * 2 - 1;
    ue(code);
  }
  /** rbsp_trailing_bits：一个 1，然后补零到字节边界。 */
  Bytes finish() {
    flag(true);
    if (used_ != 0) {
      bytes_.push_back(piece_);
      piece_ = 0;
      used_ = 0;
    }
    return bytes_;
  }

private:
  Bytes bytes_;
  std::uint8_t piece_ = 0;
  int used_ = 0;
};

struct SpsParams {
  int profile_idc = 66;
  int constraint_flags = 0;
  int level_idc = 31;
  int sps_id = 0;
  bool high_profile_extra = false;
  int chroma_format_idc = 1;
  int log2_max_frame_num_minus4 = 0;
  int pic_order_cnt_type = 0;
  int log2_max_pic_order_cnt_lsb_minus4 = 0;
  int num_ref_frames = 1;
  int width_mbs = 80;             // 1280
  int height_map_units = 45;      // 720
  bool frame_mbs_only = true;
  bool cropping = false;
  int crop_left = 0, crop_right = 0, crop_top = 0, crop_bottom = 0;
};

/** 造一个 SPS NAL（含 NAL 头字节，不含起始码）。 */
Bytes make_sps(const SpsParams& p) {
  BitWriter w;
  w.bits(static_cast<std::uint32_t>(p.profile_idc), 8);
  w.bits(static_cast<std::uint32_t>(p.constraint_flags), 8);
  w.bits(static_cast<std::uint32_t>(p.level_idc), 8);
  w.ue(static_cast<std::uint32_t>(p.sps_id));
  if (p.high_profile_extra) {
    w.ue(static_cast<std::uint32_t>(p.chroma_format_idc));
    w.ue(0);                                  // bit_depth_luma_minus8
    w.ue(0);                                  // bit_depth_chroma_minus8
    w.flag(false);                            // qpprime_y_zero_transform_bypass
    w.flag(false);                            // seq_scaling_matrix_present
  }
  w.ue(static_cast<std::uint32_t>(p.log2_max_frame_num_minus4));
  w.ue(static_cast<std::uint32_t>(p.pic_order_cnt_type));
  if (p.pic_order_cnt_type == 0) {
    w.ue(static_cast<std::uint32_t>(p.log2_max_pic_order_cnt_lsb_minus4));
  }
  w.ue(static_cast<std::uint32_t>(p.num_ref_frames));
  w.flag(false);                              // gaps_in_frame_num_value_allowed
  w.ue(static_cast<std::uint32_t>(p.width_mbs - 1));
  w.ue(static_cast<std::uint32_t>(p.height_map_units - 1));
  w.flag(p.frame_mbs_only);
  if (!p.frame_mbs_only) w.flag(false);       // mb_adaptive_frame_field
  w.flag(true);                               // direct_8x8_inference
  w.flag(p.cropping);
  if (p.cropping) {
    w.ue(static_cast<std::uint32_t>(p.crop_left));
    w.ue(static_cast<std::uint32_t>(p.crop_right));
    w.ue(static_cast<std::uint32_t>(p.crop_top));
    w.ue(static_cast<std::uint32_t>(p.crop_bottom));
  }
  Bytes rbsp = w.finish();
  Bytes nal;
  nal.push_back(static_cast<std::uint8_t>((3 << 5) | 7)); // nal_ref_idc=3, type=7(SPS)
  nal.insert(nal.end(), rbsp.begin(), rbsp.end());
  return nal;
}

Bytes with_start_code(const Bytes& nal, bool four_byte = true) {
  Bytes out;
  if (four_byte) {
    out = {0x00, 0x00, 0x00, 0x01};
  } else {
    out = {0x00, 0x00, 0x01};
  }
  out.insert(out.end(), nal.begin(), nal.end());
  return out;
}

} // namespace

HICAR7_TEST(h264_split_annexb_basic) {
  const Bytes sps = make_sps(SpsParams{});
  const Bytes stream = [] {
    Bytes out = with_start_code(Bytes{0x67, 0xAA}, true);   // type 7，ref_idc 3
    const Bytes pps = with_start_code(Bytes{0x68, 0xBB}, false);
    out.insert(out.end(), pps.begin(), pps.end());
    const Bytes slice = with_start_code(Bytes{0x65, 0xCC, 0xDD}, true); // type 5 (IDR)
    out.insert(out.end(), slice.begin(), slice.end());
    return out;
  }();

  const auto units = split_annexb(stream.data(), stream.size());
  CHECK_EQ(units.size(), std::size_t{3});
  CHECK_EQ(int(units[0].type), 7);
  CHECK_EQ(int(units[0].ref_idc), 3);
  CHECK_EQ(units[0].size, std::size_t{2});
  CHECK_EQ(int(units[1].type), 8);
  CHECK_EQ(int(units[1].ref_idc), 3);
  CHECK_EQ(units[1].size, std::size_t{2});
  CHECK_EQ(int(units[2].type), 5);
  CHECK_EQ(units[2].size, std::size_t{3});
  CHECK_TRUE(units[0].offset < units[1].offset && units[1].offset < units[2].offset);
  (void)sps;
}

HICAR7_TEST(h264_split_annexb_tolerates_garbage_and_leading_zeros) {
  // 起始码之前有垃圾字节；起始码之间有多余前导零；末尾有零填充
  Bytes stream = {0xDE, 0xAD, 0x00, 0x00};
  const Bytes one = with_start_code(Bytes{0x67, 0x11}, true);
  stream.insert(stream.end(), one.begin(), one.end());
  stream.insert(stream.end(), {0x00, 0x00, 0x00, 0x00});   // 多余零
  const Bytes two = with_start_code(Bytes{0x68, 0x22}, true);
  stream.insert(stream.end(), two.begin(), two.end());
  stream.insert(stream.end(), {0x00, 0x00});               // 末尾零填充

  const auto units = split_annexb(stream.data(), stream.size());
  CHECK_EQ(units.size(), std::size_t{2});
  CHECK_EQ(int(units[0].type), 7);
  CHECK_EQ(units[0].size, std::size_t{2});
  CHECK_EQ(int(units[1].type), 8);
  CHECK_EQ(units[1].size, std::size_t{2});
}

HICAR7_TEST(h264_split_annexb_rejects_input_without_start_code) {
  const Bytes junk = {0x12, 0x34, 0x56, 0x78, 0x9A};
  CHECK_EQ(split_annexb(junk.data(), junk.size()).size(), std::size_t{0});
  CHECK_EQ(split_annexb(nullptr, 0).size(), std::size_t{0});
}

HICAR7_TEST(h264_emulation_prevention_round_trip) {
  const Bytes encoded = {0x00, 0x00, 0x03, 0x01, 0x00, 0x00, 0x03, 0x02, 0x80};
  Bytes decoded;
  CHECK_TRUE(remove_emulation_prevention(encoded.data(), encoded.size(), &decoded));
  const Bytes expected = {0x00, 0x00, 0x01, 0x00, 0x00, 0x02, 0x80};
  CHECK_TRUE(decoded == expected);

  const Bytes bad = {0x00, 0x00, 0x03, 0x05};  // 03 之后必须是 00..03
  Bytes ignored;
  CHECK_TRUE(!remove_emulation_prevention(bad.data(), bad.size(), &ignored));
}

HICAR7_TEST(h264_parse_sps_baseline_1280x720) {
  SpsParams p;
  p.profile_idc = 66;      // Baseline
  p.level_idc = 31;        // 3.1
  p.width_mbs = 80;        // 1280
  p.height_map_units = 45; // 720
  const Bytes nal = make_sps(p);

  SpsInfo info;
  CHECK_TRUE(parse_sps(nal.data(), nal.size(), &info));
  CHECK_EQ(info.profile_idc, 66);
  CHECK_EQ(info.level_idc, 31);
  CHECK_EQ(info.width, 1280);
  CHECK_EQ(info.height, 720);
  CHECK_TRUE(info.frame_mbs_only);
  CHECK_EQ(info.chroma_format_idc, 1);
  CHECK_EQ(info.log2_max_frame_num, 4);
  CHECK_EQ(info.pic_order_cnt_type, 0);
  CHECK_EQ(info.nv12_bytes(), std::size_t{1280} * 720 * 3 / 2);
}

HICAR7_TEST(h264_parse_sps_high_profile_1080p_with_cropping) {
  SpsParams p;
  p.profile_idc = 100;     // High
  p.level_idc = 40;        // 4.0
  p.high_profile_extra = true;
  p.chroma_format_idc = 1;
  p.width_mbs = 120;       // 1920
  p.height_map_units = 68; // 1088 → 裁剪到 1080
  p.cropping = true;
  p.crop_bottom = 4;       // 4 * crop_unit_y(2) = 8 → 1080
  const Bytes nal = make_sps(p);

  SpsInfo info;
  CHECK_TRUE(parse_sps(nal.data(), nal.size(), &info));
  CHECK_EQ(info.profile_idc, 100);
  CHECK_EQ(info.width, 1920);
  CHECK_EQ(info.height, 1080);           // 裁剪生效
  CHECK_EQ(info.crop_bottom, 4);
  CHECK_EQ(info.bit_depth_luma, 8);
  CHECK_EQ(info.bit_depth_chroma, 8);
  CHECK_TRUE(!info.has_scaling_matrix);
}

HICAR7_TEST(h264_parse_sps_field_coded_doubles_height) {
  SpsParams p;
  p.width_mbs = 80;
  p.height_map_units = 45;   // 场编码：高度 = 45*16*2 = 1440
  p.frame_mbs_only = false;
  const Bytes nal = make_sps(p);

  SpsInfo info;
  CHECK_TRUE(parse_sps(nal.data(), nal.size(), &info));
  CHECK_TRUE(!info.frame_mbs_only);
  CHECK_EQ(info.height, 1440);
}

HICAR7_TEST(h264_parse_sps_rejects_malformed) {
  SpsInfo info;
  // 不是 SPS（type 8）
  const Bytes pps_like = {0x68, 0x00, 0x00};
  CHECK_TRUE(!parse_sps(pps_like.data(), pps_like.size(), &info));
  // 截断：只有头字节与 1 字节负载
  const Bytes truncated = {0x67, 0x42};
  CHECK_TRUE(!parse_sps(truncated.data(), truncated.size(), &info));
  // 空 / 空指针
  CHECK_TRUE(!parse_sps(nullptr, 0, &info));
  const Bytes empty;
  CHECK_TRUE(!parse_sps(empty.data(), 0, &info));
}

HICAR7_TEST(h264_parse_pps_id) {
  BitWriter w;
  w.ue(2);            // pic_parameter_set_id = 2
  w.ue(1);            // seq_parameter_set_id
  w.flag(false);      // entropy_coding_mode
  w.flag(false);      // bottom_field_pic_order_in_frame_present
  const Bytes rbsp = w.finish();
  Bytes nal;
  nal.push_back(static_cast<std::uint8_t>((3 << 5) | 8)); // type 8 (PPS)
  nal.insert(nal.end(), rbsp.begin(), rbsp.end());

  int pps_id = -1;
  CHECK_TRUE(parse_pps_id(nal.data(), nal.size(), &pps_id));
  CHECK_EQ(pps_id, 2);

  int ignored = -1;
  const Bytes sps_like = {0x67, 0x42, 0x00, 0x1E};
  CHECK_TRUE(!parse_pps_id(sps_like.data(), sps_like.size(), &ignored));
  CHECK_TRUE(!parse_pps_id(nullptr, 0, &ignored));
}
