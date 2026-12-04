// SPDX-License-Identifier: GPL-3.0-only
// 向量回放器：读 TSV，逐条驱动 C++ 实现并与期望值逐字节比对。
//
// 两条来源共用这条路径：
//   1) 手工种子向量：tools/vectors/make_common_tsv.py 生成 tests/vectors/common.tsv
//   2) **机器导出向量**：oracle（JVM 侧直接调用 OpenHC 实现）导出 JSON，
//      由 tools/vectors/oracle_to_tsv.py 转成 tests/vectors/oracle-common.tsv
//
// TSV 格式（# 开头为注释，空行忽略）：suite<TAB>case<TAB>input<TAB>expected<TAB>note
//
// suite 一览：
//   crc16            input=十六进制字节            expected=CRC 值（4 位小写十六进制）
//   crc16_window     input=十六进制字节:offset:len  expected=CRC 值
//   ea_encode        input=十进制                  expected=十六进制字节
//   ea_size          input=十进制                  expected=十进制字节数
//   ea_decode        input=十六进制字节            expected=十进制值 | NEED_MORE | UNTERMINATED
//   tohex_lower      input=十六进制字节            expected=小写十六进制文本
//   tohex_upper      input=十六进制字节            expected=大写十六进制文本
//   hex_roundtrip    input=十六进制字节            expected=十六进制字节
//   hex_error        input=任意文本                expected=ERROR（必须抛 RangeError）
//   b64_encode       input=十六进制字节            expected=Base64 文本
//   b64_decode       input=Base64 文本的 ASCII 字节（十六进制）expected=十六进制字节
//   b64_decode_text  input=Base64 文本            expected=十六进制字节
//   b64_error        input=任意文本                expected=ERROR（必须抛 RangeError）
//   ipv4_canonical   input=IPv4 文本               expected=YES | NO
//   utf8_decode      input=十六进制字节            expected=解码结果的十六进制
//   utf8_error       input=十六进制字节            expected=ERROR（必须抛 Utf8Error）
//   json_compact     input=JSON 文本               expected=紧凑 JSON 文本
//   json_error       input=JSON 文本               expected=ERROR（必须抛 MalformedMessage）
//   hisight_depacketize
//                    input=整段视频流（十六进制，逐字节喂入）
//                    expected=error 或 ok[|packets=N][|f;<rtp>;<first>;<last>;<pts>;<nal.nal>;<eshex>]...
//                    密钥固定用上游 TestSupport 的 00..0f
//   aes_block        input=<key>:<明文>            expected=密文（AES-128 单块，FIPS-197）
//   aes_ctr          input=<key>:<IV>:<明文>       expected=密文（SP 800-38A F.5.1）
//   aes_cfb_enc      input=<key>:<IV>:<明文>       expected=密文（SP 800-38A F.3.13）
//   aes_cfb_dec      input=<key>:<IV>:<密文>       expected=明文（SP 800-38A F.3.14）
//   sha256           input=十六进制字节            expected=摘要十六进制
//   hmac_sha256      input=<密钥hex>:<数据hex>     expected=MAC 十六进制
//   ── auth（切片：core/auth 密码学；常量出处见 tools/vectors/oracle_auth_tsv.py）──
//   hkdf_sha256      input=<ikm>|<salt>|<info>|<len>       expected=输出十六进制
//   aes_gcm_encrypt  input=<key>|<nonce>|<aad>|<plain>     expected=密文||16 字节标签
//   aes_gcm_decrypt  input=<key>|<nonce>|<aad>|<ct||tag>   expected=明文十六进制 | FAIL（标签不符/长度不足返回空）
//   x25519_pub       input=<私钥>                           expected=公钥十六进制
//   x25519_agree     input=<私钥>|<对端私钥>                expected=共享秘密（对端公钥由对端私钥导出）
//   ed25519_pub      input=<种子>                           expected=公钥十六进制
//   ed25519_sign     input=<种子>|<消息>                    expected=签名十六进制（R‖S，确定性）
//   ed25519_verify   input=<公钥>|<消息>|<签名>             expected=YES | NO
//   modp_pow         input=<底数>|<指数>                    expected=384 字节定长大端十六进制
//   modp_valid       input=<值>                             expected=YES | NO（1 < v < p-1）
//   auth_encrypt_payload  input=<key>|<aad>|<nonce>|<plain> expected=nonce‖密文‖标签（nonce 取自固定随机源）
//   auth_decrypt_payload  input=<key>|<aad>|<max>|<payload> expected=明文十六进制 | FAIL（超长/标签不符返回空）
//   padded16         input=<字节>                           expected=补零到 16 字节后的十六进制
//   draw             input=<固定随机块>                      expected=同一块（校验随机源取数）
//   nearby_const     input=常量名                  expected=十进制值
//   carinfo_encode   input=modelhex:subdec:devicehex:bthex:ip:port  expected=十六进制字节
//   carinfo_parse    input=十六进制字节            expected=ip:port/sub
//   carinfo_error    input=十六进制字节            expected=ERROR（必须抛 MalformedMessage）
//   tlv_encode       input=tag:值十六进制          expected=十六进制字节
//   tlv_parse        input=十六进制字节            expected=tag:值十六进制（多条用 ; 连接）
//   tlv_parse_tags   input=十六进制字节            expected=tag;tag;...
//   tlv_error        input=十六进制字节            expected=ERROR
//   frame_encode_plain input=外层类型:载荷十六进制 expected=十六进制字节
//   frame_seal       input=密钥组:外层类型:明文十六进制:种子十六进制  expected=十六进制字节
//   frame_open       input=密钥组:帧十六进制       expected=明文载荷十六进制
//   frame_decode     input=帧十六进制              expected=outer=N,flag=N,enc=bool,payload=hex
//   frame_decode_error input=帧十六进制            expected=ERROR
//   cipher_root      input=密钥组(16|24)           expected=derivedRoot 十六进制
//   cipher_encrypt   input=密钥组:种子十六进制:明文十六进制  expected=密文十六进制
//   cipher_decrypt   input=密钥组:种子十六进制:密文十六进制  expected=明文十六进制
//   reader_error     input=<op>:<十六进制字节>     expected=ERROR（必须抛 MalformedMessage）
//                    op ∈ {u8,u16be,u16le,u32be,u32le,ea,bytes1,skip1}
#include "auth/aes_gcm.h"
#include "auth/ed25519.h"
#include "auth/hkdf.h"
#include "auth/modp.h"
#include "auth/random.h"
#include "auth/x25519.h"
#include "common/aes.h"
#include "common/aes_cfb.h"
#include "common/aes_ctr.h"
#include "common/byte_reader.h"
#include "common/byte_writer.h"
#include "common/bytes.h"
#include "common/crc16_arc.h"
#include "common/ea.h"
#include "common/error.h"
#include "common/identity.h"
#include "common/ipv4_text.h"
#include "common/json.h"
#include "common/sha256.h"
#include "common/utf8.h"
#include "hisight/access_unit.h"
#include "hisight/video_depacketizer.h"
#include "nearby/car_info.h"
#include "nearby/frame.h"
#include "nearby/frame_cipher.h"
#include "nearby/frame_decoder.h"
#include "nearby/tlv.h"

#include "check.h"

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::vector<std::string> split_tabs(const std::string& line) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : line) {
    if (c == '\t') {
      out.push_back(cur);
      cur.clear();
    } else if (c != '\r') {
      cur.push_back(c);
    }
  }
  out.push_back(cur);
  return out;
}

std::string trim(const std::string& s) {
  std::size_t b = 0;
  std::size_t e = s.size();
  while (b < e && (s[b] == ' ' || s[b] == '\t')) ++b;
  while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t')) --e;
  return s.substr(b, e - b);
}

std::string crc_hex(std::uint16_t crc) {
  char buf[8];
  std::snprintf(buf, sizeof(buf), "%04x", crc);
  return std::string(buf);
}

// "<hex>:<offset>:<length>"
bool split_window(const std::string& spec, std::string& hex, std::size_t& offset, std::size_t& length) {
  const std::size_t a = spec.find(':');
  if (a == std::string::npos) return false;
  const std::size_t b = spec.find(':', a + 1);
  if (b == std::string::npos) return false;
  hex = spec.substr(0, a);
  offset = static_cast<std::size_t>(std::stoul(spec.substr(a + 1, b - a - 1)));
  length = static_cast<std::size_t>(std::stoul(spec.substr(b + 1)));
  return true;
}

std::string bytes_to_text(const hicar7::common::Bytes& b) {
  return std::string(b.begin(), b.end());
}

// 向量里用 "16"/"24" 指代 TestSupport.kt 的合成密钥材料。
hicar7::common::NearbyKeyMaterial key_material(const std::string& spec) {
  auto inc = [](int start, int n) {
    hicar7::common::Bytes out(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
      out[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(start + i);
    }
    return out;
  };
  if (spec == "16") {
    return hicar7::common::NearbyKeyMaterial(inc(0x00, 16), inc(0x10, 16), inc(0x20, 16));
  }
  if (spec == "24") {
    return hicar7::common::NearbyKeyMaterial(inc(0x40, 24), inc(0x60, 24), inc(0x80, 24));
  }
  throw hicar7::common::RangeError("未知密钥组: " + spec);
}

std::vector<std::string> split_char(const std::string& text, char sep) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : text) {
    if (c == sep) {
      out.push_back(cur);
      cur.clear();
    } else {
      cur.push_back(c);
    }
  }
  out.push_back(cur);
  return out;
}

std::vector<std::string> split_colon(const std::string& s) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : s) {
    if (c == ':') {
      out.push_back(cur);
      cur.clear();
    } else {
      cur.push_back(c);
    }
  }
  out.push_back(cur);
  return out;
}

} // namespace

int main(int argc, char** argv) {
  // 先跑镜像上游的单元测试，再回放向量；两者任一失败则整体失败。
  const int unit_rc = ::check::run_all();
  std::printf("\n---- vector replay ----\n");

  std::vector<std::string> paths;
  for (int i = 1; i < argc; ++i) paths.emplace_back(argv[i]);
  if (paths.empty()) {
    if (const char* env = std::getenv("HICAR7_VECTORS")) {
      paths.emplace_back(env);
    } else {
      paths.emplace_back("tests/vectors/common.tsv");
    }
  }

  int total_cases = 0;
  int total_failures = 0;

  for (const std::string& path : paths) {
    std::ifstream in(path);
    if (!in) {
      std::fprintf(stderr, "cannot open vector file: %s\n", path.c_str());
      return 2;
    }

    int cases = 0;
    int failures = 0;
    std::string line;
    int lineno = 0;
    while (std::getline(in, line)) {
      ++lineno;
      const std::string t = trim(line);
      if (t.empty() || t[0] == '#') continue;
      std::vector<std::string> f = split_tabs(line);
      while (f.size() < 5) f.emplace_back();
      const std::string suite = trim(f[0]);
      const std::string case_name = trim(f[1]);
      const std::string input = trim(f[2]);
      const std::string expected = trim(f[3]);
      const std::string note = trim(f[4]);
      ++cases;
      const std::string where = path + ":" + std::to_string(lineno) + " [" + suite + "/" + case_name + "]";
      std::string got;
      bool failed = false;
      std::string why;

      try {
        using namespace hicar7::common;
        using hicar7::hisight::AccessUnit;
        using hicar7::hisight::VideoDepacketizer;
        if (suite == "crc16") {
          const Bytes data = from_hex(input);
          got = crc_hex(Crc16Arc::compute(data.data(), data.size()));
        } else if (suite == "crc16_window") {
          std::string hex;
          std::size_t off = 0;
          std::size_t len = 0;
          if (!split_window(input, hex, off, len)) {
            failed = true;
            why = "bad crc16_window spec";
          } else {
            const Bytes data = from_hex(hex);
            got = crc_hex(Crc16Arc::compute(data.data(), data.size(), off, len));
          }
        } else if (suite == "ea_encode") {
          got = to_hex(Ea::encode(std::stoi(input)));
        } else if (suite == "ea_size") {
          got = std::to_string(Ea::encoded_size(std::stoi(input)));
        } else if (suite == "ea_decode") {
          const Bytes data = from_hex(input);
          const std::int64_t packed = Ea::decode(data.data(), data.size(), 0, data.size());
          if (packed == Ea::NEED_MORE) {
            got = "NEED_MORE";
          } else if (packed == Ea::UNTERMINATED) {
            got = "UNTERMINATED";
          } else {
            got = std::to_string(Ea::value_of(packed));
          }
        } else if (suite == "tohex_lower") {
          got = to_hex(from_hex(input));
        } else if (suite == "tohex_upper") {
          got = to_hex(from_hex(input), true);
        } else if (suite == "hex_roundtrip") {
          got = to_hex(from_hex(input));
        } else if (suite == "hex_error") {
          bool threw = false;
          try {
            (void)from_hex(input);
          } catch (const RangeError&) {
            threw = true;
          }
          got = threw ? "ERROR" : "NO_ERROR";
        } else if (suite == "b64_encode") {
          const Bytes data = from_hex(input);
          got = base64_encode(data);
        } else if (suite == "b64_decode") {
          // input 是 Base64 文本的 ASCII 字节
          got = to_hex(base64_decode(bytes_to_text(from_hex(input))));
        } else if (suite == "b64_decode_text") {
          got = to_hex(base64_decode(input));
        } else if (suite == "b64_error") {
          bool threw = false;
          try {
            (void)base64_decode(input);
          } catch (const RangeError&) {
            threw = true;
          }
          got = threw ? "ERROR" : "NO_ERROR";
        } else if (suite == "ipv4_canonical") {
          got = Ipv4Text::is_canonical(input) ? "YES" : "NO";
        } else if (suite == "utf8_decode") {
          const Bytes data = from_hex(input);
          const std::string text = Utf8::decode_strict(data);
          got = to_hex(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
        } else if (suite == "utf8_error") {
          bool threw = false;
          try {
            const Bytes data = from_hex(input);
            (void)Utf8::decode_strict(data);
          } catch (const Utf8Error&) {
            threw = true;
          }
          got = threw ? "ERROR" : "NO_ERROR";
        } else if (suite == "json_compact") {
          got = JsonCodec::encode_compact(JsonCodec::parse(input, "向量"));
        } else if (suite == "json_error") {
          bool threw = false;
          try {
            (void)JsonCodec::parse(input, "向量");
          } catch (const MalformedMessage&) {
            threw = true;
          }
          got = threw ? "ERROR" : "NO_ERROR";
        } else if (suite == "json_compact_hex") {
          // oracle 的 JSON 向量是十六进制字节进、十六进制字节出
          const std::string text = bytes_to_text(from_hex(input));
          got = to_hex(JsonCodec::encode_to_utf8(JsonCodec::parse(text, "向量")));
        } else if (suite == "json_keys") {
          const JsonValue obj = JsonCodec::parse_object(bytes_to_text(from_hex(input)), "向量");
          for (std::size_t i = 0; i < obj.members().size(); ++i) {
            if (i != 0) got.push_back(',');
            got += obj.members()[i].first;
          }
        } else if (suite == "json_error_hex") {
          bool threw = false;
          try {
            (void)JsonCodec::parse(bytes_to_text(from_hex(input)), "向量");
          } catch (const MalformedMessage&) {
            threw = true;
          }
          got = threw ? "ERROR" : "NO_ERROR";
        } else if (suite == "json_object_error_hex") {
          bool threw = false;
          try {
            (void)JsonCodec::parse_object(bytes_to_text(from_hex(input)), "向量");
          } catch (const MalformedMessage&) {
            threw = true;
          }
          got = threw ? "ERROR" : "NO_ERROR";
        } else if (suite == "aes_block" || suite == "aes_ctr" || suite == "aes_cfb_enc" ||
                   suite == "aes_cfb_dec") {
          const std::vector<std::string> parts = split_colon(input);
          if (suite == "aes_block") {
            if (parts.size() != 2) {
              failed = true;
              why = "aes_block 需要 <key>:<明文>";
            } else {
              const Bytes key = from_hex(parts[0]);
              const Bytes in = from_hex(parts[1]);
              const Aes128 aes(key.data(), key.size());
              Bytes out(16);
              aes.encrypt_block(in.data(), out.data());
              got = to_hex(out);
            }
          } else {
            if (parts.size() != 3) {
              failed = true;
              why = "需要 <key>:<IV>:<数据>";
            } else {
              const Bytes key = from_hex(parts[0]);
              const Bytes iv = from_hex(parts[1]);
              const Bytes data = from_hex(parts[2]);
              if (suite == "aes_ctr") {
                const AesCtr ctr(key);
                Bytes out(data.size());
                ctr.transform(iv.data(), iv.size(), 0, data.data(), data.size(), 0, data.size(),
                              out.data(), out.size(), 0);
                got = to_hex(out);
              } else if (suite == "aes_cfb_enc") {
                got = to_hex(AesCfb::encrypt(key, iv, data));
              } else {
                got = to_hex(AesCfb::decrypt(key, iv, data));
              }
            }
          }
        } else if (suite == "sha256") {
          got = to_hex(hicar7::common::Sha256::hash(from_hex(input)));
        } else if (suite == "hmac_sha256") {
          const std::vector<std::string> f2 = split_char(input, ':');
          got = to_hex(hicar7::common::Sha256::hmac(from_hex(f2[0]), from_hex(f2[1])));
        } else if (suite == "hkdf_sha256") {
          const std::vector<std::string> p = split_char(input, '|');
          if (p.size() != 4) {
            failed = true;
            why = "hkdf_sha256 需要 ikm|salt|info|len";
          } else {
            got = to_hex(hicar7::auth::Hkdf::sha256(from_hex(p[0]), from_hex(p[1]), from_hex(p[2]),
                                                    static_cast<std::size_t>(std::stoul(p[3]))));
          }
        } else if (suite == "aes_gcm_encrypt") {
          const std::vector<std::string> p = split_char(input, '|');
          if (p.size() != 4) {
            failed = true;
            why = "aes_gcm_encrypt 需要 key|nonce|aad|plain";
          } else {
            got = to_hex(hicar7::auth::AesGcm::encrypt(from_hex(p[0]), from_hex(p[1]), from_hex(p[2]),
                                                       from_hex(p[3])));
          }
        } else if (suite == "aes_gcm_decrypt") {
          const std::vector<std::string> p = split_char(input, '|');
          if (p.size() != 4) {
            failed = true;
            why = "aes_gcm_decrypt 需要 key|nonce|aad|cipher_and_tag";
          } else {
            const std::optional<Bytes> out = hicar7::auth::AesGcm::decrypt(
                from_hex(p[0]), from_hex(p[1]), from_hex(p[2]), from_hex(p[3]));
            got = out ? to_hex(*out) : "FAIL";
          }
        } else if (suite == "x25519_pub") {
          got = to_hex(hicar7::auth::X25519::base(from_hex(input)));
        } else if (suite == "x25519_agree") {
          const std::vector<std::string> p = split_char(input, '|');
          if (p.size() != 2) {
            failed = true;
            why = "x25519_agree 需要 私钥|对端私钥";
          } else {
            const Bytes peer_pub = hicar7::auth::X25519::base(from_hex(p[1]));
            got = to_hex(hicar7::auth::X25519::scalarmult(from_hex(p[0]), peer_pub));
          }
        } else if (suite == "ed25519_pub") {
          const Bytes seed = from_hex(input);
          std::uint8_t pub[32];
          hicar7::auth::Ed25519::public_key(pub, seed.data());
          got = to_hex(pub, 32);
        } else if (suite == "ed25519_sign") {
          const std::vector<std::string> p = split_char(input, '|');
          if (p.size() != 2) {
            failed = true;
            why = "ed25519_sign 需要 种子|消息";
          } else {
            const Bytes seed = from_hex(p[0]);
            const Bytes msg = from_hex(p[1]);
            std::uint8_t sig[64];
            hicar7::auth::Ed25519::sign(sig, seed.data(), msg.data(), msg.size());
            got = to_hex(sig, 64);
          }
        } else if (suite == "ed25519_verify") {
          const std::vector<std::string> p = split_char(input, '|');
          if (p.size() != 3) {
            failed = true;
            why = "ed25519_verify 需要 公钥|消息|签名";
          } else {
            const Bytes pub = from_hex(p[0]);
            const Bytes msg = from_hex(p[1]);
            const Bytes sig = from_hex(p[2]);
            const bool ok = hicar7::auth::Ed25519::verify(pub.data(), msg.data(), msg.size(),
                                                          sig.data());
            got = ok ? "YES" : "NO";
          }
        } else if (suite == "modp_pow") {
          const std::vector<std::string> p = split_char(input, '|');
          if (p.size() != 2) {
            failed = true;
            why = "modp_pow 需要 底数|指数";
          } else {
            got = to_hex(hicar7::auth::Modp::mod_pow(from_hex(p[0]), from_hex(p[1])));
          }
        } else if (suite == "modp_valid") {
          got = hicar7::auth::Modp::is_valid_public_value(from_hex(input)) ? "YES" : "NO";
        } else if (suite == "auth_encrypt_payload") {
          const std::vector<std::string> p = split_char(input, '|');
          if (p.size() != 4) {
            failed = true;
            why = "auth_encrypt_payload 需要 key|aad|nonce|plain";
          } else {
            // nonce 由随机源给出：这里用固定随机源喂上游那一段 nonce
            hicar7::auth::FixedRandom rnd({from_hex(p[2])});
            got = to_hex(hicar7::auth::encrypt_payload(from_hex(p[0]), from_hex(p[3]), from_hex(p[1]), rnd));
          }
        } else if (suite == "auth_decrypt_payload") {
          const std::vector<std::string> p = split_char(input, '|');
          if (p.size() != 4) {
            failed = true;
            why = "auth_decrypt_payload 需要 key|aad|max|payload";
          } else {
            const std::optional<Bytes> out = hicar7::auth::decrypt_payload(
                from_hex(p[0]), from_hex(p[3]), from_hex(p[1]),
                static_cast<std::size_t>(std::stoul(p[2])));
            got = out ? to_hex(*out) : "FAIL";
          }
        } else if (suite == "padded16") {
          got = to_hex(hicar7::auth::padded16(from_hex(input)));
        } else if (suite == "draw") {
          const Bytes chunk = from_hex(input);
          hicar7::auth::FixedRandom rnd({chunk});
          got = to_hex(rnd.next(chunk.size()));
        } else if (suite == "nearby_const") {
          if (input == "carinfo_length") {
            got = std::to_string(hicar7::nearby::CarInfo::LENGTH);
          } else if (input == "carinfo_host_ip_length") {
            got = std::to_string(hicar7::nearby::CarInfo::HOST_IP_LENGTH);
          } else {
            failed = true;
            why = "unknown nearby_const: " + input;
          }
        } else if (suite == "carinfo_encode") {
          const std::vector<std::string> f2 = split_char(input, ':');
          if (f2.size() != 6) {
            failed = true;
            why = "carinfo_encode 需要 6 段";
          } else {
            const hicar7::nearby::CarInfo info(from_hex(f2[0]), std::stoi(f2[1]), from_hex(f2[2]),
                                               from_hex(f2[3]), f2[4], std::stoi(f2[5]));
            got = to_hex(info.encode());
          }
        } else if (suite == "carinfo_parse") {
          const hicar7::nearby::CarInfo info = hicar7::nearby::CarInfo::parse(from_hex(input));
          got = info.host_ip() + ":" + std::to_string(info.port()) + "/" +
                std::to_string(info.sub_model_id());
        } else if (suite == "carinfo_error") {
          bool threw = false;
          try {
            (void)hicar7::nearby::CarInfo::parse(from_hex(input));
          } catch (const MalformedMessage&) {
            threw = true;
          }
          got = threw ? "ERROR" : "NO_ERROR";
        } else if (suite == "tlv_encode") {
          const std::size_t colon = input.find(':');
          const int tag = std::stoi(input.substr(0, colon));
          const Bytes value = colon == std::string::npos ? Bytes() : from_hex(input.substr(colon + 1));
          got = to_hex(hicar7::nearby::encode_tlv(tag, value));
        } else if (suite == "tlv_parse" || suite == "tlv_parse_tags") {
          const std::vector<hicar7::nearby::Tlv> items = hicar7::nearby::Tlv::parse_all(from_hex(input));
          for (std::size_t i = 0; i < items.size(); ++i) {
            if (i != 0) got.push_back(';');
            got += std::to_string(items[i].tag());
            if (suite == "tlv_parse") {
              got.push_back(':');
              got += to_hex(items[i].value());
            }
          }
        } else if (suite == "tlv_error") {
          bool threw = false;
          try {
            (void)hicar7::nearby::Tlv::parse_all(from_hex(input));
          } catch (const MalformedMessage&) {
            threw = true;
          }
          got = threw ? "ERROR" : "NO_ERROR";
        } else if (suite == "frame_encode_plain") {
          const std::size_t colon = input.find(':');
          const int outer = std::stoi(input.substr(0, colon));
          const Bytes payload = colon == std::string::npos ? Bytes() : from_hex(input.substr(colon + 1));
          got = to_hex(hicar7::nearby::NearbyFrame::plain(outer, payload).encode());
        } else if (suite == "frame_seal") {
          const std::vector<std::string> f2 = split_char(input, ':');
          const hicar7::nearby::NearbyFrameCipher cipher(key_material(f2[0]));
          const hicar7::nearby::NearbyFrame frame =
              cipher.seal(std::stoi(f2[1]), from_hex(f2[2]), from_hex(f2[3]));
          got = to_hex(frame.encode());
        } else if (suite == "frame_open") {
          const std::size_t colon = input.find(':');
          const hicar7::nearby::NearbyFrameCipher cipher(key_material(input.substr(0, colon)));
          hicar7::nearby::NearbyFrameDecoder decoder;
          const Bytes frame_bytes = from_hex(input.substr(colon + 1));
          decoder.feed(frame_bytes);
          const auto frame = decoder.next();
          if (!frame) {
            failed = true;
            why = "frame_open: 拆帧失败";
          } else {
            got = to_hex(cipher.open(*frame));
          }
        } else if (suite == "frame_decode" || suite == "frame_decode_error") {
          hicar7::nearby::NearbyFrameDecoder decoder;
          const Bytes frame_bytes = from_hex(input);
          decoder.feed(frame_bytes);
          bool threw = false;
          std::optional<hicar7::nearby::NearbyFrame> frame;
          try {
            frame = decoder.next();
          } catch (const MalformedMessage&) {
            threw = true;
          }
          if (suite == "frame_decode_error") {
            got = threw ? "ERROR" : "NO_ERROR";
          } else if (threw || !frame) {
            failed = true;
            why = threw ? "frame_decode: 意外抛错" : "frame_decode: 数据不足";
          } else {
            got = "outer=" + std::to_string(frame->outer_type()) + ",flag=" +
                  std::to_string(frame->flag()) + ",enc=" +
                  (frame->is_encrypted() ? "true" : "false") + ",payload=" + to_hex(frame->payload());
          }
        } else if (suite == "cipher_root") {
          const hicar7::nearby::NearbyFrameCipher cipher(key_material(input));
          got = to_hex(cipher.derived_root());
        } else if (suite == "cipher_encrypt" || suite == "cipher_decrypt") {
          const std::vector<std::string> f2 = split_char(input, ':');
          const hicar7::nearby::NearbyFrameCipher cipher(key_material(f2[0]));
          const Bytes seed = from_hex(f2[1]);
          const Bytes data = from_hex(f2[2]);
          got = to_hex(suite == "cipher_encrypt" ? cipher.encrypt(data, seed) : cipher.decrypt(data, seed));
        } else if (suite == "hisight_depacketize") {
          // 视频拆包：整段流逐字节喂入（与 oracle 的生成方式一致），再按上游 TestSupport 的 00..0f 密钥
          const Bytes key = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
          std::vector<std::string> frames;
          std::int64_t packets = 0;
          bool threw = false;
          {
            VideoDepacketizer video(key, [&frames](const AccessUnit& u) {
              std::string nal;
              const std::vector<int> types = u.nal_types();
              for (std::size_t i = 0; i < types.size(); ++i) {
                if (i != 0) nal.push_back('.');
                nal += std::to_string(types[i]);
              }
              frames.push_back(std::to_string(u.rtp_timestamp) + ";" + std::to_string(u.first_sequence) +
                               ";" + std::to_string(u.last_sequence) + ";" + std::to_string(u.pts90k) +
                               ";" + nal + ";" + to_hex(u.copy_bytes()));
            });
            try {
              const Bytes stream = from_hex(input);
              for (std::size_t i = 0; i < stream.size(); ++i) {
                video.feed(stream.data(), stream.size(), i, 1);
              }
              video.finish();
            } catch (const std::exception&) {
              threw = true;
            }
            packets = video.packets_received();
          }
          got = threw ? "error" : "ok";
          if (!threw) {
            got += "|packets=" + std::to_string(packets);
            for (const std::string& f : frames) got += "|f;" + f;
          }
        } else if (suite == "reader_error") {
          const std::size_t colon = input.find(':');
          const std::string op = colon == std::string::npos ? input : input.substr(0, colon);
          const std::string hex = colon == std::string::npos ? std::string() : input.substr(colon + 1);
          const Bytes data = from_hex(hex);
          ByteReader r(data);
          bool threw = false;
          try {
            if (op == "u8") {
              (void)r.u8();
            } else if (op == "u16be") {
              (void)r.u16_be();
            } else if (op == "u16le") {
              (void)r.u16_le();
            } else if (op == "u32be") {
              (void)r.u32_be();
            } else if (op == "u32le") {
              (void)r.u32_le();
            } else if (op == "ea") {
              (void)r.ea();
            } else if (op == "bytes1") {
              (void)r.bytes(1);
            } else if (op == "skip1") {
              r.skip(1);
            } else {
              failed = true;
              why = "unknown reader_error op: " + op;
            }
          } catch (const MalformedMessage&) {
            threw = true;
          }
          if (!failed) got = threw ? "ERROR" : "NO_ERROR";
        } else {
          failed = true;
          why = "unknown suite: " + suite;
        }
      } catch (const std::exception& e) {
        failed = true;
        why = std::string("exception: ") + e.what();
      }

      if (!failed && got != expected) {
        failed = true;
        why = "got=" + got + " expected=" + expected;
      }
      if (failed) {
        ++failures;
        std::fprintf(stderr, "FAIL %s: %s  %s\n", where.c_str(), why.c_str(), note.c_str());
      }
    }

    std::printf("vectors: %s\n", path.c_str());
    std::printf("vector cases: %d, failures: %d\n", cases, failures);
    total_cases += cases;
    total_failures += failures;
  }

  std::printf("TOTAL vector cases: %d, failures: %d\n", total_cases, total_failures);
  return (unit_rc == 0 && total_failures == 0) ? 0 : 1;
}
