#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""生成 auth/crypto 的机器向量 TSV：oracle 20 条 → C++ 回放器。

用法：
  python tools/vectors/oracle_auth_tsv.py            # 默认写 native/hicar7-recv/tests/vectors/oracle-auth.tsv
  python tools/vectors/oracle_auth_tsv.py <out.tsv>

## 数据源

1. `oracle/vectors/auth-crypto.json` —— 每条用例的输入与期望，由 oracle 在 JVM 上**直接调用
   OpenHC 的实现**导出（`docs/oracle-report.md`）。
2. `oracle/scratch/OpenHC/tools/gen-oracle/src/main/kotlin/io/github/gcbond/openhc/oracle/Main.kt`
   —— **输入参数（key/nonce/aad/seed/…）不在 JSON 里**：它们在生成器里是固定常量。
   本脚本按同一规则复算这些常量，并在下面逐条标出出处行号；脚本还会**逐个断言** JSON 里的
   输入/期望与复算结果一致，防止 JSON 变了而这里没跟上。

## 生成器常量出处（Main.kt）

| 常量 | 定义 | 行 |
|---|---|---|
| `pattern(n, mul=7, add=3)` | `((i*mul+add) & 0xFF)` | 51-52 |
| `incrementing(start, n)` | `((start+i) & 0xFF)` | 54 |
| `ascii(s)` | US-ASCII 字节 | 56 |
| `FixedRandom(chunks…)` | 每次 `nextBytes` 消耗一段，长度必须相等 | 59-67 |
| `hmacKey` | `pattern(32, 3, 5)` | 534 |
| `hmacData` | `ascii("hichain-oracle-vector")` | 535 |
| `ikm` | `pattern(32)` | 539 |
| `salt` | `pattern(16, 11, 1)` | 540 |
| `info` | `ascii("hichain_speke_sessionkey_info")` | 541 |
| `gcmKey` | `pattern(16, 5, 2)` | 547 |
| `gcmNonce` | `incrementing(0x00, 12)` | 548 |
| `aad` | `ascii("hichain_exchange_request")` | 549 |
| `gcmPlain` | `pattern(48)` | 550 |
| `xPriv` | `pattern(32, 7, 9)` | 562 |
| `xPriv2` | `incrementing(0x40, 32)` | 565 |
| `edSeed` | `pattern(32, 3, 7)` | 573 |
| `edMsg` | `ascii("openhc-oracle-ed25519")` | 574 |
| `modpBase` | `pattern(8, 3, 1)` | 586 |
| `modpExp` | `pattern(4, 5, 2)` | 587 |
| `payloadKey` | `pattern(16, 9, 4)` | 594 |
| `payloadPlain` | `pattern(37)` | 595 |
| `payloadNonce` | `incrementing(0x20, 12)`（FixedRandom 喂给 `encryptPayload`） | 596 |
| `short` | `pattern(3, 11, 6)` | 608 |
| `drawChunk` | `incrementing(0x70, 5)` | 610 |

## 映射约定（suite 语义见 tests/test_vectors.cpp 头注释）

- `|` 分隔参数，全部十六进制；`len`/`max` 是十进制。
- 期望 `FAIL` 表示"必须失败/返回空"：GCM 标签被改、`decryptPayload` 明文超 maxPlain。
- `YES`/`NO` 用于布尔返回（`modp_valid`、`ed25519_verify`）。
"""
import json
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DEFAULT_OUT = os.path.join(ROOT, "native", "hicar7-recv", "tests", "vectors", "oracle-auth.tsv")
VECTORS = os.path.join(ROOT, "oracle", "vectors", "auth-crypto.json")


# ── 生成器里的工具函数（Main.kt:51-56）────────────────────────────────────────
def pattern(n, mul=7, add=3):
    return bytes(((i * mul + add) & 0xFF) for i in range(n))


def incrementing(start, n):
    return bytes(((start + i) & 0xFF) for i in range(n))


def ascii_(text):
    return text.encode("us-ascii")


def h(b):
    return b.hex()


# ── 常量（行号见模块文档）─────────────────────────────────────────────────────
HMAC_KEY = pattern(32, 3, 5)                       # :534
HMAC_DATA = ascii_("hichain-oracle-vector")        # :535
IKM = pattern(32)                                  # :539
SALT = pattern(16, 11, 1)                          # :540
INFO = ascii_("hichain_speke_sessionkey_info")     # :541
GCM_KEY = pattern(16, 5, 2)                        # :547
GCM_NONCE = incrementing(0x00, 12)                 # :548
AAD = ascii_("hichain_exchange_request")           # :549
GCM_PLAIN = pattern(48)                            # :550
X_PRIV = pattern(32, 7, 9)                         # :562
X_PRIV2 = incrementing(0x40, 32)                   # :565
ED_SEED = pattern(32, 3, 7)                        # :573
ED_MSG = ascii_("openhc-oracle-ed25519")           # :574
MODP_BASE = pattern(8, 3, 1)                       # :586
MODP_EXP = pattern(4, 5, 2)                        # :587
PAYLOAD_KEY = pattern(16, 9, 4)                    # :594
PAYLOAD_PLAIN = pattern(37)                        # :595
PAYLOAD_NONCE = incrementing(0x20, 12)             # :596
SHORT = pattern(3, 11, 6)                          # :608
DRAW_CHUNK = incrementing(0x70, 5)                 # :610


def main() -> int:
    out_path = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_OUT
    with open(VECTORS, encoding="utf-8") as fh:
        doc = json.load(fh)
    cases = {}
    for c in doc["cases"]:
        if c["case"] in cases:
            raise SystemExit(f"duplicate case: {c['case']}")
        cases[c["case"]] = c
    if len(cases) != 20:
        raise SystemExit(f"expected 20 auth cases, found {len(cases)}")

    def C(name):
        """取一条用例，缺失即报错（不静默跳过）。"""
        if name not in cases:
            raise SystemExit(f"case missing from the oracle JSON: {name}")
        return cases[name]

    def expect_hex(name):
        c = C(name)
        if "expected_hex" not in c:
            raise SystemExit(f"{name}: expected_hex missing")
        return c["expected_hex"]

    def expect_value(name):
        c = C(name)
        if "expected_value" not in c:
            raise SystemExit(f"{name}: expected_value missing")
        return c["expected_value"]

    def check(name, *, input_hex=None, expected_hex=None):
        """JSON 与生成器常量的一致性断言（防漂移）。"""
        c = C(name)
        if input_hex is not None and c.get("input_hex") != input_hex:
            raise SystemExit(
                f"{name}: JSON input_hex={c.get('input_hex')!r} != generator constant {input_hex!r}")
        if expected_hex is not None and c.get("expected_hex") != expected_hex:
            raise SystemExit(
                f"{name}: JSON expected_hex={c.get('expected_hex')!r} != generator constant {expected_hex!r}")

    # ── 逐条一致性检查 ────────────────────────────────────────────────────────
    check("sha256-abc", input_hex=h(ascii_("abc")))
    check("hmac-sha256", input_hex=h(HMAC_KEY))
    check("hkdf-sha256-16", input_hex=h(IKM))
    check("hkdf-sha256-32", input_hex=h(IKM))
    check("aes-gcm-encrypt", input_hex=h(GCM_PLAIN))
    check("aes-gcm-decrypt", input_hex=expect_hex("aes-gcm-encrypt"),
          expected_hex=h(GCM_PLAIN))
    tampered = bytearray(bytes.fromhex(expect_hex("aes-gcm-encrypt")))
    tampered[-1] = (tampered[-1] + 1) & 0xFF
    check("aes-gcm-decrypt-tampered", input_hex=bytes(tampered).hex())
    check("x25519-public-key", input_hex=h(X_PRIV))
    check("x25519-agree", input_hex=h(X_PRIV))
    check("ed25519-sign", input_hex=h(ED_MSG))
    check("ed25519-public-key", input_hex=h(ED_SEED))
    sig = expect_hex("ed25519-sign")
    check("ed25519-verify-ok", input_hex=sig)
    sig_bad = bytearray(bytes.fromhex(sig))
    sig_bad[0] = (sig_bad[0] + 1) & 0xFF
    check("ed25519-verify-bad", input_hex=bytes(sig_bad).hex())
    check("modp-modpow-3072", input_hex=f"{h(MODP_BASE)}^{h(MODP_EXP)} mod P3072")
    check("modp-is-valid-public-value", input_hex="02")
    check("encrypt-payload", input_hex=h(PAYLOAD_PLAIN))
    payload = expect_hex("encrypt-payload")
    check("decrypt-payload", input_hex=payload, expected_hex=h(PAYLOAD_PLAIN))
    check("decrypt-payload-maxplain-too-small", input_hex=payload)
    check("padded16", input_hex=h(SHORT))
    check("draw", input_hex="", expected_hex=h(DRAW_CHUNK))

    # ── 期望值语义检查（FAIL/YES/NO 映射）─────────────────────────────────────
    if expect_value("aes-gcm-decrypt-tampered") != "true":
        raise SystemExit("aes-gcm-decrypt-tampered: expected_value should be true (decrypt must fail)")
    if expect_value("decrypt-payload-maxplain-too-small") != "true":
        raise SystemExit("decrypt-payload-maxplain-too-small: expected_value should be true")
    if expect_value("modp-is-valid-public-value") != "true":
        raise SystemExit("modp-is-valid-public-value: expected_value should be true")
    if expect_value("ed25519-verify-ok") != "true" or expect_value("ed25519-verify-bad") != "false":
        raise SystemExit("ed25519 verify expectations changed")

    ed_pub = expect_hex("ed25519-public-key")

    # ── 生成行 ────────────────────────────────────────────────────────────────
    rows = [
        ("sha256", "sha256-abc", h(ascii_("abc")), expect_hex("sha256-abc"),
         "oracle auth/crypto；Main.kt:528-533（公开 SHA-256(\"abc\") 对照）"),
        ("hmac_sha256", "hmac-sha256", f"{h(HMAC_KEY)}:{h(HMAC_DATA)}", expect_hex("hmac-sha256"),
         "Main.kt:534-537（key=pattern(32,3,5)，data=ascii(\"hichain-oracle-vector\")）"),
        ("hkdf_sha256", "hkdf-sha256-16", f"{h(IKM)}|{h(SALT)}|{h(INFO)}|16", expect_hex("hkdf-sha256-16"),
         "Main.kt:539-543（ikm=pattern(32)，salt=pattern(16,11,1)，info=ascii(\"hichain_speke_sessionkey_info\")）"),
        ("hkdf_sha256", "hkdf-sha256-32", f"{h(IKM)}|{h(SALT)}|{h(INFO)}|32", expect_hex("hkdf-sha256-32"),
         "Main.kt:544-545（同上，输出 32 字节）"),
        ("aes_gcm_encrypt", "aes-gcm-encrypt", f"{h(GCM_KEY)}|{h(GCM_NONCE)}|{h(AAD)}|{h(GCM_PLAIN)}",
         expect_hex("aes-gcm-encrypt"),
         "Main.kt:547-553（key=pattern(16,5,2)，nonce=incrementing(0,12)，aad=ascii(\"hichain_exchange_request\")，plain=pattern(48)；输出=密文‖标签）"),
        ("aes_gcm_decrypt", "aes-gcm-decrypt", f"{h(GCM_KEY)}|{h(GCM_NONCE)}|{h(AAD)}|{expect_hex('aes-gcm-encrypt')}",
         expect_hex("aes-gcm-decrypt"), "Main.kt:554-557（回读上面那条的密文）"),
        ("aes_gcm_decrypt", "aes-gcm-decrypt-tampered", f"{h(GCM_KEY)}|{h(GCM_NONCE)}|{h(AAD)}|{bytes(tampered).hex()}",
         "FAIL", "Main.kt:558-560（末字节 +1：标签不符必须返回空）"),
        ("x25519_pub", "x25519-public-key", h(X_PRIV), expect_hex("x25519-public-key"),
         "Main.kt:562-564（priv=pattern(32,7,9)）"),
        ("x25519_agree", "x25519-agree", f"{h(X_PRIV)}|{h(X_PRIV2)}", expect_hex("x25519-agree"),
         "Main.kt:565-571（对端 priv=incrementing(0x40,32)；上游还断言两侧共享秘密相等）"),
        ("ed25519_sign", "ed25519-sign", f"{h(ED_SEED)}|{h(ED_MSG)}", expect_hex("ed25519-sign"),
         "Main.kt:573-577（seed=pattern(32,3,7)，msg=ascii(\"openhc-oracle-ed25519\")；确定性签名）"),
        ("ed25519_pub", "ed25519-public-key", h(ED_SEED), ed_pub, "Main.kt:578-579"),
        ("ed25519_verify", "ed25519-verify-ok", f"{ed_pub}|{h(ED_MSG)}|{sig}", "YES",
         "Main.kt:580-581（公钥来自上一条，消息与签名来自 sign 那条）"),
        ("ed25519_verify", "ed25519-verify-bad", f"{ed_pub}|{h(ED_MSG)}|{bytes(sig_bad).hex()}", "NO",
         "Main.kt:582-584（首字节 +1：必须验签失败）"),
        ("modp_pow", "modp-modpow-3072", f"{h(MODP_BASE)}|{h(MODP_EXP)}", expect_hex("modp-modpow-3072"),
         "Main.kt:586-590（base=pattern(8,3,1)，exp=pattern(4,5,2)，LENGTH_3072=384；输出定长大端）"),
        ("modp_valid", "modp-is-valid-public-value", "02", "YES",
         "Main.kt:591-592（1 < 2 < p-1）"),
        ("auth_encrypt_payload", "encrypt-payload",
         f"{h(PAYLOAD_KEY)}|{h(AAD)}|{h(PAYLOAD_NONCE)}|{h(PAYLOAD_PLAIN)}", payload,
         "Main.kt:594-598（key=pattern(16,9,4)，plain=pattern(37)，nonce 由 FixedRandom(incrementing(0x20,12)) 给出）"),
        ("auth_decrypt_payload", "decrypt-payload", f"{h(PAYLOAD_KEY)}|{h(AAD)}|300|{payload}",
         expect_hex("decrypt-payload"), "Main.kt:599-602（maxPlain=300）"),
        ("auth_decrypt_payload", "decrypt-payload-maxplain-too-small",
         f"{h(PAYLOAD_KEY)}|{h(AAD)}|10|{payload}", "FAIL",
         "Main.kt:603-605（maxPlain=10 < 37：必须返回空）"),
        ("padded16", "padded16", h(SHORT), expect_hex("padded16"),
         "Main.kt:607-609（short=pattern(3,11,6) 补零到 16）"),
        ("draw", "draw", h(DRAW_CHUNK), h(DRAW_CHUNK),
         "Main.kt:610-611（FixedRandom(incrementing(0x70,5)).draw(5)：校验随机源取数；JSON input 为空、期望即该块）"),
    ]
    if len(rows) != 20:
        raise SystemExit(f"built {len(rows)} rows, expected 20")

    lines = [
        "# 由 tools/vectors/oracle_auth_tsv.py 生成；请勿手改",
        "# 来源：oracle/vectors/auth-crypto.json（JVM 直接调用 OpenHC）",
        "# 参数常量复算自 Main.kt（行号见脚本与 docs/auth-vectors.md）",
        "# 格式：suite<TAB>case<TAB>input<TAB>expected<TAB>note",
        "",
    ]
    for suite, case, inp, exp, note in rows:
        lines.append("\t".join([suite, case, inp, exp, note]))
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("\n".join(lines) + "\n")

    by_suite = {}
    for suite, _, _, _, _ in rows:
        by_suite[suite] = by_suite.get(suite, 0) + 1
    print(f"wrote {out_path}")
    for suite, count in sorted(by_suite.items()):
        print(f"  {suite}: {count}")
    print(f"  total: {len(rows)} (all 20 oracle auth/crypto cases mapped)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
