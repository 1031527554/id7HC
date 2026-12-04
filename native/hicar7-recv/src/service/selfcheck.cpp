// SPDX-License-Identifier: GPL-3.0-only
// 服务自检（--selfcheck）：在**车机上一条命令**跑通已移植的各个模块，用公开向量核对。
//
// 为什么需要它：离线测试是在开发机上跑的（10887 checks），但实机的 glibc、字节序、
// 文件系统、/dev/shm、时间源都可能不一样。上车第一件事应该是"这套移植在这台机器上还对不对"，
// 而不是直接去连手机。
//
// 覆盖面：common（CRC/EA/JSON/UTF-8/Base64）、crypto（SHA-256/HMAC/HKDF/AES-GCM/MODP/X25519/Ed25519）、
// nearby（carInfo/TLV/帧/消息）、dmsdp（会话帧）、media（帧文件写读）。
#include "service/selfcheck.h"

#include <cstdio>
#include <string>
#include <vector>

#include "auth/aes_gcm.h"
#include "auth/ed25519.h"
#include "auth/hkdf.h"
#include "auth/modp.h"
#include "auth/x25519.h"
#include "common/aes.h"
#include "common/byte_reader.h"
#include "common/byte_writer.h"
#include "common/bytes.h"
#include "common/crc16_arc.h"
#include "common/ea.h"
#include "common/error.h"
#include "common/identity.h"
#include "common/json.h"
#include "common/sha256.h"
#include "common/utf8.h"
#include "dmsdp/framing.h"
#include "media/frame_file.h"
#include "nearby/car_info.h"
#include "nearby/frame.h"
#include "nearby/frame_decoder.h"
#include "nearby/socket_messages.h"
#include "nearby/tlv.h"

namespace hicar7::service {
namespace {

using common::Bytes;
using common::to_hex;

struct Report {
  int checks = 0;
  int failures = 0;
  void ok(bool condition, const std::string& what) {
    ++checks;
    if (condition) {
      std::printf("  ok   %s\n", what.c_str());
    } else {
      ++failures;
      std::printf("  FAIL %s\n", what.c_str());
    }
  }
  void equal_hex(const Bytes& got, const std::string& want, const std::string& what) {
    const std::string text = to_hex(got);
    ++checks;
    if (text == want) {
      std::printf("  ok   %s\n", what.c_str());
    } else {
      ++failures;
      std::printf("  FAIL %s\n       got  %s\n       want %s\n", what.c_str(), text.c_str(),
                  want.c_str());
    }
  }
};

Bytes hx(const char* hex) { return common::from_hex(hex); }

void check_common(Report& r) {
  std::printf("[common]\n");
  const std::string check = "123456789";
  r.ok(common::Crc16Arc::compute(reinterpret_cast<const std::uint8_t*>(check.data()), check.size()) ==
           0xBB3D,
       "CRC-16/ARC 公开校验值 0xBB3D");

  const int values[] = {0, 127, 128, 300, 268435455};
  bool ea_ok = true;
  for (int v : values) {
    common::ByteWriter w;
    w.ea(v);
    const Bytes encoded = w.to_bytes(); // 具名：ByteReader 不持有缓冲区
    common::ByteReader reader(encoded);
    if (reader.ea() != v) ea_ok = false;
  }
  r.ok(ea_ok, "EA 变长整数往返（含边界值）");

  const common::JsonValue doc = common::JsonCodec::parse("{\"k\": \"中文\", \"n\": 2}", "自检");
  r.ok(common::JsonCodec::encode_compact(doc) == "{\"k\":\"中文\",\"n\":2}", "JSON 解析与紧凑输出");

  bool utf8_rejected = false;
  try {
    const Bytes bad = hx("eda080"); // 代理项码位
    (void)common::Utf8::decode_strict(bad);
  } catch (const common::Utf8Error&) {
    utf8_rejected = true;
  }
  r.ok(utf8_rejected, "严格 UTF-8 拒绝代理项码位");

  const Bytes plain = {'f', 'o', 'o', 'b', 'a', 'r'};
  r.ok(common::base64_encode(plain) == "Zm9vYmFy" &&
           common::base64_decode("Zm9vYmFy") == plain,
       "Base64 RFC 4648 往返");
}

void check_crypto(Report& r) {
  std::printf("[crypto]\n");
  r.equal_hex(common::Sha256::hash(std::string("abc")),
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
              "SHA-256(\"abc\")");

  const Bytes hmac_key(20, 0x0b);
  const Bytes hmac_data = {'H', 'i', ' ', 'T', 'h', 'e', 'r', 'e'};
  r.equal_hex(common::Sha256::hmac(hmac_key, hmac_data),
              "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7",
              "HMAC-SHA256（RFC 4231 用例 1）");

  r.equal_hex(auth::Hkdf::sha256(hx("0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b"),
                                 hx("000102030405060708090a0b0c"), hx("f0f1f2f3f4f5f6f7f8f9"), 42),
              "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf"
              "34007208d5b887185865",
              "HKDF-SHA256（RFC 5869 A.1）");

  const Bytes zero_key(16, 0);
  const Bytes zero_iv(12, 0);
  const Bytes zero_block(16, 0);
  r.equal_hex(auth::AesGcm::encrypt(zero_key, zero_iv, Bytes{}, zero_block),
              "0388dace60b6a392f328c2b971b2fe78ab6e47d42cec13bdf53a67b21257bddf",
              "AES-128-GCM（McGrew-Viega 用例 2）");

  // AES-128 单块（FIPS-197 C.1）：key 000102…0f，明文 00112233…ff
  const Bytes fips_key = hx("000102030405060708090a0b0c0d0e0f");
  const Bytes fips_plain = hx("00112233445566778899aabbccddeeff");
  std::uint8_t fips_out[16] = {0};
  const common::Aes128 aes(fips_key.data(), fips_key.size());
  aes.encrypt_block(fips_plain.data(), fips_out);
  r.equal_hex(Bytes(fips_out, fips_out + 16), "69c4e0d86a7b0430d8cdb78070b4c55a",
              "AES-128 单块（FIPS-197 C.1）");

  // MODP：2^16 mod p3072 == 65536（小指数，快；注意指数是 0x10 不是 0x0100）
  const Bytes modp = auth::Modp::mod_pow(hx("02"), hx("10"));
  r.ok(modp.size() == auth::Modp::LENGTH_3072, "MODP-3072 输出为 384 字节定长");
  r.ok(auth::Modp::is_valid_public_value(hx("02")), "MODP-3072：2 是合法公钥值");
  r.ok(to_hex(Bytes(modp.end() - 2, modp.end())) == "0000" &&
           to_hex(Bytes(modp.end() - 3, modp.end() - 2)) == "01",
       "MODP-3072：2^16 == 65536（末三字节 01 00 00）");

  // X25519 RFC 7748 §5.2 第 1 条
  const Bytes x_scalar =
      hx("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4");
  const Bytes x_u = hx("e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c");
  r.equal_hex(auth::X25519::scalarmult(x_scalar, x_u),
              "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552",
              "X25519（RFC 7748 §5.2）");

  // Ed25519 RFC 8032 §7.1 TEST 1（空消息）
  const Bytes seed = hx("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60");
  std::uint8_t public_key[32] = {0};
  auth::Ed25519::public_key(public_key, seed.data());
  std::uint8_t signature[64] = {0};
  auth::Ed25519::sign(signature, seed.data(), nullptr, 0);
  r.equal_hex(Bytes(public_key, public_key + 32),
              "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a",
              "Ed25519 公钥（RFC 8032 TEST 1）");
  r.ok(auth::Ed25519::verify(public_key, nullptr, 0, signature),
       "Ed25519 验签（RFC 8032 TEST 1，空消息）");
}

void check_nearby(Report& r) {
  std::printf("[nearby]\n");
  const common::HostIdentity host =
      common::HostIdentity::make("ABCDEF", "01", "OpenHC", "OpenHC Car");
  const Bytes device_id(32, 0x11);
  const Bytes bluetooth = hx("aabbccddeeff");
  const nearby::CarInfo info =
      nearby::CarInfo::create(host, device_id, bluetooth, "192.168.66.100", 41000);
  const Bytes encoded = info.encode();
  const nearby::CarInfo parsed = nearby::CarInfo::parse(encoded);
  r.ok(encoded.size() == static_cast<std::size_t>(nearby::CarInfo::LENGTH) &&
           parsed.port() == 41000 && parsed.sub_model_id() == 1,
       "carInfo 91 字节往返");

  const Bytes tlv = nearby::encode_tlv(6, hx("0102"));
  const std::vector<nearby::Tlv> parsed_tlvs = nearby::Tlv::parse_all(tlv);
  r.ok(parsed_tlvs.size() == 1 && parsed_tlvs[0].tag() == 6 &&
           to_hex(parsed_tlvs[0].value_copy()) == "0102",
       "TLV 编解码往返");

  const nearby::NearbyFrame frame = nearby::NearbyFrame::plain(3, hx("a1a2a3"));
  const Bytes wire = frame.encode();
  nearby::NearbyFrameDecoder decoder;
  decoder.feed(wire);
  const std::optional<nearby::NearbyFrame> back = decoder.next();
  r.ok(back.has_value() && back->outer_type() == 3 && !back->is_encrypted(),
       "nearby 明文帧编码 → 拆帧往返");

  nearby::SocketRequest request;
  request.channel = 1;
  request.business_id = 19;
  request.protocol = 2;
  const Bytes request_wire = nearby::SocketMessages::encode_request(request);
  const nearby::SocketRequest request_back = nearby::SocketMessages::parse_request(request_wire);
  r.ok(request_back.business_id == 19 && request_back.channel == 1,
       "nearby socket 请求（业务 19）往返");
}

void check_dmsdp(Report& r) {
  std::printf("[dmsdp]\n");
  const Bytes payload = hx("0102030405");
  const Bytes framed = dmsdp::SessionFrames::encode(dmsdp::SessionFrames::MODULE_SESSION, payload);
  dmsdp::SessionFrameDecoder decoder;
  decoder.append(framed);
  const std::optional<dmsdp::SessionFrame> frame = decoder.next();
  r.ok(frame.has_value() && to_hex(frame->payload) == "0102030405",
       "dmsdp 会话帧编码 → 拆帧往返");
  const Bytes reply = dmsdp::SessionFrames::negotiation_reply(41000);
  r.ok(!reply.empty(), "dmsdp 协商应答可编码");
}

void check_media(Report& r) {
  std::printf("[media]\n");
  const std::string path = "/tmp/hicar7-selfcheck-frame.bin";
  media::VideoGeometry geometry;
  geometry.width = 64;
  geometry.height = 48;
  const std::size_t size = media::frame_bytes(geometry);
  {
    media::VideoFrameWriter writer(path, geometry);
    for (int i = 1; i <= 3; ++i) {
      Bytes frame(size, static_cast<std::uint8_t>(0x20 + i));
      writer.write_frame(frame);
    }
    r.ok(writer.seq() == 3 && writer.slot() == 0, "帧文件写入：seq=3 slot=0（nslot=3）");
  }
  media::VideoFrameReader reader(path);
  Bytes frame;
  const bool header_ok = reader.read_header();
  const bool frame_ok = reader.read_frame(frame);
  r.ok(header_ok && frame_ok && reader.seq() == 3 && reader.slot() == 0 &&
           !frame.empty() && frame[0] == 0x23 && frame.back() == 0x23,
       "帧文件读回：头合法、内容一致");
  r.ok(media::is_valid_video_path("/dev/shm/mgu-video-hicar7") &&
           !media::is_valid_video_path("/tmp/x"),
       "帧文件路径契约校验");
  std::remove(path.c_str());
}

} // namespace

int run_selfcheck() {
  std::printf("hicar7-recv selfcheck：在**本机**核对已移植模块（不连手机、不碰车机状态）\n");
  Report report;
  // 每个区块单独兜住异常：诊断工具**绝不能因为某个模块抛异常就 abort**——
  // 那样在车机上只能看到 core dumped，看不到其它区块的结论。
  struct Section {
    const char* name;
    void (*fn)(Report&);
  };
  const Section sections[] = {{"common", check_common},
                              {"crypto", check_crypto},
                              {"nearby", check_nearby},
                              {"dmsdp", check_dmsdp},
                              {"media", check_media}};
  for (const Section& section : sections) {
    const int before = report.failures;
    try {
      section.fn(report);
    } catch (const std::exception& e) {
      ++report.failures;
      std::printf("  FAIL %s 区块抛出异常：%s\n", section.name, e.what());
    } catch (...) {
      ++report.failures;
      std::printf("  FAIL %s 区块抛出未知异常\n", section.name);
    }
    if (report.failures == before) std::printf("  -> %s 区块通过\n", section.name);
  }
  std::printf("\n%d checks, %d failures\n", report.checks, report.failures);
  if (report.failures == 0) {
    std::printf("selfcheck: OK\n");
    return 0;
  }
  std::printf("selfcheck: FAILED\n");
  return 1;
}

} // namespace hicar7::service
