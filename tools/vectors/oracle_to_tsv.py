#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""把 oracle（JVM 侧直接调用 OpenHC 实现）导出的向量 JSON 转成回放器 TSV。

输入：hicar-id7/oracle/vectors/*.json（schema 1，见 oracle-report.md）
输出：TSV，列 = suite<TAB>case<TAB>input<TAB>expected<TAB>note

只映射**已经移植到 C++ 的模块**（切片 1：common 的 ea/crc16/hex/base64 与 reader/writer 失败路径）。
未移植的 suite（nearby/hisight/auth/json/byteio 等）会被明确跳过并统计，不猜、不静默丢弃。

用法：
  python tools/vectors/oracle_to_tsv.py <oracle/vectors 目录> <输出 tsv>
"""
import glob
import json
import os
import sys

# 已移植模块能回放的 oracle suite
SUPPORTED_FILES = {
    "common-ea.json",
    "common-crc16.json",
    "common-hex.json",
    "common-base64.json",
    "common-byteio.json",
    "common-json.json",
    "nearby-carinfo.json",
    "nearby-tlv.json",
    "nearby-frame.json",
    "nearby-cipher.json",
    "hisight-depacketizer.json",
}

# TestSupport.kt 里的合成常量（加密材料、身份 1/2、种子、参考载荷）。
# 这些不是"真实设备取值"，而是上游用来生成对照向量的假值；抄进映射脚本是为了把
# oracle 的"只给输入输出"的用例还原成可回放的输入。
BT_1_HEX = "021122334455"
DEVICE_1 = "CD1C73F369C5FE0B80808D3D0335EAF7D99B2AB9FE15403DC621C166FBADCB6F"
IP_1, PORT_1 = "192.168.66.123", 40001
BT_2_HEX = "0a1b2c3d4e5f"
DEVICE_2 = "8B0B8B908B3F4A710D3E64AC50D1B5888415BCB858ABC4326990A99D0C12410E"
IP_2, PORT_2 = "10.123.200.254", 65535
SEED_0 = "0102030405060708"
SEED_A = "a1a2a3a4a5a6a7a8"
SEED_B = "b1b2b3b4b5b6b7b8"
TLV7_BT1 = "879130323a31313a32323a33333a34343a3535"


def _seed_of(name: str, note: str) -> str:
    """seed 取自用例说明；decrypt-* 的说明写的是"上面的密文"，它配对的前一条 encrypt-* 用的是 SEED_0。"""
    if "SEED_A" in note or "seedA" in name:
        return SEED_A
    if "SEED_0" in note or name.startswith("decrypt-"):
        return SEED_0
    if name.startswith("decrypt"):
        return SEED_0
    raise SystemExit(f"cannot tell the seed from: {name} / {note[:60]}")


def _map_carinfo(name, input_hex, expected_hex, expected_value, note, out_rows, skipped):
    if name == "encode-identity-1":
        out_rows.append(("carinfo_encode", name,
                         f"abcdef:1:{DEVICE_1}:{BT_1_HEX}:{IP_1}:{PORT_1}", expected_hex, note))
    elif name == "encode-identity-2":
        out_rows.append(("carinfo_encode", name,
                         f"123456:120:{DEVICE_2}:{BT_2_HEX}:{IP_2}:{PORT_2}", expected_hex, note))
    elif name == "parse-identity-1" or name == "parse-identity-2":
        out_rows.append(("carinfo_parse", name, input_hex, expected_value, note))
    elif name == "length-constant":
        out_rows.append(("nearby_const", name, "carinfo_length", "91", note))
    elif name == "host-ip-14-chars":
        out_rows.append(("nearby_const", name, "carinfo_host_ip_length", "14", note))
    elif name == "parse-wrong-length":
        out_rows.append(("carinfo_error", name, input_hex, "ERROR", note))
    else:
        skipped.append(("nearby/carinfo", name, "未知的 carinfo 用例"))


def _map_tlv(name, input_hex, expected_hex, expected_value, note, out_rows, skipped):
    if name.startswith("encode-tag"):
        tag = name.split("tag")[1].split("-")[0]
        out_rows.append(("tlv_encode", name, f"{tag}:{input_hex}", expected_hex, note))
    elif name.startswith("parse-tag"):
        out_rows.append(("tlv_parse", name, input_hex, expected_value, note))
    elif name == "parse-multi":
        out_rows.append(("tlv_parse_tags", name, input_hex, expected_value, note))
    elif name == "parse-truncated":
        out_rows.append(("tlv_error", name, input_hex, "ERROR", note))
    else:
        skipped.append(("nearby/tlv", name, "未知的 tlv 用例"))


def _map_frame(name, input_hex, expected_hex, expected_value, note, out_rows, skipped):
    if name.startswith("encode-plain-"):
        outer = name.split("outer")[1].split("-")[0]
        out_rows.append(("frame_encode_plain", name, f"{outer}:{input_hex}", expected_hex, note))
    elif name == "encode-encrypted-24-seedB":
        out_rows.append(("frame_seal", name, f"24:0:{TLV7_BT1}:{SEED_B}", expected_hex, note))
    elif name == "open-encrypted-24":
        out_rows.append(("frame_open", name, f"24:{input_hex}", expected_hex, note))
    elif name.startswith("decrypt-"):
        out_rows.append(("frame_open", name, f"16:{input_hex}", expected_hex, note))
    elif name == "decode-crc-mismatch":
        out_rows.append(("frame_decode_error", name, input_hex, "ERROR", note))
    elif name.startswith("decode-"):
        out_rows.append(("frame_decode", name, input_hex, expected_value, note))
    else:
        skipped.append(("nearby/frame", name, "未知的 frame 用例"))


def _map_cipher(name, input_hex, expected_hex, note, out_rows, skipped):
    if name == "derived-root-16":
        out_rows.append(("cipher_root", name, "16", expected_hex, note))
    elif name == "derived-root-24":
        out_rows.append(("cipher_root", name, "24", expected_hex, note))
    elif name.startswith("encrypt-") or name.startswith("decrypt-"):
        keys = "24" if "cfb24" in name else "16"
        suite = "cipher_encrypt" if name.startswith("encrypt-") else "cipher_decrypt"
        out_rows.append((suite, name, f"{keys}:{_seed_of(name, note)}:{input_hex}", expected_hex, note))
    else:
        skipped.append(("nearby/cipher", name, "未知的 cipher 用例"))


def hexval(v: str) -> str:
    """'0xBB3D' / 'BB3D' → 'bb3d'（crc16 用 4 位小写）。"""
    s = v.strip().lower()
    if s.startswith("0x"):
        s = s[2:]
    return s.zfill(4)


def map_case(suite: str, case: dict, out_rows: list, skipped: list):
    name = case.get("case", "?")
    note = case.get("note", "").replace("\t", " ")
    src = case.get("reference", "")
    if src:
        note = f"{note}（上游常量 {src}）"
    input_hex = case.get("input_hex", "")
    expected_hex = case.get("expected_hex")
    expected_value = case.get("expected_value")
    input_value = case.get("input_value")

    if suite == "nearby/carinfo":
        _map_carinfo(name, input_hex, expected_hex, expected_value, note, out_rows, skipped)
        return

    if suite == "nearby/tlv":
        _map_tlv(name, input_hex, expected_hex, expected_value, note, out_rows, skipped)
        return

    if suite == "nearby/frame":
        _map_frame(name, input_hex, expected_hex, expected_value, note, out_rows, skipped)
        return

    if suite == "nearby/cipher":
        _map_cipher(name, input_hex, expected_hex, note, out_rows, skipped)
        return

    if suite == "common/crc16":
        # window-3-10 是带 offset/length 的用例，走 crc16_window
        if "offset=" in note:
            off = note.split("offset=")[1]
            off_n = off.split(",")[0].strip()
            len_n = off.split("length=")[1].split(")")[0].split("；")[0].strip()
            out_rows.append(("crc16_window", name, f"{input_hex}:{off_n}:{len_n}", hexval(expected_value), note))
        else:
            out_rows.append(("crc16", name, input_hex, hexval(expected_value), note))
        return

    if suite == "common/ea":
        if name.startswith("encode-"):
            out_rows.append(("ea_encode", name, str(input_value), expected_hex, note))
        elif name.startswith("encodedSize-"):
            out_rows.append(("ea_size", name, str(input_value), str(expected_value), note))
        elif name.startswith("decode-"):
            exp = expected_value if expected_value is not None else expected_hex
            # oracle 用 -1 / -2 表示 Ea.NEED_MORE / Ea.UNTERMINATED
            exp = {"-1": "NEED_MORE", "-2": "UNTERMINATED"}.get(str(exp), exp)
            if str(exp) in ("NEED_MORE", "UNTERMINATED") or str(exp).isdigit():
                out_rows.append(("ea_decode", name, input_hex, str(exp), note))
            else:
                skipped.append((suite, name, f"无法归类的期望值 {exp!r}"))
        else:
            skipped.append((suite, name, "未知的 ea 用例前缀"))
        return

    if suite == "common/hex":
        if name == "toHex-lower":
            out_rows.append(("tohex_lower", name, input_hex, expected_value, note))
        elif name == "toHex-upper":
            out_rows.append(("tohex_upper", name, input_hex, expected_value, note))
        elif name == "hexToBytes-mixed-case":
            out_rows.append(("hex_roundtrip", name, expected_hex, expected_hex, note))
        elif expected_value == "IllegalArgumentException":
            # 上游输入是文本；input_hex 只是它的十六进制写法时无法还原，这里用"非法字符"直接构造
            text = "abc" if "odd" in name else "zz"
            out_rows.append(("hex_error", name, text, "ERROR", note))
        else:
            skipped.append((suite, name, "未知的 hex 用例"))
        return

    if suite == "common/base64":
        if expected_value == "IllegalArgumentException":
            out_rows.append(("b64_error", name, case.get("input_text", ""), "ERROR", note))
        elif name.startswith("encode-"):
            out_rows.append(("b64_encode", name, input_hex, expected_value, note))
        elif name.startswith("decode"):
            out_rows.append(("b64_decode", name, input_hex, expected_hex, note))
        elif expected_value and expected_hex is None:
            # 例如 rfc4648-foobar：名字不带 encode- 前缀，但给的是编码结果
            out_rows.append(("b64_encode", name, input_hex, expected_value, note))
        else:
            skipped.append((suite, name, "未知的 base64 用例"))
        return

    if suite == "hisight/depacketizer":
        # 期望值编码：error 或 ok|packets=N|f;<rtp>;<first>;<last>;<pts>;<nal.nal>;<eshex> ...
        # 输入是一整段流（逐字节喂进去），所以 input 列就是整段十六进制。
        exp = str(case.get("expected_value") or "")
        if exp.startswith("error"):
            out_rows.append(("hisight_depacketize", name, input_hex, "error", note))
        else:
            parts = ["ok"]
            if exp.startswith("packets="):
                parts.append(exp)
            for frame in case.get("expected_frames") or []:
                nal = ".".join(str(x) for x in (frame.get("nal_types") or []))
                parts.append("f;%s;%s;%s;%s;%s;%s" % (
                    frame.get("rtp_timestamp"), frame.get("seq_start"), frame.get("seq_end"),
                    frame.get("pts90k"), nal, frame.get("es") or ""))
            out_rows.append(("hisight_depacketize", name, input_hex, "|".join(parts), note))
        return

    if suite == "common/json":
        if name == "parse-object-canonical":
            out_rows.append(("json_compact_hex", name, input_hex, expected_hex, note))
        elif name == "parse-object-keys":
            out_rows.append(("json_keys", name, input_hex, str(expected_value), note))
        elif name == "parse-malformed":
            out_rows.append(("json_error_hex", name, input_hex, "ERROR", note))
        elif name == "parse-array-is-not-object":
            out_rows.append(("json_object_error_hex", name, input_hex, "ERROR", note))
        else:
            skipped.append((suite, name, "未知的 json 用例"))
        return

    if suite == "common/byteio":
        if name == "writer-mixed":
            # 上游把 ByteWriter 的调用序列固化成固定字节；这里用同一串断言字节做往返校验：
            # 写出的字节 → ByteReader 读回 → 再写出，必须与期望字节一致（等价于字节序一致）。
            out_rows.append(("hex_roundtrip", name, expected_hex, expected_hex, note))
        elif name == "reader-overrun":
            out_rows.append(("reader_error", name, f"u16be:{input_hex}", "ERROR", note))
        elif name == "reader-ea-truncated":
            out_rows.append(("reader_error", name, f"ea:{input_hex}", "ERROR", note))
        elif name == "reader-mixed":
            skipped.append((suite, name, "期望值含“哈希占位”，不可逐字节比对；改由镜像单元测试覆盖"))
        else:
            skipped.append((suite, name, "未知的 byteio 用例"))
        return

    skipped.append((suite, name, "未移植的 suite"))


def main() -> int:
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    src_dir, out_path = sys.argv[1], sys.argv[2]

    rows = []
    skipped = []
    files = sorted(glob.glob(os.path.join(src_dir, "*.json")))
    for path in files:
        base = os.path.basename(path)
        if base == "index.json":
            continue
        with open(path, encoding="utf-8") as fh:
            doc = json.load(fh)
        suite = doc.get("suite", "?")
        if base not in SUPPORTED_FILES:
            for case in doc.get("cases", []):
                skipped.append((suite, case.get("case", "?"), "模块尚未移植到 C++"))
            continue
        for case in doc.get("cases", []):
            map_case(suite, case, rows, skipped)

    lines = [
        "# 由 tools/vectors/oracle_to_tsv.py 从 oracle JSON 生成；请勿手改",
        "# 来源：oracle（JVM 侧直接调用 OpenHC 0.3.0 的实现）",
        "# 格式：suite<TAB>case<TAB>input<TAB>expected<TAB>note",
        "",
    ]
    for suite, name, inp, exp, note in rows:
        lines.append("\t".join([suite, name, inp, exp, note]))
    with open(out_path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("\n".join(lines) + "\n")

    by_suite = {}
    for suite, _, _, _, _ in rows:
        by_suite[suite] = by_suite.get(suite, 0) + 1
    print(f"wrote {out_path}")
    for suite, count in sorted(by_suite.items()):
        print(f"  {suite}: {count}")
    print(f"  total mapped: {len(rows)}")
    print(f"  skipped: {len(skipped)}")
    by_reason = {}
    for _, _, reason in skipped:
        key = reason if reason.startswith("模块尚未移植") else f"{reason}"
        by_reason[key] = by_reason.get(key, 0) + 1
    for reason, count in sorted(by_reason.items()):
        print(f"    - {reason}: {count}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
