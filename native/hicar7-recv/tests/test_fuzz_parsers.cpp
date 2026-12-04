// SPDX-License-Identifier: GPL-3.0-only
// 面向"网络输入"的解析器模糊测试（**确定性种子**，可重放）。
//
// 服务是 root 常驻进程、监听外部连接：任何解析器收到垃圾都不能崩、不能无界增长、只能抛**约定的**
// 异常类型。这里对每个字节级入口喂几千组随机/位翻转输入，断言：
//   ① 只有 MalformedMessage / RangeError 能逃出来（其它异常一律算失败）
//   ② 拆帧器的缓冲有界（吃过量数据后不得无限堆积）
//   ③ 返回值的边界可信（长度要么是 -1/负，要么在格式允许的上限内）
//   ④ 同一种子两次运行结果完全一致（可重放，失败能复现）
#include "check.h"
#include "common/bytes.h"
#include "common/ea.h"
#include "common/error.h"
#include "common/json.h"
#include "dmsdp/audio/audio_depacketizer.h"
#include "dmsdp/framing.h"
#include "hisight/control_framing.h"
#include "nearby/car_info.h"
#include "nearby/frame_decoder.h"
#include "nearby/tlv.h"

#include <cstddef>
#include <cstdint>
#include <string>

using hicar7::common::Bytes;
using hicar7::common::Ea;
using hicar7::common::JsonCodec;
using hicar7::common::MalformedMessage;
using hicar7::common::RangeError;

namespace {

/* xorshift64*：小而确定的伪随机，便于"同一种子完全复现"。 */
class Rng {
public:
  explicit Rng(std::uint64_t seed) : state_(seed == 0 ? 0x9E3779B97F4A7C15ull : seed) {}
  std::uint64_t next() {
    std::uint64_t x = state_;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    state_ = x;
    return x * 0x2545F4914F6CDD1Dull;
  }
  std::uint8_t byte() { return static_cast<std::uint8_t>(next() >> 24); }
  std::size_t below(std::size_t bound) { return bound == 0 ? 0 : static_cast<std::size_t>(next() % bound); }

private:
  std::uint64_t state_;
};

Bytes random_bytes(Rng& rng, std::size_t max_len) {
  const std::size_t length = rng.below(max_len + 1);
  Bytes out(length);
  for (std::size_t i = 0; i < length; ++i) out[i] = rng.byte();
  return out;
}

/* 约定内异常 = 可接受；其它一律算失败（会直接让 CHECK 失败）。 */
bool tolerated(const char* what) {
  try {
    throw;
  } catch (const MalformedMessage&) {
    return true;
  } catch (const RangeError&) {
    return true;
  } catch (...) {
    (void)what;
    return false;
  }
}

struct Digest {
  std::uint64_t accepted = 0;
  std::uint64_t rejected = 0;
  std::uint64_t bytes_out = 0;
  std::uint64_t unexpected = 0;
  bool operator==(const Digest& other) const {
    return accepted == other.accepted && rejected == other.rejected && bytes_out == other.bytes_out &&
           unexpected == other.unexpected;
  }
};

constexpr int kIterations = 1500;

/* 拆帧器统一跑法：随机长度、按 1..7 字节分块喂，边喂边取帧。
   各拆帧器的入口/缓冲查询名字不同（feed/append、buffered/has_partial），所以用两个可调用对象适配。 */
template <typename Decoder, typename Feed, typename Buffered>
Digest fuzz_frame_decoder(std::uint64_t seed, Feed feed, Buffered buffered) {
  Rng rng(seed);
  Digest digest;
  for (int iter = 0; iter < kIterations; ++iter) {
    Decoder decoder;
    const Bytes input = random_bytes(rng, 400);
    std::size_t at = 0;
    while (at < input.size()) {
      const std::size_t take = 1 + rng.below(7);
      const std::size_t available = input.size() - at;
      const std::size_t chunk = take < available ? take : available;
      try {
        feed(decoder, input, at, chunk);
        for (;;) {
          auto item = decoder.next();
          if (!item) break;
          digest.accepted += 1;
          digest.bytes_out += 8;
        }
      } catch (...) {
        if (tolerated("frame decoder")) {
          digest.rejected += 1;
        } else {
          digest.unexpected += 1;
        }
      }
      at += chunk;
      if (buffered(decoder) > 1024 * 1024) {
        digest.unexpected += 1; // 缓冲无界 = 内存会被喂爆
        break;
      }
    }
  }
  return digest;
}

const auto kNearbyFeed = [](hicar7::nearby::NearbyFrameDecoder& decoder, const Bytes& data,
                            std::size_t at, std::size_t length) {
  decoder.feed(data.data(), data.size(), at, length);
};
const auto kBuffered = [](const auto& decoder) { return decoder.buffered(); };

const auto kAppendFeed = [](auto& decoder, const Bytes& data, std::size_t at, std::size_t length) {
  decoder.append(data.data(), data.size(), at, length);
};
const auto kPartialAsSize = [](const auto& decoder) { return decoder.has_partial() ? std::size_t{1} : std::size_t{0}; };

} // namespace

HICAR7_TEST(fuzz_nearby_frame_decoder_only_throws_typed) {
  const Digest digest =
      fuzz_frame_decoder<hicar7::nearby::NearbyFrameDecoder>(0xC0FFEEull, kNearbyFeed, kBuffered);
  CHECK_EQ(digest.unexpected, 0u);
  CHECK_TRUE(digest.accepted + digest.rejected > 0);
}

HICAR7_TEST(fuzz_dmsdp_session_frame_decoder_only_throws_typed) {
  const Digest digest = fuzz_frame_decoder<hicar7::dmsdp::SessionFrameDecoder>(0xDEADBEEFull, kAppendFeed,
                                                                             kPartialAsSize);
  CHECK_EQ(digest.unexpected, 0u);
}

HICAR7_TEST(fuzz_hisight_control_frame_decoder_only_throws_typed) {
  const Digest digest = fuzz_frame_decoder<hicar7::hisight::ControlFrameDecoder>(0x5EED1234ull,
                                                                                kAppendFeed, kBuffered);
  CHECK_EQ(digest.unexpected, 0u);
}

HICAR7_TEST(fuzz_is_replayable_for_a_seed) {
  // 同一种子两次跑必须完全一致——否则失败无法复现，模糊测试就没意义
  const Digest first =
      fuzz_frame_decoder<hicar7::nearby::NearbyFrameDecoder>(0x12345678ull, kNearbyFeed, kBuffered);
  const Digest second =
      fuzz_frame_decoder<hicar7::nearby::NearbyFrameDecoder>(0x12345678ull, kNearbyFeed, kBuffered);
  CHECK_TRUE(first == second);
  const Digest other =
      fuzz_frame_decoder<hicar7::nearby::NearbyFrameDecoder>(0x87654321ull, kNearbyFeed, kBuffered);
  CHECK_TRUE(!(other == first)); // 不同种子应当走出不同的路径（否则说明根本没喂进去）
}

HICAR7_TEST(fuzz_tlv_and_car_info_parsers) {
  Rng rng(0xABCDEF01ull);
  std::uint64_t unexpected = 0;
  std::uint64_t parsed = 0;
  for (int iter = 0; iter < kIterations; ++iter) {
    const Bytes input = random_bytes(rng, 200);
    try {
      const auto values = hicar7::nearby::Tlv::parse_all(input);
      parsed += values.size();
    } catch (...) {
      if (!tolerated("tlv")) unexpected += 1;
    }
    try {
      (void)hicar7::nearby::CarInfo::parse(input);
    } catch (...) {
      if (!tolerated("car_info")) unexpected += 1;
    }
  }
  CHECK_EQ(unexpected, 0u);
  CHECK_TRUE(parsed > 0);
}

HICAR7_TEST(fuzz_json_parser_only_throws_malformed) {
  Rng rng(0x0BADF00Dull);
  std::uint64_t unexpected = 0;
  std::uint64_t parsed = 0;
  for (int iter = 0; iter < kIterations; ++iter) {
    const Bytes raw = random_bytes(rng, 160);
    const std::string text(raw.begin(), raw.end());
    try {
      (void)JsonCodec::parse(text, "fuzz");
      parsed += 1;
    } catch (const MalformedMessage&) {
      // 正常：垃圾就该被明确拒绝
    } catch (...) {
      unexpected += 1;
    }
  }
  CHECK_EQ(unexpected, 0u);

  // 合法 JSON 的位翻转：要么解析成功，要么明确拒绝，绝不别的
  const std::string seed = "{\"op\":\"status\",\"input\":{\"x\":0.5},\"list\":[1,2,3]}";
  for (int iter = 0; iter < kIterations; ++iter) {
    std::string mutated = seed;
    if (!mutated.empty()) {
      mutated[rng.below(mutated.size())] = static_cast<char>(rng.byte());
    }
    try {
      (void)JsonCodec::parse(mutated, "fuzz");
      parsed += 1;
    } catch (const MalformedMessage&) {
    } catch (...) {
      unexpected += 1;
    }
  }
  CHECK_EQ(unexpected, 0u);
  CHECK_TRUE(parsed > 0);
}

HICAR7_TEST(fuzz_ea_decoder_stays_consistent) {
  Rng rng(0xFEEDFACEull);
  std::uint64_t unexpected = 0;
  std::uint64_t decoded = 0;
  std::uint64_t need_more = 0;
  std::uint64_t unterminated = 0;
  for (int iter = 0; iter < kIterations; ++iter) {
    const Bytes input = random_bytes(rng, 12);
    try {
      const std::int64_t packed = Ea::decode(input.data(), input.size(), 0, input.size());
      // Ea::decode **不抛异常**，用哨兵表示"数据不够/没有终止位"——必须先判哨兵再解包，
      // 否则会把 -1/-2 当成 packed 值（value_of/size_of 会给出垃圾）：
      if (packed == Ea::NEED_MORE) {
        need_more += 1;
        continue;
      }
      if (packed == Ea::UNTERMINATED) {
        unterminated += 1;
        continue;
      }
      decoded += 1;
      CHECK_TRUE(Ea::size_of(packed) >= 1);
      CHECK_TRUE(Ea::size_of(packed) <= Ea::MAX_BYTES);
      CHECK_TRUE(Ea::size_of(packed) <= static_cast<int>(input.size()));
      CHECK_TRUE(Ea::value_of(packed) >= 0);
      CHECK_TRUE(Ea::value_of(packed) <= Ea::MAX_VALUE);
    } catch (...) {
      if (!tolerated("ea")) unexpected += 1;
    }
  }
  CHECK_EQ(unexpected, 0u);
  CHECK_TRUE(decoded > 0);
  CHECK_TRUE(need_more > 0);      // 随机短输入必然出现"还要等数据"
  CHECK_TRUE(unterminated > 0);   // 4 字节都没有终止位的那条路径也要真的走到
}

HICAR7_TEST(fuzz_audio_static_parsers_respect_bounds) {
  // 只喂**公开**的静态入口（其余长度解析是私有的，由 audio 切片自己的 44 个用例覆盖）
  using hicar7::dmsdp::audio::Adts;
  using hicar7::dmsdp::audio::PcmProbe;
  Rng rng(0x13572468ull);
  std::uint64_t unexpected = 0;
  std::uint64_t looked = 0;
  for (int iter = 0; iter < kIterations; ++iter) {
    const Bytes input = random_bytes(rng, 96);
    if (input.empty()) continue;
    const std::uint8_t* data = input.data();
    const std::size_t length = input.size();
    try {
      if (Adts::looks_like(data, 0, length)) {
        const int frame = Adts::frame_length(data, 0, length);
        // ADTS 帧长只能是 -1（不合法）或 7..8191（格式上限）
        CHECK_TRUE(frame == -1 || (frame >= 7 && frame <= 8191));
        looked += 1;
      }
      (void)PcmProbe::looks_like_pcm(data, 0, length, 2);
      (void)PcmProbe::can_judge(length, 2);
    } catch (...) {
      if (!tolerated("audio statics")) unexpected += 1;
    }
  }
  CHECK_EQ(unexpected, 0u);
  (void)looked;
}
