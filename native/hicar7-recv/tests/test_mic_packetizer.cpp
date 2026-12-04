// SPDX-License-Identifier: GPL-3.0-only
// 上行打包器的用例：**逐字节**核对上行帧格式，并用我们自己的 AesCtr 解开做**往返验证** ✓
// （下行 depacketizer 解的就是同一个壳 ⇒ 往返通过说明上下行外壳一致 ✓）。
#include "dmsdp/audio/mic_packetizer.h"

#include "check.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

using hicar7::common::AesCtr;
using hicar7::common::Bytes;
using hicar7::common::RandomSource;
using hicar7::dmsdp::audio::MicPacketizer;

namespace {

/* 确定性"随机"源：IV 可预测 ⇒ 能逐字节核对 ✓ */
struct CountingRandom : public RandomSource {
  std::uint8_t next = 0;
  void next_bytes(std::uint8_t* out, std::size_t count) override {
    for (std::size_t i = 0; i < count; ++i) out[i] = static_cast<std::uint8_t>(next++);
  }
};

Bytes key16() {
  Bytes key(16);
  for (std::size_t i = 0; i < key.size(); ++i) key[i] = static_cast<std::uint8_t>(i + 1);
  return key;
}

std::uint16_t be16(const Bytes& b, std::size_t at) {
  return static_cast<std::uint16_t>((static_cast<std::uint16_t>(b[at]) << 8) | b[at + 1]);
}

std::uint32_t be32(const Bytes& b, std::size_t at) {
  return (static_cast<std::uint32_t>(b[at]) << 24) | (static_cast<std::uint32_t>(b[at + 1]) << 16) |
         (static_cast<std::uint32_t>(b[at + 2]) << 8) | static_cast<std::uint32_t>(b[at + 3]);
}

Bytes pattern(std::size_t size) {
  Bytes out(size);
  for (std::size_t i = 0; i < size; ++i) out[i] = static_cast<std::uint8_t>(i & 0xFF);
  return out;
}

} // namespace

HICAR7_TEST(mic_packetizer_pcm_single_fragment_matches_the_spec) {
  AesCtr cipher(key16());
  CountingRandom random;
  MicPacketizer packetizer(cipher, random);
  const Bytes pcm = pattern(320);   // 单声道 16 位 × 160 帧

  const std::vector<Bytes> frames = packetizer.pcm(pcm.data(), pcm.size(), 0, pcm.size(), 90000);
  CHECK_EQ(frames.size(), std::size_t{1});
  const Bytes& frame = frames[0];
  CHECK_EQ(frame.size(), std::size_t{3 + 16 + 12 + 12 + 320});
  CHECK_EQ(frame[0], std::uint8_t{0xAB});                                     // 加密帧头
  CHECK_EQ(be16(frame, 1), static_cast<std::uint16_t>(16 + 12 + 12 + 320));   // 长度 = IV+全部

  const Bytes plain = cipher.open(frame.data(), frame.size(), MicPacketizer::FRAME_HEADER, frame.size() - MicPacketizer::FRAME_HEADER);
  CHECK_EQ(plain.size(), std::size_t{12 + 12 + 320});
  CHECK_EQ(plain[0], std::uint8_t{0x80});                    // RTP 版本
  CHECK_EQ(plain[1], std::uint8_t{0x80 | MicPacketizer::PT_PCM});   // PT=0 且置 marker（唯一一片）
  CHECK_EQ(be16(plain, 2), std::uint16_t{0});                // 序号从 0 起
  CHECK_EQ(be32(plain, 4), std::uint32_t{90000});            // 时间戳原样
  CHECK_EQ(be32(plain, 8), std::uint32_t{0x0000044Cu});      // 录音流 SSRC
  CHECK_EQ(plain[12], std::uint8_t{0});                      // 分片头[0]
  CHECK_EQ(plain[13], std::uint8_t{1});                      // 位置 = 第一片（也是唯一一片）
  CHECK_EQ(be16(plain, 16), std::uint16_t{0});               // 分片序号 0
  CHECK_EQ(be16(plain, 22), std::uint16_t{320});             // 本片字节数
  bool same = true;
  for (std::size_t i = 0; i < 320; ++i) {
    if (plain[24 + i] != pcm[i]) same = false;
  }
  CHECK_TRUE(same);                                          // 数据原样搬运（16 位小端）
  CHECK_EQ(packetizer.packets(), std::uint64_t{1});
  CHECK_EQ(packetizer.bytes(), static_cast<std::uint64_t>(frame.size()));
}

HICAR7_TEST(mic_packetizer_pcm_fragments_positions_markers_and_timestamp) {
  AesCtr cipher(key16());
  CountingRandom random;
  MicPacketizer packetizer(cipher, random);
  const Bytes pcm = pattern(3000);   // 3000 ⇒ 3 片：1024 / 1024 / 952

  const std::vector<Bytes> frames = packetizer.pcm(pcm.data(), pcm.size(), 0, pcm.size(), 12345);
  CHECK_EQ(frames.size(), std::size_t{3});

  const std::uint16_t expected_sizes[3] = {1024, 1024, 952};
  const std::uint8_t expected_position[3] = {1, 2, 3};      // 首 / 中 / 尾
  for (std::size_t i = 0; i < frames.size(); ++i) {
    const Bytes plain = cipher.open(frames[i].data(), frames[i].size(), MicPacketizer::FRAME_HEADER, frames[i].size() - MicPacketizer::FRAME_HEADER);
    CHECK_EQ(plain[1] & 0x7F, std::uint8_t{MicPacketizer::PT_PCM});
    const bool marker = (plain[1] & 0x80) != 0;
    CHECK_EQ(marker, i + 1 == frames.size());                // **只有最后一片**置 marker
    CHECK_EQ(be16(plain, 2), static_cast<std::uint16_t>(i));  // 序号逐包加一
    CHECK_EQ(be32(plain, 4), std::uint32_t{12345});           // 同一块共用一个时间戳
    CHECK_EQ(plain[13], expected_position[i]);
    CHECK_EQ(be16(plain, 16), static_cast<std::uint16_t>(i));  // 分片序号
    CHECK_EQ(be16(plain, 22), expected_sizes[i]);
    /* 分片数据与源一致（按片偏移） */
    bool same = true;
    const std::size_t start = i * 1024;
    for (std::size_t k = 0; k < expected_sizes[i]; ++k) {
      if (plain[24 + k] != pcm[start + k]) same = false;
    }
    CHECK_TRUE(same);
  }
  CHECK_EQ(packetizer.packets(), std::uint64_t{3});
  CHECK_EQ(packetizer.next_sequence(), std::uint16_t{3});
}

HICAR7_TEST(mic_packetizer_aac_one_frame_per_packet_with_marker) {
  AesCtr cipher(key16());
  CountingRandom random;
  MicPacketizer packetizer(cipher, random);
  const Bytes aac = pattern(400);

  const Bytes frame = packetizer.aac(aac.data(), aac.size(), 0, aac.size(), 7);
  const Bytes plain = cipher.open(frame.data(), frame.size(), MicPacketizer::FRAME_HEADER, frame.size() - MicPacketizer::FRAME_HEADER);
  CHECK_EQ(plain.size(), std::size_t{12 + 400});
  CHECK_EQ(plain[1], static_cast<std::uint8_t>(0x80 | MicPacketizer::PT_AAC));   // PT=96 且置 marker
  CHECK_EQ(be32(plain, 4), std::uint32_t{7});
  CHECK_EQ(be32(plain, 8), std::uint32_t{0x0000044Cu});
  bool same = true;
  for (std::size_t i = 0; i < 400; ++i) {
    if (plain[12 + i] != aac[i]) same = false;
  }
  CHECK_TRUE(same);
  /* AAC 上限：1500（手机每帧最多读）− IV 16 − RTP 头 12 = 1472 */
  CHECK_EQ(MicPacketizer::MAX_AAC_FRAME, std::size_t{1472});
}

HICAR7_TEST(mic_packetizer_rejects_out_of_range_input) {
  AesCtr cipher(key16());
  CountingRandom random;
  MicPacketizer packetizer(cipher, random);
  const Bytes big = pattern(4096 + 1);

  bool threw_empty = false;
  try {
    (void)packetizer.pcm(big.data(), big.size(), 0, 0, 0);
  } catch (const std::exception&) {
    threw_empty = true;
  }
  CHECK_TRUE(threw_empty);                                   // 空块拒绝 ✓

  bool threw_too_big = false;
  try {
    (void)packetizer.pcm(big.data(), big.size(), 0, 4097, 0);
  } catch (const std::exception&) {
    threw_too_big = true;
  }
  CHECK_TRUE(threw_too_big);                                 // 超 4096 拒绝 ✓

  bool threw_range = false;
  try {
    (void)packetizer.aac(big.data(), 10, 5, 9, 0);
  } catch (const std::exception&) {
    threw_range = true;
  }
  CHECK_TRUE(threw_range);                                   // 范围越界拒绝 ✓
  CHECK_EQ(packetizer.packets(), std::uint64_t{0});           // 一个包都没发 ✓
}
