// SPDX-License-Identifier: GPL-3.0-only
// 镜像 OpenHC (GPL-3.0-only) core/nearby 的 Kotlin 测试（切片 5）：
//   TestSupport.kt（对照向量）、EncodingTest.kt、CipherTest.kt、CarInfoTest.kt、FrameTest.kt、
//   WifiSetupTest.kt 的 WifiChannels / WifiConnectionInfo 部分。
// 期望值逐条照抄上游；随机用例用本地确定性 PRNG（C++ 没有 java.util.Random）。
#include "common/aes_cfb.h"
#include "common/bytes.h"
#include "common/error.h"
#include "common/identity.h"
#include "common/sha256.h"
#include "nearby/car_info.h"
#include "nearby/frame.h"
#include "nearby/frame_cipher.h"
#include "nearby/frame_decoder.h"
#include "nearby/tlv.h"
#include "nearby/wifi.h"

#include "check.h"

#include <cstdint>
#include <string>
#include <vector>

using hicar7::common::BluetoothAddress;
using hicar7::common::Bytes;
using hicar7::common::DeviceId;
using hicar7::common::HostIdentity;
using hicar7::common::MalformedMessage;
using hicar7::common::NearbyKeyMaterial;
using hicar7::common::RangeError;
using hicar7::common::Sha256;
using hicar7::common::StateError;
using hicar7::common::to_hex;
using hicar7::nearby::CarInfo;
using hicar7::nearby::NearbyFrame;
using hicar7::nearby::NearbyFrameCipher;
using hicar7::nearby::NearbyFrameDecoder;
using hicar7::nearby::Tlv;
using hicar7::nearby::WifiChannels;
using hicar7::nearby::WifiConnectionInfo;
using hicar7::nearby::WifiLinkMessages;
using hicar7::nearby::WifiMode;

namespace {

Bytes hex(const char* text) { return hicar7::common::from_hex(text); }

// start 起连续 n 个递增字节。
Bytes incrementing(int start, int n) {
  Bytes out(static_cast<std::size_t>(n));
  for (int i = 0; i < n; ++i) out[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(start + i);
  return out;
}

// 合成明文：第 i 个字节 = (i × mul + add) mod 256。
Bytes pattern(int n, int mul = 7, int add = 3) {
  Bytes out(static_cast<std::size_t>(n));
  for (int i = 0; i < n; ++i) {
    out[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>((i * mul + add) & 0xFF);
  }
  return out;
}

NearbyKeyMaterial keys16() { return NearbyKeyMaterial(incrementing(0x00, 16), incrementing(0x10, 16), incrementing(0x20, 16)); }
NearbyKeyMaterial keys24() { return NearbyKeyMaterial(incrementing(0x40, 24), incrementing(0x60, 24), incrementing(0x80, 24)); }

const char* DERIVED_ROOT_16 = "35323f3c393633303d3a3734313e3b38";
const char* DERIVED_ROOT_24 = "a5a2b7b4b1a6a3a0adaaa7a4a1aeaba8b5b2afaca9b6b3b0";

Bytes seed0() { return incrementing(0x01, 8); }
Bytes seedA() { return incrementing(0xA1, 8); }
Bytes seedB() { return incrementing(0xB1, 8); }

// CFB 对照：长度 0,1,15,16,17,31,32,36,100，明文 = pattern(长度)，种子 = seed0
const char* CFB_16[] = {
    "",
    "0b",
    "0b9518028b5bf87c033caf121c8f83",
    "0b9518028b5bf87c033caf121c8f83d1",
    "0b9518028b5bf87c033caf121c8f83d192",
    "0b9518028b5bf87c033caf121c8f83d1927f99f864d62bf5a8c2fcb99cd446",
    "0b9518028b5bf87c033caf121c8f83d1927f99f864d62bf5a8c2fcb99cd4469d",
    "0b9518028b5bf87c033caf121c8f83d1927f99f864d62bf5a8c2fcb99cd4469dffb7ac5a",
    "0b9518028b5bf87c033caf121c8f83d1927f99f864d62bf5a8c2fcb99cd4469dffb7ac5adde14c84aca8d496c5a5eb7702d7d417ac35dd16d746370bb7c829fad87be40b6dfc78d17220ad14b9b5e1ad7c81000edda770a0de025f6eaf21f7945a73e045",
};
const char* CFB_16_SEED_A = "50215051aa45a48716015c63db8b2b9477336018c80dec00ce9c4abb6e4b248fcc545c22c5df4d49";
const char* CFB_24_SEED_A = "d29ea4e2624f52ef2267f0743c06341ec01584fc34efc1192297694c5a7d07ad71d02e9ec90f36f2";
const int CFB_LENGTHS[] = {0, 1, 15, 16, 17, 31, 32, 36, 100};
const char* CFB_24[] = {
    "",
    "0c",
    "0c1040e3e4d4742bd1d293e5666348",
    "0c1040e3e4d4742bd1d293e56663485c",
    "0c1040e3e4d4742bd1d293e56663485c8f",
    "0c1040e3e4d4742bd1d293e56663485c8fea3d4f329e4b053e708b154db1f9",
    "0c1040e3e4d4742bd1d293e56663485c8fea3d4f329e4b053e708b154db1f973",
    "0c1040e3e4d4742bd1d293e56663485c8fea3d4f329e4b053e708b154db1f973db6264a2",
    "0c1040e3e4d4742bd1d293e56663485c8fea3d4f329e4b053e708b154db1f973db6264a2e9bb77590cb97e541f4ff0217e1578ad5d4b0f2d99e62a25c013b6197649bffb33aa32d95ae8608df8a733dc5f977f9d93e943fff1ad016bf4409d7136e9905c",
};

const char* ENC_FRAME_24 = "7f80818a8188b1b2b3b4b5b6b7b89315fd0bd9f7fd86848e1541202544122d4d981779fa";

HostIdentity host1() { return HostIdentity::make("ABCDEF", "01", "OpenHC", "OpenHC Car"); }
HostIdentity host2() { return HostIdentity::make("123456", "78", "OpenHC", "OpenHC Car"); }
const char* BT_1 = "02:11:22:33:44:55";
const char* IP_1 = "192.168.66.123";
const int PORT_1 = 40001;
const char* DEVICE_ID_1 = "CD1C73F369C5FE0B80808D3D0335EAF7D99B2AB9FE15403DC621C166FBADCB6F";
const char* CAR_INFO_1 =
    "68776e65617262795b000100000101000001010103abcdef0201010320cd1c73f369c5fe0b80808d3d0335eaf7d99b2a"
    "b9fe15403dc621c166fbadcb6f0406021122334455060e3139322e3136382e36362e3132330704419c0000";
const char* BT_2 = "0A:1B:2C:3D:4E:5F";
const char* IP_2 = "10.123.200.254";
const int PORT_2 = 65535;
const char* DEVICE_ID_2 = "8B0B8B908B3F4A710D3E64AC50D1B5888415BCB858ABC4326990A99D0C12410E";
const char* CAR_INFO_2 =
    "68776e65617262795b00010000010100000101010312345602017803208b0b8b908b3f4a710d3e64ac50d1b5888415bc"
    "b858abc4326990a99d0c12410e04060a1b2c3d4e5f060e31302e3132332e3230302e3235340704ffff0000";
const char* DEVICE_ID_1_UNAVAILABLE = "091663FE36C73520BF769477343DCE2970328C50E05D70EEE1E91A618985D79B";

const char* CONNECT_ID_123456 = "7f808080888f863132333435364aac";
const char* PHONE_FIRST =
    "7f8080801b81818105838d3031323334353637383941420085810290db30313233343536373839414243444546303132"
    "333435363738394142434445463031323334353637383941424344454630313233343536373839414243444546262630"
    "26263026264645444342413938373635343332313026263192a7303132333435363738393a3b3c3d3e3f404142434445"
    "464748494a4b4c4d4e4f50515253545556343b";
const char* CAR_TLV7_SEED_A = "7f80818a8188a1a2a3a4a5a6a7a89382d20f1f19e2360d99f9b1b4194f14b8522fd49368";
const char* CAR_REPLY_SEED_B =
    "7f80818a8188b1b2b3b4b5b6b7b8c8de4e0aa701b4990d64d4a5f2c69194fd35c5ca84ae788b7df257d5fe4a812d9ed9"
    "59837d9cd78a7fe551d2f693b51238ec365eac5fd6e5de03f0737b4a529b864a61fccdce4ddfaa1a3d";
const char* CAR_REPLY_PLAIN =
    "7f808080c882810284c04344314337334633363943354645304238303830384433443033333545414637443939423241"
    "4239464531353430334443363231433136364642414443423646868100b0ab";
const char* PHONE_TLV8 = "7f80808093889130323a36363a37373a38383a39393a4141db21";
const char* PAYLOAD_TLV7 = "879130323a31313a32323a33333a34343a3535";
const char* PAYLOAD_REPLY =
    "82810284c043443143373346333639433546453042383038303844334430333335454146374439394232414239464531"
    "353430334443363231433136364642414443423646868101";

} // namespace

// ------------------------------------------------------------- SHA-256 / HMAC

HICAR7_TEST(sha256_standard_vectors) {
  // FIPS 180-4 / NIST 公开向量
  CHECK_EQ(to_hex(Sha256::hash(std::string("abc"))),
           std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
  CHECK_EQ(to_hex(Sha256::hash(std::string(""))),
           std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
  CHECK_EQ(to_hex(Sha256::hash(std::string(
               "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"))),
           std::string("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
}

HICAR7_TEST(hmac_sha256_rfc4231_vectors) {
  // RFC 4231 用例 1、2、6（用例 6 的密钥是 131 个 0xaa 字节）
  CHECK_EQ(to_hex(Sha256::hmac(hex("0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b"),
                               hex("4869205468657265"))),
           std::string("b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"));
  CHECK_EQ(to_hex(Sha256::hmac(hex("4a656665"), hex("7768617420646f2079612077616e7420666f72206e6f7468696e673f"))),
           std::string("5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"));
  const Bytes long_key(131, 0xAA);
  CHECK_EQ(to_hex(Sha256::hmac(
               long_key, hex("54657374205573696e67204c6172676572205468616e20426c6f636b2d53697a65204b6579202d2048617368"
                             "204b6579204669727374"))),
           std::string("60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54"));
}

// -------------------------------------------------- CarInfo / deviceId（CarInfoTest）

HICAR7_TEST(car_info_matches_reference) {
  const CarInfo one = CarInfo(hex("abcdef"), 0x01, hex(DEVICE_ID_1), hex("021122334455"), IP_1, PORT_1);
  CHECK_EQ(to_hex(one.encode()), std::string(CAR_INFO_1));
  CHECK_EQ(one.encode().size(), static_cast<std::size_t>(CarInfo::LENGTH));

  const CarInfo two = CarInfo(hex("123456"), 0x78, hex(DEVICE_ID_2), hex("0a1b2c3d4e5f"), IP_2, PORT_2);
  CHECK_EQ(to_hex(two.encode()), std::string(CAR_INFO_2));
}

HICAR7_TEST(car_info_layout_fields) {
  const CarInfo one = CarInfo(hex("abcdef"), 0x01, hex(DEVICE_ID_1), hex("021122334455"), IP_1, PORT_1);
  const Bytes bytes = one.encode();
  CHECK_EQ(std::string(bytes.begin(), bytes.begin() + 8), std::string("hwnearby"));
  CHECK_EQ(to_hex(Bytes(bytes.begin() + 8, bytes.begin() + 19)), std::string("5b00010000010100000101"));
  CHECK_EQ(to_hex(Bytes(bytes.begin() + 85, bytes.begin() + 91)), std::string("0704419c0000"));
}

HICAR7_TEST(device_id_matches_reference) {
  const std::string bt1 = BT_1;
  const std::string bt2 = BT_2;
  const std::string bt1_dash = "02-11-22-33-44-55";
  const std::string bt2_lower = "0a:1b:2c:3d:4e:5f";
  CHECK_EQ(DeviceId::hex(host1(), &bt1), std::string(DEVICE_ID_1));
  CHECK_EQ(DeviceId::hex(host2(), &bt2), std::string(DEVICE_ID_2));
  // 分隔符可以是 '-'，大小写都行
  CHECK_EQ(DeviceId::hex(host1(), &bt1_dash), std::string(DEVICE_ID_1));
  CHECK_EQ(DeviceId::hex(host2(), &bt2_lower), std::string(DEVICE_ID_2));
}

HICAR7_TEST(device_id_fallback_when_address_unavailable) {
  const std::string unavailable = BluetoothAddress::unavailable();
  const std::string all_zero = "00:00:00:00:00:00";
  CHECK_EQ(DeviceId::hex(host1(), &unavailable), std::string(DEVICE_ID_1_UNAVAILABLE));
  CHECK_EQ(DeviceId::hex(host1(), nullptr), std::string(DEVICE_ID_1_UNAVAILABLE));
  CHECK_EQ(DeviceId::hex(host1(), &all_zero), std::string(DEVICE_ID_1_UNAVAILABLE));
}

HICAR7_TEST(car_info_parse_round_trip) {
  const CarInfo info = CarInfo::parse(hex(CAR_INFO_2));
  CHECK_EQ(to_hex(info.model_id(), true), std::string("123456"));
  CHECK_EQ(info.sub_model_id(), 0x78);
  CHECK_EQ(to_hex(info.device_id(), true), std::string(DEVICE_ID_2));
  CHECK_EQ(to_hex(info.bluetooth_address()), std::string("0a1b2c3d4e5f"));
  CHECK_EQ(info.host_ip(), std::string(IP_2));
  CHECK_EQ(info.port(), PORT_2);
  CHECK_EQ(info.encode(), hex(CAR_INFO_2));
}

HICAR7_TEST(car_info_rejects_bad_host_ip) {
  const char* bad[] = {"192.168.66.1",   "192.168.66.1234", "192.168.066.10", "192.168.66.256",
                       "192.168.66.a",   "192.168.66. 1",   "0192.168.66.1",  ""};
  for (const char* ip : bad) {
    CHECK_THROWS(RangeError, CarInfo(hex("abcdef"), 1, hex(DEVICE_ID_1), hex("021122334455"), ip, PORT_1));
  }
}

HICAR7_TEST(car_info_rejects_bad_port_and_address) {
  const int bad_ports[] = {0, -1, 65536};
  for (int port : bad_ports) {
    CHECK_THROWS(RangeError, CarInfo(hex("abcdef"), 1, hex(DEVICE_ID_1), hex("021122334455"), IP_1, port));
  }
  const char* bad_bt[] = {"0A:1B:2C:3D:4E", "0A:1B:2C:3D:4E:5F:60", "zz:1b:2c:3d:4e:5f", "0A1B2C3D4E5F"};
  for (const char* bt : bad_bt) {
    const std::string text = bt;
    CHECK_THROWS(RangeError, DeviceId::hex(host1(), &text));
  }
}

HICAR7_TEST(car_info_parse_rejects_malformed) {
  const Bytes good = hex(CAR_INFO_1);
  CHECK_THROWS(MalformedMessage, CarInfo::parse(hex("00")));
  // 只改结构字节：魔数(0,7)、总长(8,9)、固定头(10)、各 TLV 的 tag 与长度、IP 文本、端口最高字节。
  // 改 TLV 的值本身（车型编号、deviceId、蓝牙地址）仍然是合法帧，所以那些下标不在这里。
  for (int i : {0, 7, 8, 9, 10, 19, 20, 24, 25, 27, 28, 61, 62, 69, 70, 71, 85, 86, 90}) {
    Bytes mutated = good;
    mutated[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(mutated[static_cast<std::size_t>(i)] ^ 0xFF);
    CHECK_THROWS(MalformedMessage, CarInfo::parse(mutated));
  }
  // 端口整段改成 0xFFFFFFFF：越界必须失败
  Bytes big_port = good;
  for (int i = 87; i <= 90; ++i) big_port[static_cast<std::size_t>(i)] = 0xFF;
  CHECK_THROWS(MalformedMessage, CarInfo::parse(big_port));
  // 缺少一个 TLV（把 tag 1 的 tag 改成 tag 2 → 变成重复 tag）
  Bytes duplicate = good;
  duplicate[19] = 0x02;
  CHECK_THROWS(MalformedMessage, CarInfo::parse(duplicate));
}

// ------------------------------------------------------------- EncodingTest（EA / TLV）

HICAR7_TEST(tlv_matches_reference_vectors) {
  CHECK_EQ(to_hex(hicar7::nearby::encode_tlv(15, Bytes{'1', '2', '3', '4', '5', '6'})),
           std::string("8f86313233343536"));
  CHECK_EQ(to_hex(hicar7::nearby::encode_tlv(6)), std::string("8680"));
  const Bytes long_tlv = hicar7::nearby::encode_tlv(200, pattern(130));
  CHECK_EQ(to_hex(Bytes(long_tlv.begin(), long_tlv.begin() + 4)), std::string("48810281"));
  CHECK_EQ(Bytes(long_tlv.begin() + 4, long_tlv.end()), pattern(130));
}

HICAR7_TEST(tlv_parse_keeps_order_and_duplicates) {
  hicar7::common::ByteWriter w;
  hicar7::nearby::write_tlv(w, 5, Bytes{2});
  hicar7::nearby::write_tlv(w, 1, Bytes{5});
  hicar7::nearby::write_tlv(w, 5);
  hicar7::nearby::write_tlv(w, 200, pattern(130));
  const std::vector<Tlv> items = Tlv::parse_all(w.to_bytes());
  CHECK_EQ(items.size(), std::size_t{4});
  if (items.size() == 4) {
    CHECK_EQ(items[0].tag(), 5);
    CHECK_EQ(items[1].tag(), 1);
    CHECK_EQ(items[2].tag(), 5);
    CHECK_EQ(items[3].tag(), 200);
    CHECK_EQ(items[0].length(), std::size_t{1});
    CHECK_EQ(items[2].length(), std::size_t{0});
    CHECK_EQ(items[3].length(), std::size_t{130});
    CHECK_EQ(items[3].value(), pattern(130));
  }
  CHECK_EQ(Tlv::parse_all(Bytes{}).size(), std::size_t{0});
}

HICAR7_TEST(tlv_parse_rejects_truncation) {
  CHECK_THROWS(MalformedMessage, Tlv::parse_all(hex("8185")));
  CHECK_THROWS(MalformedMessage, Tlv::parse_all(hex("818201")));
  CHECK_THROWS(MalformedMessage, Tlv::parse_all(hex("81")));
  CHECK_THROWS(MalformedMessage, Tlv::parse_all(hex("0000000081")));
  const Bytes five = hex("8181");
  CHECK_THROWS(MalformedMessage, Tlv::parse_all(five.data(), five.size(), 1, 5));
}

HICAR7_TEST(tlv_value_is_copied) {
  Bytes raw = {1, 2, 3};
  Tlv t(1, raw);
  raw[0] = 9;
  CHECK_EQ(t.value(), Bytes({1, 2, 3}));
  CHECK_EQ(t.value_copy(), Bytes({1, 2, 3}));
}

// ----------------------------------------------------------------- CipherTest

HICAR7_TEST(cipher_nist_cfb128_vector) {
  const Bytes key = hex("2b7e151628aed2a6abf7158809cf4f3c");
  const Bytes iv = hex("000102030405060708090a0b0c0d0e0f");
  const Bytes plain = hex(
      "6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51"
      "30c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710");
  const Bytes cipher = hex(
      "3b3fd92eb72dad20333449f8e83cfb4ac8a64537a0b3a93fcde3cdad9f1ce58b"
      "26751f67a3cbb140b1808cf187a4f4dfc04b05357c5d1c0eeac4c66f9ff7f2e6");
  CHECK_EQ(hicar7::common::AesCfb::encrypt(key, iv, plain), cipher);
  CHECK_EQ(hicar7::common::AesCfb::decrypt(key, iv, cipher), plain);
}

HICAR7_TEST(cipher_derived_root_matches_reference) {
  CHECK_EQ(to_hex(NearbyFrameCipher(keys16()).derived_root()), std::string(DERIVED_ROOT_16));
  CHECK_EQ(to_hex(NearbyFrameCipher(keys24()).derived_root()), std::string(DERIVED_ROOT_24));
}

HICAR7_TEST(cipher_payload_encryption_matches_reference) {
  const NearbyFrameCipher c16(keys16());
  for (std::size_t i = 0; i < sizeof(CFB_LENGTHS) / sizeof(CFB_LENGTHS[0]); ++i) {
    const int n = CFB_LENGTHS[i];
    const Bytes plain = pattern(n);
    CHECK_EQ(to_hex(c16.encrypt(plain, seed0())), std::string(CFB_16[i]));
    CHECK_EQ(c16.decrypt(hex(CFB_16[i]), seed0()), plain);
  }
  CHECK_EQ(to_hex(c16.encrypt(pattern(40, 13, 0x55), seedA())), std::string(CFB_16_SEED_A));

  const NearbyFrameCipher c24(keys24());
  for (std::size_t i = 0; i < sizeof(CFB_LENGTHS) / sizeof(CFB_LENGTHS[0]); ++i) {
    const int n = CFB_LENGTHS[i];
    const Bytes plain = pattern(n);
    CHECK_EQ(to_hex(c24.encrypt(plain, seed0())), std::string(CFB_24[i]));
    CHECK_EQ(c24.decrypt(hex(CFB_24[i]), seed0()), plain);
  }
  CHECK_EQ(to_hex(c24.encrypt(pattern(40, 13, 0x55), seedA())), std::string(CFB_24_SEED_A));
}

HICAR7_TEST(cipher_seal_and_open) {
  const NearbyFrameCipher cipher(keys24());
  const Bytes plain = hicar7::nearby::encode_tlv(7, Bytes(BT_1, BT_1 + 17));
  const NearbyFrame frame = cipher.seal(0, plain, seedB());
  CHECK_EQ(to_hex(frame.encode()), std::string(ENC_FRAME_24));
  CHECK_EQ(cipher.open(frame), plain);

  const NearbyFrameCipher c16(keys16());
  const NearbyFrame plain_frame = NearbyFrame::plain(4, Bytes{1, 2, 3});
  CHECK_EQ(c16.open(plain_frame), Bytes({1, 2, 3}));
}

HICAR7_TEST(cipher_rejects_short_key_material_and_bad_seed) {
  CHECK_THROWS(RangeError, NearbyKeyMaterial(Bytes(4), Bytes(4), Bytes(4)));
  const NearbyFrameCipher five(
      NearbyKeyMaterial(incrementing(0, 5), incrementing(5, 5), incrementing(10, 5)));
  CHECK_EQ(to_hex(five.encrypt(Bytes{1}, seed0())).size(), std::size_t{2});
  const NearbyFrameCipher cipher(keys16());
  CHECK_THROWS(RangeError, cipher.encrypt(Bytes{1}, Bytes(7)));
  CHECK_THROWS(RangeError, cipher.decrypt(Bytes{1}, Bytes(9)));
}

HICAR7_TEST(cipher_does_not_print_keys) {
  const std::string text = NearbyFrameCipher(keys16()).describe();
  CHECK_TRUE(text.find(std::string(DERIVED_ROOT_16).substr(0, 8)) == std::string::npos);
}

// ------------------------------------------------------------------ FrameTest

HICAR7_TEST(frame_encodes_plain_reference) {
  CHECK_EQ(to_hex(NearbyFrame::plain(0, Bytes{}).encode()), std::string("7f808080805d82"));
  CHECK_EQ(to_hex(NearbyFrame::plain(0, hex("313233343536")).encode()),
           std::string("7f80808086313233343536f77a"));
  CHECK_EQ(to_hex(NearbyFrame::plain(1, hex("010203")).encode()), std::string("7f81808083010203f157"));
  CHECK_EQ(to_hex(NearbyFrame::plain(132, hex("030a11181f262d343b424950575e656c737a8188")).encode()),
           std::string("7f0481808094030a11181f262d343b424950575e656c737a8188e9ce"));
}

HICAR7_TEST(frame_decodes_reference_frames) {
  struct Case {
    const char* frame_hex;
    int outer;
    int flag;
    bool encrypted;
    const char* payload;
  };
  const Case cases[] = {
      {CONNECT_ID_123456, 0, 0, false, "8f86313233343536"},
      {PHONE_FIRST, 0, 0, false,
       "818105838d3031323334353637383941420085810290db30313233343536373839414243444546303132333435363738"
       "394142434445463031323334353637383941424344454630313233343536373839414243444546262630262630262646"
       "45444342413938373635343332313026263192a7303132333435363738393a3b3c3d3e3f404142434445464748494a4b"
       "4c4d4e4f50515253545556"},
      {CAR_TLV7_SEED_A, 0, 1, true, "82d20f1f19e2360d99f9b1b4194f14b8522fd4"},
      {CAR_REPLY_PLAIN, 0, 0, false,
       "82810284c043443143373346333639433546453042383038303844334430333335454146374439394232414239464531"
       "353430334443363231433136364642414443423646868100"},
      {PHONE_TLV8, 0, 0, false, "889130323a36363a37373a38383a39393a4141"},
  };
  for (const Case& c : cases) {
    NearbyFrameDecoder decoder;
    decoder.feed(hex(c.frame_hex));
    const std::optional<NearbyFrame> frame = decoder.next();
    CHECK_TRUE(frame.has_value());
    if (frame) {
      CHECK_EQ(frame->outer_type(), c.outer);
      CHECK_EQ(frame->flag(), c.flag);
      CHECK_EQ(frame->is_encrypted(), c.encrypted);
      CHECK_EQ(to_hex(frame->payload()), std::string(c.payload));
      CHECK_TRUE(!decoder.next().has_value());
      CHECK_EQ(decoder.buffered(), std::size_t{0});
    }
  }
}

HICAR7_TEST(frame_decrypts_reference_frames) {
  const NearbyFrameCipher c16(keys16());
  CHECK_EQ(to_hex(c16.open(NearbyFrame::plain(0, hex("8f86313233343536")))), std::string("8f86313233343536"));
  NearbyFrameDecoder d1;
  d1.feed(hex(CAR_TLV7_SEED_A));
  const auto f1 = d1.next();
  CHECK_TRUE(f1.has_value());
  if (f1) CHECK_EQ(to_hex(c16.open(*f1)), std::string(PAYLOAD_TLV7));

  NearbyFrameDecoder d2;
  d2.feed(hex(CAR_REPLY_SEED_B));
  const auto f2 = d2.next();
  CHECK_TRUE(f2.has_value());
  if (f2) CHECK_EQ(to_hex(c16.open(*f2)), std::string(PAYLOAD_REPLY));
}

HICAR7_TEST(frame_decode_rejects_crc_mismatch_and_clears) {
  NearbyFrameDecoder decoder;
  decoder.feed(hex("7f8080808890863132333435364aac"));
  CHECK_THROWS(MalformedMessage, decoder.next());
  CHECK_EQ(decoder.buffered(), std::size_t{0});
}

HICAR7_TEST(frame_decode_waits_for_more_data) {
  NearbyFrameDecoder decoder;
  const Bytes full = hex(CONNECT_ID_123456);
  for (std::size_t cut = 1; cut < full.size(); ++cut) {
    NearbyFrameDecoder d;
    d.feed(full.data(), full.size(), 0, cut);
    const auto frame = d.next();
    CHECK_TRUE(!frame.has_value());
  }
  NearbyFrameDecoder d;
  d.feed(full.data(), full.size(), 0, full.size() - 1);
  CHECK_TRUE(!d.next().has_value());
  d.feed(full.data(), full.size(), full.size() - 1, 1);
  const auto frame = d.next();
  CHECK_TRUE(frame.has_value());
  if (frame) CHECK_EQ(frame->outer_type(), 0);
}

HICAR7_TEST(frame_decode_rejects_oversized_payload_and_flag) {
  // 载荷长度超过 maxPayload：手工造一帧头（0x7F, EA(0)=80, 标志段 80 80, 长度 EA 很大）
  NearbyFrameDecoder small(16);
  small.feed(hex("7f8080809f0102030405060708090a0b0c0d0e0f1011"));
  CHECK_THROWS(MalformedMessage, small.next());
  CHECK_EQ(small.buffered(), std::size_t{0});
}

// ---------------------------------------------------------------- WifiSetupTest

HICAR7_TEST(wifi_channel_frequency_conversion) {
  const int pairs[][2] = {{1, 2412}, {6, 2437}, {13, 2472}, {14, 2484}, {36, 5180}, {149, 5745}, {165, 5825}};
  for (const auto& p : pairs) {
    CHECK_EQ(WifiChannels::frequency_of(p[0]), p[1]);
    CHECK_EQ(WifiChannels::channel_of(p[1]).value_or(-1), p[0]);
  }
  CHECK_TRUE(!WifiChannels::channel_of(5746).has_value());
  CHECK_TRUE(!WifiChannels::channel_of(2400).has_value());
  CHECK_TRUE(!WifiChannels::channel_of(5955).has_value());
  CHECK_THROWS(RangeError, WifiChannels::frequency_of(0));
  CHECK_THROWS(RangeError, WifiChannels::frequency_of(15));
  CHECK_EQ(WifiChannels::bitmap_of({165, 36, 149}), (1ULL << 8) | (1ULL << 0) | (1ULL << 4));
  CHECK_EQ(WifiChannels::channels_of(WifiChannels::bitmap_of({165, 36, 149})), std::vector<int>({36, 149, 165}));
  CHECK_THROWS(RangeError, WifiChannels::bitmap_of({52}));
}

HICAR7_TEST(wifi_connection_info_formats) {
  const WifiConnectionInfo hotspot(WifiMode::Hotspot, "192.168.88.2", "OpenHC-1234", "0a:1b:2c:3d:4e:5f",
                                   "12345678", 5745, 41000, "192.168.88.1");
  CHECK_EQ(hotspot.encode(),
           std::string("192.168.88.2##OpenHC-1234\n0a:1b:2c:3d:4e:5f\n12345678\n5745\n1##version:3##41000##149##hicarApIp:192.168.88.1"));
  const WifiConnectionInfo direct(WifiMode::Direct, "192.168.49.2", "DIRECT-HC-ABCD", "02:11:22:33:44:55",
                                  "abcdefgh2345", 5745, 41000, "192.168.49.1");
  CHECK_EQ(direct.encode(),
           std::string("192.168.49.2##DIRECT-HC-ABCD\n02:11:22:33:44:55\nabcdefgh2345\n5745##version:3##41000##hicarApIp:192.168.49.1"));
  const WifiConnectionInfo back = WifiConnectionInfo::parse(hotspot.encode());
  CHECK_EQ(back.encode(), hotspot.encode());
  CHECK_TRUE(back.mode() == WifiMode::Hotspot);
  CHECK_EQ(back.port(), 41000);
  CHECK_EQ(back.hotspot_channel().value_or(-1), 149);
  CHECK_TRUE(!direct.hotspot_channel().has_value());
}

HICAR7_TEST(wifi_network_name_unquoted_and_backslashes_doubled) {
  // 网络名带引号与一个反斜杠：去掉首尾引号，编码时反斜杠写成两个，解析回来还是一个。
  const WifiConnectionInfo info(WifiMode::Direct, "192.168.49.2", "\"Car\\Net\"", "02:11:22:33:44:55",
                                "abcdefgh", 5745, 41000, "192.168.49.1");
  CHECK_EQ(info.ssid(), std::string("Car\\Net"));
  CHECK_TRUE(info.encode().find("Car\\\\Net") != std::string::npos);
  CHECK_EQ(WifiConnectionInfo::parse(info.encode()).ssid(), std::string("Car\\Net"));
  bool threw = false;
  try {
    (void)WifiConnectionInfo::parse("192.168.49.2##A\\B\n02:11:22:33:44:55\nabcdefgh\n5745##version:3##41000##hicarApIp:192.168.49.1");
  } catch (const MalformedMessage&) {
    threw = true;
  }
  CHECK_TRUE(threw);
}

HICAR7_TEST(wifi_connection_info_rejects_bad_fields) {
  auto hotspot = [](const std::string& ssid, const std::string& pass, int freq) {
    return WifiConnectionInfo(WifiMode::Hotspot, "192.168.88.2", ssid, "0a:1b:2c:3d:4e:5f", pass, freq, 41000, "192.168.88.1");
  };
  CHECK_THROWS(RangeError, hotspot("", "12345678", 5745));
  CHECK_THROWS(RangeError, hotspot("OpenHC-1234", "1234567", 5745));
  CHECK_THROWS(RangeError, hotspot("OpenHC-1234", "12345678", 5746));
  CHECK_THROWS(RangeError, hotspot("Open##HC", "12345678", 5745));
  CHECK_THROWS(RangeError, hotspot("Open\nHC", "12345678", 5745));
  CHECK_THROWS(RangeError,
               WifiConnectionInfo(WifiMode::Hotspot, "192.168.88.2", "n", "0a:1b:2c:3d:4e:5f", "12345678", 5745, 0, "192.168.88.1"));
  CHECK_THROWS(RangeError,
               WifiConnectionInfo(WifiMode::Hotspot, "192.168.88.2", "n", "0a:1b:2c:3d:4e", "12345678", 5745, 41000, "192.168.88.1"));
  CHECK_THROWS(RangeError,
               WifiConnectionInfo(WifiMode::Hotspot, "192.168.88.2", "n", "0a:1b:2c:3d:4e:5f:60", "12345678", 5745, 41000, "192.168.88.1"));
  // BSSID 大小写都被接受，但一律规范化成小写（上游先 lowercase 再校验）
  const WifiConnectionInfo upper(WifiMode::Hotspot, "192.168.88.2", "n", "0A:1B:2C:3D:4E:5F", "12345678", 5745, 41000, "192.168.88.1");
  CHECK_EQ(upper.bssid(), std::string("0a:1b:2c:3d:4e:5f"));
}

HICAR7_TEST(wifi_connection_info_parse_rejects_wrong_shape) {
  const char* bad[] = {
      "",
      "192.168.49.2##DIRECT-HC-ABCD\n02:11:22:33:44:55\nabcdefgh2345##version:3##41000##hicarApIp:192.168.49.1",
      "192.168.49.2##DIRECT-HC-ABCD\n02:11:22:33:44:55\nabcdefgh2345\n5745\n1##version:2##41000##hicarApIp:192.168.49.1",
      "192.168.49.2##DIRECT-HC-ABCD\n02:11:22:33:44:55\nabcdefgh2345\n5745\n1##version:3##41000##hicarApIp:192.168.49.1",
      "192.168.49.2##DIRECT-HC-ABCD\n02:11:22:33:44:55\nabcdefgh2345\n5745##version:3##41000##other:192.168.49.1",
      "192.168.49.2##DIRECT-HC-ABCD\n02:11:22:33:44:55\nabcdefgh2345\nx##version:3##41000##hicarApIp:192.168.49.1",
  };
  for (const char* text : bad) CHECK_THROWS(MalformedMessage, WifiConnectionInfo::parse(text));
}

HICAR7_TEST(wifi_phone_address_picked_in_same_subnet) {
  CHECK_EQ(WifiConnectionInfo::pick_phone_address("192.168.49.1"), std::string("192.168.49.2"));
  CHECK_EQ(WifiConnectionInfo::pick_phone_address("192.168.88.2"), std::string("192.168.88.3"));
  CHECK_EQ(WifiConnectionInfo::pick_phone_address("10.20.30.1", {"10.20.30.2", "10.20.30.3"}),
           std::string("10.20.30.4"));
  std::vector<std::string> all;
  for (int host = 2; host <= 100; ++host) all.push_back("10.0.0." + std::to_string(host));
  CHECK_THROWS(StateError, WifiConnectionInfo::pick_phone_address("10.0.0.1", all));
  CHECK_THROWS(RangeError, WifiConnectionInfo::pick_phone_address("10.0.0"));
}

HICAR7_TEST(wifi_peer_mac_parsing) {
  CHECK_EQ(WifiLinkMessages::parse_peer_mac(Bytes{'b', 'u', 's', 'y'}).has_value(), false);
  CHECK_EQ(WifiLinkMessages::parse_peer_mac(Bytes(BT_2, BT_2 + 17)).value_or(""), std::string("0a:1b:2c:3d:4e:5f"));
  CHECK_THROWS(MalformedMessage, WifiLinkMessages::parse_peer_mac(Bytes{'0', 'a', ':', '1', 'b', ':', '2', 'c', ':', '3', 'd', ':', '4', 'e', ':', '5'}));
  CHECK_THROWS(MalformedMessage, WifiLinkMessages::parse_peer_mac(Bytes{0x01, 0x02}));
}
