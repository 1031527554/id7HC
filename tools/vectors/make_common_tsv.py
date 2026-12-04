#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""生成 M1 的种子向量 TSV（native/hicar7-recv/tests/vectors/common.tsv）。

来源：OpenHC 的 Kotlin 测试（core/common 的 CodecTest.kt、codec/EaTest.kt、
codec/Crc16ArcTest.kt）里逐条写明的期望值；CRC 的合成图案与随机用例由本脚本按
上游同一条规则复算，因此可重跑、可核对。

用法： python tools/vectors/make_common_tsv.py [输出路径]
默认输出：native/hicar7-recv/tests/vectors/common.tsv
"""
import base64
import hashlib
import hmac
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DEFAULT_OUT = os.path.join(ROOT, "native", "hicar7-recv", "tests", "vectors", "common.tsv")

# 与 TestSupport.kt 一致的合成常量（假值）
DEVICE_1 = "CD1C73F369C5FE0B80808D3D0335EAF7D99B2AB9FE15403DC621C166FBADCB6F"
IP_1, PORT_1 = "192.168.66.123", 40001
DEVICE_2 = "8B0B8B908B3F4A710D3E64AC50D1B5888415BCB858ABC4326990A99D0C12410E"
IP_2, PORT_2 = "10.123.200.254", 65535


def pattern(n: int, mul: int = 7, add: int = 3) -> bytes:
    """第 i 个字节 = (i × mul + add) mod 256（与上游 TestSupport.kt 同一条规则）。"""
    return bytes(((i * mul + add) & 0xFF) for i in range(n))


def ea_encode(value: int) -> bytes:
    """EA 变长整数：低 7 位一组、低位在前，最高位置 1 的是最后一字节（与 protobuf 相反）。"""
    out = bytearray()
    rest = value
    while True:
        group = rest & 0x7F
        rest >>= 7
        if rest:
            out.append(group)
        else:
            out.append(group | 0x80)
            return bytes(out)


def crc16_arc(data: bytes) -> int:
    crc = 0
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc & 0xFFFF

EA_VECTORS = [
    (0, "80"), (1, "81"), (2, "82"), (101, "e5"), (105, "e9"), (127, "ff"),
    (128, "0081"), (155, "1b81"), (300, "2c82"), (16383, "7fff"),
    (16384, "000081"), (65535, "7f7f83"), (2097151, "7f7fff"),
    (2097152, "00000081"), (268435455, "7f7f7fff"),
]

B64_VECTORS = [("", ""), ("f", "Zg=="), ("fo", "Zm8="), ("foo", "Zm9v"),
               ("foob", "Zm9vYg=="), ("fooba", "Zm9vYmE="), ("foobar", "Zm9vYmFy")]

CRC_CASES = [
    ("313233343536373839", "bb3d", 'ASCII "123456789" 的公开校验值'),
    ("", "0000", "空输入"),
]


def crc16_arc(data: bytes) -> int:
    crc = 0
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc & 0xFFFF


def ea_decode_expectation(data: bytes):
    """按 Ea.decode 的规则返回 (期望字符串, 说明)。"""
    value = 0
    for i in range(4):
        if i >= len(data):
            return "NEED_MORE", "截断"
        b = data[i]
        value |= (b & 0x7F) << (7 * i)
        if b & 0x80:
            return str(value), f"占用 {i + 1} 字节"
    return "UNTERMINATED", "连续 4 字节没有终止位"


def main() -> int:
    out_path = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_OUT
    lines = [
        "# M1 种子向量（由 tools/vectors/make_common_tsv.py 生成，可重跑）",
        "# 格式：suite<TAB>case<TAB>input<TAB>expected<TAB>note",
        "# 来源：OpenHC core/common 的 Kotlin 测试期望值 + 同规则复算",
        "",
    ]

    for i, (data_hex, expect, note) in enumerate(CRC_CASES):
        lines.append(f"crc16\tcheck{i}\t{data_hex}\t{expect}\t{note}")

    crc_pattern = bytes(((i * 7 + 3) & 0xFF) for i in range(64))
    lines.append(f"crc16\tsynthetic64\t{crc_pattern.hex()}\t{crc16_arc(crc_pattern):04x}\t(i*7+3)&0xFF 共 64 字节（上游期望 0x412E）")

    for i in range(0, 256, 37):
        data = bytes(((i + k * 11) & 0xFF) for k in range(1 + i % 17))
        lines.append(f"crc16\tsweep{i}\t{data.hex()}\t{crc16_arc(data):04x}\t规则复算，用于交叉检查")

    lines.append("")
    for value, encoded in EA_VECTORS:
        lines.append(f"ea_encode\tv{value}\t{value}\t{encoded}\tEaTest.kt vectors")
    lines.append("")

    decode_cases = [(bytes.fromhex(h), note) for h, _, note in [(e, v, f"值 {v}") for v, e in EA_VECTORS]]
    decode_cases += [
        (b"", "空输入"),
        (b"\x00", "只有一个非终止字节"),
        (b"\x00\x00\x00", "三个非终止字节"),
        (b"\x00\x81", "limit 截在终止字节之前由调用方处理；这里整段解析"),
        (b"\x00\x00\x00\x00", "连续 4 字节没有终止位"),
        (b"\x7f\x7f\x7f\x7f\x81", "连续 4 字节没有终止位（后面还有数据）"),
        (b"\x00\x80", "非最短形式：0 → 00 80"),
    ]
    for i, (data, note) in enumerate(decode_cases):
        expect, why = ea_decode_expectation(data)
        lines.append(f"ea_decode\td{i}\t{data.hex()}\t{expect}\t{note}；{why}")
    lines.append("")

    for i, (plain, encoded) in enumerate(B64_VECTORS):
        data = plain.encode()
        lines.append(f"b64_encode\tv{i}\t{data.hex()}\t{encoded}\tRFC 4648 第 10 节")
        lines.append(f"b64_decode_text\tv{i}\t{encoded}\t{data.hex()}\tRFC 4648 第 10 节")
    lines.append("")

    hex_cases = [bytes([0x00, 0x0F, 0x7F, 0x80, 0xFF]), bytes(range(16)), b""]
    for i, data in enumerate(hex_cases):
        lines.append(f"hex_roundtrip\th{i}\t{data.hex()}\t{data.hex()}\t往返（含 0x00/0xFF 边界）")
    lines.append("")

    # 全字节值往返（对应 base64AllByteValues）
    all_bytes = bytes(range(256))
    lines.append(f"b64_encode\tall256\t{all_bytes.hex()}\t{base64.b64encode(all_bytes).decode()}\t全部 256 个字节值")
    lines.append(f"b64_decode_text\tall256\t{base64.b64encode(all_bytes).decode()}\t{all_bytes.hex()}\t全部 256 个字节值")
    lines.append("")

    # ---- 切片 2：Ipv4Text / Utf8 / JsonCodec（期望值来自上游同名测试）----
    ipv4_good = ["0.0.0.0", "192.0.2.10", "192.168.66.100", "10.123.200.254",
                 "255.255.255.255", "1.2.3.4"]
    for i, ip in enumerate(ipv4_good):
        lines.append(f"ipv4_canonical\tgood{i}\t{ip}\tYES\tIpv4TextTest.kt 接受")
    ipv4_bad = ["", "1.2.3", "1.2.3.4.5", "1..3.4", ".1.2.3", "1.2.3.", "192.168.066.100",
                "01.2.3.4", "00.1.1.1", "256.1.1.1", "1.2.3.999", "1000.1.1.1",
                "1.2.3.a", "+1.2.3.4", "-1.2.3.4"]
    for i, ip in enumerate(ipv4_bad):
        lines.append(f"ipv4_canonical\tbad{i}\t{ip}\tNO\tIpv4TextTest.kt 拒绝")
    lines.append("")

    utf8_ok = [("", "空"), ("4f70656e4843", "OpenHC"), ("e6b58be8af95", "测试"),
               ("f09f9880", "U+1F600")]
    for i, (hex_, note) in enumerate(utf8_ok):
        lines.append(f"utf8_decode\tok{i}\t{hex_}\t{hex_}\tUtf8Test.kt 接受：{note}")
    utf8_bad = ["ff", "80", "c0af", "eda080", "e6b5", "f4908080", "41ff42"]
    for i, hex_ in enumerate(utf8_bad):
        lines.append(f"utf8_error\tbad{i}\t{hex_}\tERROR\tUtf8Test.kt 拒绝")
    lines.append("")

    json_ok = [
        ("1", "1", "标量"),
        ("[1, \"a\"]", "[1,\"a\"]", "数组"),
        ("{\"k\": \"中文\", \"n\": 2}", "{\"k\":\"中文\",\"n\":2}", "对象与中文"),
        ("1.50e2", "1.50e2", "数字字面量保持原样"),
        ("\"\\u4e2d\"", "\"中\"", "\\u 转义"),
        ("\"\\ud83d\\ude00\"", "\"\U0001F600\"", "代理项对"),
    ]
    for i, (inp, exp, note) in enumerate(json_ok):
        lines.append(f"json_compact\tok{i}\t{inp}\t{exp}\tJsonCodecTest.kt 相关：{note}")
    json_bad = ["{\"secret\":", "", "{} {}", "{'a':1}", "[1,]", "\"\\ude00\""]
    for i, inp in enumerate(json_bad):
        lines.append(f"json_error\tbad{i}\t{inp}\tERROR\tJsonCodecTest.kt 拒绝非法 JSON")
    lines.append("")

    # ---- 切片 5：SHA-256/HMAC（公开向量）+ nearby 编解码（本脚本用 Python 独立复算）----
    sha_cases = [b"", b"abc",
                 b"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"]
    for i, data in enumerate(sha_cases):
        lines.append(f"sha256\ts{i}\t{data.hex()}\t{hashlib.sha256(data).hexdigest()}\tFIPS 180-4 公开向量")
    rfc4231 = [
        (b"\x0b" * 20, b"Hi There"),
        (b"Jefe", b"what do ya want for nothing?"),
        (b"\xaa" * 131, b"Test Using Larger Than Block-Size Key - Hash Key First"),
    ]
    for i, (key, data) in enumerate(rfc4231):
        lines.append(f"hmac_sha256\th{i}\t{key.hex()}:{data.hex()}\t"
                     f"{hmac.new(key, data, hashlib.sha256).hexdigest()}\tRFC 4231 用例")
    lines.append("")

    # nearby：TLV（EA(tag) EA(len) value）
    tlv_cases = [(1, b""), (1, bytes(range(1, 9))), (7, b"02:11:22:33:44:55"),
                 (300, bytes([3, 10, 17, 24, 31]))]
    for tag, value in tlv_cases:
        lines.append(f"tlv_encode\ttag{tag}-len{len(value)}\t{tag}:{value.hex()}\t"
                     f"{ea_encode(tag).hex() + ea_encode(len(value)).hex() + value.hex()}\tPython 独立复算")
    lines.append("")

    # nearby：carInfo 91 字节（Python 独立实现）
    def carinfo(model_hex, sub, device_hex, bt_hex, ip, port):
        out = b"hwnearby" + struct.pack("<H", 91) + bytes([1, 0, 0, 1, 1, 0, 0, 1, 1])
        for tag, value in [(1, bytes.fromhex(model_hex)), (2, bytes([sub])),
                           (3, bytes.fromhex(device_hex)), (4, bytes.fromhex(bt_hex)),
                           (6, ip.encode()), (7, struct.pack("<I", port))]:
            out += bytes([tag, len(value)]) + value
        assert len(out) == 91, len(out)
        return out

    ci1 = carinfo("abcdef", 1, DEVICE_1, "021122334455", IP_1, PORT_1)
    ci2 = carinfo("123456", 120, DEVICE_2, "0a1b2c3d4e5f", IP_2, PORT_2)
    lines.append(f"carinfo_encode\tidentity-1\tabcdef:1:{DEVICE_1}:021122334455:{IP_1}:{PORT_1}\t{ci1.hex()}\tPython 独立复算")
    lines.append(f"carinfo_encode\tidentity-2\t123456:120:{DEVICE_2}:0a1b2c3d4e5f:{IP_2}:{PORT_2}\t{ci2.hex()}\tPython 独立复算")
    lines.append(f"carinfo_parse\tidentity-1\t{ci1.hex()}\t{IP_1}:{PORT_1}/1\tPython 独立复算")
    lines.append(f"carinfo_parse\tidentity-2\t{ci2.hex()}\t{IP_2}:{PORT_2}/120\tPython 独立复算")
    lines.append(f"nearby_const\tcarinfo_length\tcarinfo_length\t91\tCarInfo.LENGTH")
    lines.append(f"nearby_const\tcarinfo_host_ip_length\tcarinfo_host_ip_length\t14\tCarInfo.HOST_IP_LENGTH")
    lines.append("")

    # nearby：明文控制帧（Python 独立实现）
    def frame_plain(outer, payload):
        body = bytes([0x7F]) + ea_encode(outer) + ea_encode(0) + ea_encode(0) + \
            ea_encode(len(payload)) + payload
        return body + struct.pack("<H", crc16_arc(body))

    for outer, payload in [(0, b""), (1, bytes([1, 2, 3])), (132, pattern(20))]:
        enc = frame_plain(outer, payload)
        lines.append(f"frame_encode_plain\touter{outer}-len{len(payload)}\t{outer}:{payload.hex()}\t{enc.hex()}\tPython 独立复算")
        lines.append(f"frame_decode\touter{outer}-len{len(payload)}\t{enc.hex()}\t"
                     f"outer={outer},flag=0,enc=false,payload={payload.hex()}\tPython 独立复算")
    lines.append("")
    lines.append("")

    # ---- 切片 3：AES（FIPS-197 与 NIST SP 800-38A 标准向量，来自标准原文）----
    fips_key = "000102030405060708090a0b0c0d0e0f"
    fips_plain = "00112233445566778899aabbccddeeff"
    fips_cipher = "69c4e0d86a7b0430d8cdb78070b4c55a"
    lines.append(f"aes_block\tfips197-c1\t{fips_key}:{fips_plain}\t{fips_cipher}\tFIPS-197 附录 C.1")

    nist_key = "2b7e151628aed2a6abf7158809cf4f3c"
    ctr_iv = "f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff"
    cfb_iv = "000102030405060708090a0b0c0d0e0f"
    nist_plain = ("6bc1bee22e409f96e93d7e117393172a"
                  "ae2d8a571e03ac9c9eb76fac45af8e51"
                  "30c81c46a35ce411e5fbc1191a0a52ef"
                  "f69f2445df4f9b17ad2b417be66c3710")
    ctr_cipher = ("874d6191b620e3261bef6864990db6ce"
                  "9806f66b7970fdff8617187bb9fffdff"
                  "5ae4df3edbd5d35e5b4f09020db03eab"
                  "1e031dda2fbe03d1792170a0f3009cee")
    cfb_cipher = ("3b3fd92eb72dad20333449f8e83cfb4a"
                  "c8a64537a0b3a93fcde3cdad9f1ce58b"
                  "26751f67a3cbb140b1808cf187a4f4df"
                  "c04b05357c5d1c0eeac4c66f9ff7f2e6")

    for n in (64, 17, 1):
        lines.append(f"aes_ctr\tf51-{n}\t{nist_key}:{ctr_iv}:{nist_plain[:n * 2]}\t{ctr_cipher[:n * 2]}\t"
                     f"NIST SP 800-38A F.5.1（取前 {n} 字节）")
    for n in (64, 17):
        lines.append(f"aes_cfb_enc\tf313-{n}\t{nist_key}:{cfb_iv}:{nist_plain[:n * 2]}\t{cfb_cipher[:n * 2]}\t"
                     f"NIST SP 800-38A F.3.13 CFB128（取前 {n} 字节）")
    for n in (64, 15):
        lines.append(f"aes_cfb_dec\tf314-{n}\t{nist_key}:{cfb_iv}:{cfb_cipher[:n * 2]}\t{nist_plain[:n * 2]}\t"
                     f"NIST SP 800-38A F.3.14 CFB128（取前 {n} 字节）")

    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("\n".join(lines) + "\n")

    suites = {}
    for line in lines:
        if line and not line.startswith("#"):
            suites[line.split("\t")[0]] = suites.get(line.split("\t")[0], 0) + 1
    print(f"wrote {out_path}")
    for suite, count in sorted(suites.items()):
        print(f"  {suite}: {count}")
    print(f"  total: {sum(suites.values())}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
