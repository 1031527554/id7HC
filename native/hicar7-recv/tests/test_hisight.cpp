// SPDX-License-Identifier: GPL-3.0-only
// 镜像 OpenHC (GPL-3.0-only) 的 Kotlin 测试（切片 6）：
//   core/hisight/.../video/VideoDepacketizerTest.kt、core/hisight/.../input/UibcEncoderTest.kt
// 期望值逐条照抄上游。记录在案的差异：上游用 java.util.Random 的地方，这里用固定序列的
// FixedRandom；用例本身都是确定性的（IV 序列由测试给定）。
#include "common/aes_ctr.h"
#include "common/bytes.h"
#include "common/error.h"
#include "hisight/access_unit.h"
#include "hisight/input.h"
#include "hisight/uibc_encoder.h"
#include "hisight/video_depacketizer.h"

#include "check.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

using hicar7::common::AesCtr;
using hicar7::common::Bytes;
using hicar7::common::MalformedMessage;
using hicar7::common::RandomSource;
using hicar7::common::RangeError;
using hicar7::common::StateError;
using hicar7::hisight::AccessUnit;
using hicar7::hisight::Key;
using hicar7::hisight::Point;
using hicar7::hisight::Text;
using hicar7::hisight::Touch;
using hicar7::hisight::UibcEncoder;
using hicar7::hisight::VideoDepacketizer;

namespace {

// 上游 TestSupport 的 Vectors.key = 00..0f
const Bytes kKey = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};

// 按给定顺序交出 IV 的随机源（对应上游 FixedRandom）。
class FixedRandom : public RandomSource {
public:
  explicit FixedRandom(std::vector<Bytes> values) : values_(std::move(values)) {}
  void next_bytes(std::uint8_t* out, std::size_t count) override {
    if (used_ >= values_.size()) throw RangeError("测试 IV 用完了");
    if (values_[used_].size() != count) throw RangeError("测试 IV 长度不符");
    std::copy(values_[used_].begin(), values_[used_].end(), out);
    ++used_;
  }

private:
  std::vector<Bytes> values_;
  std::size_t used_ = 0;
};

// 全部返回同一串 IV 的随机源（List(16){ByteArray(16)} 等价）。
class RepeatRandom : public RandomSource {
public:
  explicit RepeatRandom(Bytes iv) : iv_(std::move(iv)) {}
  void next_bytes(std::uint8_t* out, std::size_t count) override {
    if (iv_.size() != count) throw RangeError("测试 IV 长度不符");
    std::copy(iv_.begin(), iv_.end(), out);
  }

private:
  Bytes iv_;
};

// 上游 VideoDepacketizerTest.frame()：一帧的 RTP 包（每个都带 4 字节包长）。
std::vector<Bytes> make_frame(int nal, int first_seq, std::uint32_t ts, int count = 3,
                             int es_size = 120) {
  Bytes es(static_cast<std::size_t>(es_size));
  for (int i = 0; i < es_size; ++i) {
    es[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>((i * 13 + nal) & 0xFF);
  }
  es[0] = 0;
  es[1] = 0;
  es[2] = 0;
  es[3] = 1;
  es[4] = static_cast<std::uint8_t>(nal);
  Bytes iv(16);
  for (int i = 0; i < 16; ++i) iv[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(ts + i);
  FixedRandom rnd({iv});
  const AesCtr cipher(kKey);
  const Bytes sealed = cipher.seal(rnd, es);
  Bytes pes = {0, 0, 1, 0xE0, 0, 0, 0x84, 0x80, 5, 0x21, 0, 1, 0, 1};
  pes.insert(pes.end(), sealed.begin(), sealed.end());

  const std::size_t size = (pes.size() + static_cast<std::size_t>(count) - 1) /
                           static_cast<std::size_t>(count);
  int seq = first_seq;
  std::vector<Bytes> out;
  for (int i = 0; i < count; ++i) {
    const std::size_t from = static_cast<std::size_t>(i) * size;
    const std::size_t to = std::min(pes.size(), from + size);
    if (from >= to) break;
    Bytes rtp = {0x80,
                 static_cast<std::uint8_t>(96 | (i == count - 1 ? 0x80 : 0)),
                 static_cast<std::uint8_t>(seq >> 8),
                 static_cast<std::uint8_t>(seq),
                 static_cast<std::uint8_t>(ts >> 24),
                 static_cast<std::uint8_t>(ts >> 16),
                 static_cast<std::uint8_t>(ts >> 8),
                 static_cast<std::uint8_t>(ts),
                 1, 2, 3, 4};
    rtp.insert(rtp.end(), pes.begin() + static_cast<std::ptrdiff_t>(from),
               pes.begin() + static_cast<std::ptrdiff_t>(to));
    Bytes pkt = {static_cast<std::uint8_t>(rtp.size() >> 24),
                 static_cast<std::uint8_t>(rtp.size() >> 16),
                 static_cast<std::uint8_t>(rtp.size() >> 8),
                 static_cast<std::uint8_t>(rtp.size())};
    pkt.insert(pkt.end(), rtp.begin(), rtp.end());
    out.push_back(pkt);
    seq = (seq == 64999) ? 0 : seq + 1;
  }
  return out;
}

struct Got {
  std::vector<int> nal;
  int first = 0;
  bool has_gap = false;
  int gap_expected = 0;
  int gap_received = 0;
  int gap_jumps = 0;
  std::int64_t gap_lost = 0;
  std::int64_t gap_discarded = 0;
};

struct RunResult {
  std::vector<Got> got;
  std::int64_t sequence_gaps = 0;
  std::int64_t packets_lost = 0;
  std::int64_t packets_discarded = 0;
  std::int64_t frames_delivered = 0;
};

RunResult run(const std::vector<Bytes>& packets) {
  RunResult out;
  VideoDepacketizer video(kKey, [&out](const AccessUnit& u) {
    Got g;
    g.nal = u.nal_types();
    g.first = u.first_sequence;
    if (u.gap_before) {
      g.has_gap = true;
      g.gap_expected = u.gap_before->expected_sequence;
      g.gap_received = u.gap_before->received_sequence;
      g.gap_jumps = u.gap_before->jumps;
      g.gap_lost = u.gap_before->packets_lost;
      g.gap_discarded = u.gap_before->packets_discarded;
    }
    out.got.push_back(g);
  });
  for (const Bytes& p : packets) video.feed(p);
  video.finish();
  out.sequence_gaps = video.sequence_gaps();
  out.packets_lost = video.packets_lost();
  out.packets_discarded = video.packets_discarded();
  out.frames_delivered = video.frames_delivered();
  return out;
}

} // namespace

// --------------------------------------------------------------- AccessUnit

HICAR7_TEST(hisight_access_unit_helpers) {
  AccessUnit unit;
  const Bytes data = {9, 0, 0, 1, 0x67, 0, 0, 0, 0, 1, 0x68, 0, 0, 1};
  unit.data = data.data();
  unit.offset = 1;
  unit.length = 13;
  CHECK_EQ(unit.nal_types(), std::vector<int>({7, 8}));
  unit.pts90k = 90000;
  CHECK_EQ(unit.presentation_time_us(), std::int64_t{1000000});
  Bytes expect(data.begin() + 1, data.begin() + 14);
  CHECK_EQ(unit.copy_bytes(), expect);
}

// ------------------------------------------------------- 断档（RTP 序号跳变）

HICAR7_TEST(hisight_sender_dropping_frames_resumes_at_next_frame) {
  std::vector<Bytes> packets = make_frame(5, 100, 3000);
  for (const Bytes& p : make_frame(5, 106, 9000)) packets.push_back(p);
  for (const Bytes& p : make_frame(1, 109, 12000)) packets.push_back(p);
  const RunResult r = run(packets);
  CHECK_EQ(r.got.size(), std::size_t{3});
  CHECK_EQ(r.got[0].nal, std::vector<int>({5}));
  CHECK_EQ(r.got[1].nal, std::vector<int>({5}));
  CHECK_EQ(r.got[2].nal, std::vector<int>({1}));
  CHECK_TRUE(!r.got[0].has_gap);
  CHECK_TRUE(r.got[1].has_gap);
  CHECK_EQ(r.got[1].gap_expected, 103);
  CHECK_EQ(r.got[1].gap_received, 106);
  CHECK_EQ(r.got[1].gap_jumps, 1);
  CHECK_EQ(r.got[1].gap_lost, std::int64_t{3});
  CHECK_EQ(r.got[1].gap_discarded, std::int64_t{0});
  CHECK_TRUE(!r.got[2].has_gap); // 断档只记在接上后的第一帧上
  CHECK_EQ(r.sequence_gaps, std::int64_t{1});
  CHECK_EQ(r.packets_lost, std::int64_t{3});
  CHECK_EQ(r.frames_delivered, std::int64_t{3});
}

HICAR7_TEST(hisight_gap_inside_a_frame_drops_partial_and_midframe_packets) {
  std::vector<Bytes> packets = make_frame(5, 100, 3000);
  const std::vector<Bytes> middle = make_frame(1, 103, 6000);
  packets.push_back(middle[0]);
  packets.push_back(middle[2]);
  for (const Bytes& p : make_frame(1, 106, 9000)) packets.push_back(p);
  const RunResult r = run(packets);
  CHECK_EQ(r.got.size(), std::size_t{2});
  CHECK_EQ(r.got[0].first, 100);
  CHECK_EQ(r.got[1].first, 106);
  CHECK_TRUE(r.got[1].has_gap);
  CHECK_EQ(r.got[1].gap_expected, 104);
  CHECK_EQ(r.got[1].gap_received, 105);
  CHECK_EQ(r.got[1].gap_lost, std::int64_t{1});
  CHECK_EQ(r.got[1].gap_discarded, std::int64_t{2});
  CHECK_EQ(r.packets_discarded, std::int64_t{2});
}

HICAR7_TEST(hisight_duplicate_packet_is_a_gap_but_not_a_loss) {
  const std::vector<Bytes> first = make_frame(5, 100, 3000);
  std::vector<Bytes> packets = first;
  packets.push_back(first[2]);
  for (const Bytes& p : make_frame(1, 103, 6000)) packets.push_back(p);
  const RunResult r = run(packets);
  CHECK_EQ(r.got.size(), std::size_t{2});
  CHECK_EQ(r.got[0].first, 100);
  CHECK_EQ(r.got[1].first, 103);
  CHECK_TRUE(r.got[1].has_gap);
  CHECK_EQ(r.got[1].gap_expected, 103);
  CHECK_EQ(r.got[1].gap_received, 102);
  CHECK_EQ(r.got[1].gap_lost, std::int64_t{0});
  CHECK_EQ(r.got[1].gap_discarded, std::int64_t{1});
  CHECK_EQ(r.packets_lost, std::int64_t{0});
}

HICAR7_TEST(hisight_sequence_wraps_after_64999_without_a_gap) {
  std::vector<Bytes> packets = make_frame(5, 64998, 3000);
  for (const Bytes& p : make_frame(1, 1, 6000)) packets.push_back(p);
  const RunResult r = run(packets);
  CHECK_EQ(r.got.size(), std::size_t{2});
  CHECK_EQ(r.got[0].first, 64998);
  CHECK_EQ(r.got[1].first, 1);
  CHECK_TRUE(!r.got[0].has_gap);
  CHECK_TRUE(!r.got[1].has_gap);
  CHECK_EQ(r.sequence_gaps, std::int64_t{0});
}

HICAR7_TEST(hisight_wrap_at_65535_is_a_gap_not_a_failure) {
  std::vector<Bytes> packets = make_frame(5, 65534, 3000, 2);
  for (const Bytes& p : make_frame(1, 0, 6000)) packets.push_back(p);
  const RunResult r = run(packets);
  CHECK_EQ(r.got.size(), std::size_t{2});
  CHECK_EQ(r.got[0].first, 65534);
  CHECK_EQ(r.got[1].first, 0);
  CHECK_TRUE(r.got[1].has_gap);
  CHECK_EQ(r.got[1].gap_lost, std::int64_t{0});
}

HICAR7_TEST(hisight_other_errors_are_still_fatal) {
  // 序号接着、同一帧里时间戳却变了：不是断档，照旧判失败。
  const std::vector<Bytes> a = make_frame(5, 100, 3000);
  const std::vector<Bytes> b = make_frame(5, 100, 6000);
  VideoDepacketizer video(kKey, [](const AccessUnit&) {});
  video.feed(a[0]);
  CHECK_THROWS(MalformedMessage, video.feed(b[1]));
  CHECK_TRUE(video.failed());
  CHECK_THROWS(MalformedMessage, video.feed(b[1]));
}

// ------------------------------------------------------------ 大帧与缓冲复用

HICAR7_TEST(hisight_large_frame_grows_buffers) {
  Bytes es(700000);
  for (std::size_t i = 0; i < es.size(); ++i) {
    es[i] = static_cast<std::uint8_t>((i * 7 + 1) & 0xFF);
  }
  es[0] = 0;
  es[1] = 0;
  es[2] = 0;
  es[3] = 1;
  es[4] = 0x65;
  Bytes iv(16);
  for (int i = 0; i < 16; ++i) iv[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(0xA0 + i);
  FixedRandom rnd({iv});
  const AesCtr cipher(kKey);
  const Bytes sealed = cipher.seal(rnd, es);
  Bytes pes = {0, 0, 1, 0xE0, 0, 0, 0x84, 0x80, 5, 0x21, 0, 1, 0, 1};
  pes.insert(pes.end(), sealed.begin(), sealed.end());

  Bytes stream;
  int seq = 64990;
  std::size_t pos = 0;
  while (pos < pes.size()) {
    const std::size_t n = std::min<std::size_t>(60000, pes.size() - pos);
    const bool last = (pos + n == pes.size());
    Bytes rtp = {0x80,
                 static_cast<std::uint8_t>(96 | (last ? 0x80 : 0)),
                 static_cast<std::uint8_t>(seq >> 8),
                 static_cast<std::uint8_t>(seq),
                 0,
                 0,
                 0x0B,
                 0xB8,
                 1, 2, 3, 4};
    rtp.insert(rtp.end(), pes.begin() + static_cast<std::ptrdiff_t>(pos),
               pes.begin() + static_cast<std::ptrdiff_t>(pos + n));
    stream.push_back(static_cast<std::uint8_t>(rtp.size() >> 24));
    stream.push_back(static_cast<std::uint8_t>(rtp.size() >> 16));
    stream.push_back(static_cast<std::uint8_t>(rtp.size() >> 8));
    stream.push_back(static_cast<std::uint8_t>(rtp.size()));
    stream.insert(stream.end(), rtp.begin(), rtp.end());
    seq = (seq == 64999) ? 0 : seq + 1;
    pos += n;
  }

  Bytes delivered;
  std::vector<int> nal;
  std::uint32_t seen_ts = 0;
  std::int64_t seen_pts = -1;
  VideoDepacketizer video(kKey, [&](const AccessUnit& u) {
    delivered = u.copy_bytes();
    nal = u.nal_types();
    seen_ts = u.rtp_timestamp;
    seen_pts = u.pts90k;
  });
  std::size_t offset = 0;
  while (offset < stream.size()) {
    const std::size_t n = std::min<std::size_t>(65536, stream.size() - offset);
    video.feed(stream.data(), stream.size(), offset, n);
    offset += n;
  }
  video.finish();
  CHECK_EQ(delivered, es);
  CHECK_EQ(video.frames_delivered(), std::int64_t{1});
  CHECK_EQ(seen_ts, std::uint32_t{3000});
  CHECK_EQ(seen_pts, std::int64_t{0});
  CHECK_EQ(nal, std::vector<int>({5}));
}

// ------------------------------------------------------------- UibcEncoder

namespace {

Bytes uibc_body(const Bytes& key, const Bytes& packet) {
  const AesCtr cipher(key);
  const Bytes plain = cipher.open(packet.data(), packet.size(), 4, packet.size() - 4);
  return Bytes(plain.begin() + 6, plain.end());
}

} // namespace

HICAR7_TEST(uibc_touch_layout) {
  Bytes key = kKey;
  FixedRandom rnd({Bytes(16, 0)});
  std::set<std::string> events = {"left_point_down", "left_point_up", "left_move"};
  UibcEncoder encoder(key, rnd, events, {}, nullptr);
  const Bytes packet = encoder.encode(Touch{Touch::Action::DOWN, {{7, 30, 40}, {2, 10, 20}}, 64, 64});
  CHECK_EQ(packet[0], std::uint8_t{0});
  CHECK_EQ(packet[1], std::uint8_t{0});
  const int declared = (static_cast<int>(packet[2]) << 8) | static_cast<int>(packet[3]);
  CHECK_EQ(declared, static_cast<int>(packet.size()));
  const Bytes plain = AesCtr(key).open(packet.data(), packet.size(), 4, packet.size() - 4);
  CHECK_EQ(hicar7::common::to_hex(plain),
           std::string("ffffffffffff00000b0202000a001407001e0028"));
}

HICAR7_TEST(uibc_snapshot_touch_rules) {
  const Bytes key = kKey;
  RepeatRandom rnd(Bytes(16, 0));
  const std::set<std::string> events = {"left_point_down", "left_point_up", "left_move"};
  UibcEncoder encoder(key, rnd, events, {}, nullptr);
  auto body = [&](const Bytes& packet) { return hicar7::common::to_hex(uibc_body(key, packet)); };
  auto touch = [](Touch::Action a, std::vector<Point> pts) {
    return Touch{a, std::move(pts), 64, 64};
  };

  CHECK_THROWS(StateError, encoder.encode(touch(Touch::Action::MOVE, {{0, 1, 1}})));  // 没按下不能移动
  CHECK_THROWS(StateError, encoder.encode(touch(Touch::Action::UP, {{0, 1, 1}})));    // 没按下不能抬起
  CHECK_EQ(body(encoder.encode(touch(Touch::Action::DOWN, {{0, 1, 2}}))),
           std::string("00000701000001000200"));
  CHECK_THROWS(StateError, encoder.encode(touch(Touch::Action::DOWN, {{1, 3, 4}})));  // 按着时不能再按下
  // 第二根手指加进来：MOVE 带两个点。
  CHECK_EQ(body(encoder.encode(touch(Touch::Action::MOVE, {{0, 1, 2}, {1, 3, 4}}))),
           std::string("02000b0200000100020100030004"));
  // 0 号抬起：MOVE 里只剩 1 号。
  CHECK_EQ(body(encoder.encode(touch(Touch::Action::MOVE, {{1, 5, 6}}))),
           std::string("02000701010005000600"));
  CHECK_THROWS(RangeError, encoder.encode(touch(Touch::Action::UP, {{1, 5, 6}, {2, 7, 8}})));
  CHECK_THROWS(StateError, encoder.encode(touch(Touch::Action::UP, {{0, 1, 2}})));
  // 被拒的事件没有改变状态：1 号照样能抬起，坐标用这次给的。
  CHECK_EQ(body(encoder.encode(touch(Touch::Action::UP, {{1, 9, 9}}))),
           std::string("01000701010009000900"));
  CHECK_THROWS(StateError, encoder.encode(touch(Touch::Action::MOVE, {{1, 9, 9}})));
  CHECK_TRUE(encoder.release().empty());

  // 收尾：只发 1 个点的 UP（快照里编号最小的那个，原位置）。
  encoder.encode(touch(Touch::Action::DOWN, {{3, 10, 11}}));
  encoder.encode(touch(Touch::Action::MOVE, {{3, 10, 11}, {1, 20, 21}}));
  const std::vector<Bytes> released = encoder.release();
  CHECK_EQ(released.size(), std::size_t{1});
  CHECK_EQ(body(released[0]), std::string("01000701010014001500"));
  CHECK_TRUE(encoder.release().empty());
}

HICAR7_TEST(uibc_release_order_and_clear) {
  const Bytes key(16, 0);
  RepeatRandom rnd(Bytes(16, 0));
  int source = 7;
  const std::set<std::string> events = {"left_point_down", "left_point_up", "left_move",
                                        "left_key_down", "left_key_up"};
  UibcEncoder encoder(key, rnd, events, {}, &source);
  encoder.encode(Key{Key::Action::DOWN, 10, 0});
  encoder.encode(Key{Key::Action::DOWN, 20, 0});
  encoder.encode(Key{Key::Action::DOWN, 10, 1});
  encoder.encode(Touch{Touch::Action::DOWN, {{0, 1, 1}}, 4, 4});
  // 上游这里看的是**解密后的整段明文**（FF×6 ‖ 正文），下标不减去 6。
  std::vector<Bytes> released;
  for (const Bytes& p : encoder.release()) {
    released.push_back(AesCtr(key).open(p.data(), p.size(), 4, p.size() - 4));
  }
  CHECK_EQ(released.size(), std::size_t{3});
  CHECK_EQ(released[0][6], std::uint8_t{1});
  // 键按首次按下的逆序抬起：先 20，再 10（带最后一次的修饰位 1）。
  CHECK_EQ(released[1][11], std::uint8_t{20});
  CHECK_EQ(released[2][11], std::uint8_t{10});
  CHECK_EQ(released[2][17], std::uint8_t{1});
  CHECK_TRUE(encoder.release().empty());

  Bytes key2(16, 0);
  RepeatRandom rnd2(Bytes(16, 0));
  UibcEncoder encoder2(key2, rnd2, events, {}, &source);
  encoder2.encode(Key{Key::Action::DOWN, 30, 0});
  encoder2.clear();
  CHECK_TRUE(encoder2.release().empty());
}
