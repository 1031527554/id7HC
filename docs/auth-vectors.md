# auth/crypto 机器向量接通（M1 最后一块判据）

- 日期：2026-11-26
- 范围：把 oracle 导出的 **20 条 `auth/crypto`** 向量接进 C++ 回放器，逐字节比对
- 相关：[`porting-notes.md`](porting-notes.md)（整体切片表）、[`oracle-report.md`](oracle-report.md)（oracle 怎么导出向量）

## 1. 结论

| 项 | 结果 |
|---|---|
| auth 向量 | **20 / 20 通过**（逐字节） |
| 全部向量 | **316 条，0 失败**（种子 140 + oracle-common 156 + oracle-auth 20） |
| 镜像上游单元测试 | **5543 checks，0 failures，120 cases** |
| 编译告警 | **0**（`-Wall -Wextra -Wpedantic`） |
| 无法回放的条目 | **无**——20 条全部接通 |

## 2. 为什么需要这个脚本：参数不在 JSON 里

`oracle/vectors/auth-crypto.json` 只带**输入/期望**；`key`、`nonce`、`aad`、`seed`、`salt`、`info` 等
参数在生成器里是**固定常量**。因此 `tools/vectors/oracle_auth_tsv.py` 按同一规则复算这些常量
（出处逐条标注），并且**逐个断言** JSON 与复算结果一致——JSON 变了而脚本没跟上会直接报错，不会静默产生错向量。

常量出处（`oracle/scratch/OpenHC/tools/gen-oracle/src/main/kotlin/io/github/gcbond/openhc/oracle/Main.kt`）：

| 常量 | 定义 | 行 |
|---|---|---|
| `pattern(n, mul=7, add=3)` | `((i*mul+add) & 0xFF)` | 51-52 |
| `incrementing(start, n)` | `((start+i) & 0xFF)` | 54 |
| `ascii(s)` | US-ASCII 字节 | 56 |
| `FixedRandom(chunks…)` | 每次 `nextBytes` 消耗一段，长度必须相等 | 59-67 |
| `hmacKey` / `hmacData` | `pattern(32,3,5)` / `ascii("hichain-oracle-vector")` | 534 / 535 |
| `ikm` / `salt` / `info` | `pattern(32)` / `pattern(16,11,1)` / `ascii("hichain_speke_sessionkey_info")` | 539 / 540 / 541 |
| `gcmKey` / `gcmNonce` / `aad` / `gcmPlain` | `pattern(16,5,2)` / `incrementing(0,12)` / `ascii("hichain_exchange_request")` / `pattern(48)` | 547 / 548 / 549 / 550 |
| `xPriv` / `xPriv2` | `pattern(32,7,9)` / `incrementing(0x40,32)` | 562 / 565 |
| `edSeed` / `edMsg` | `pattern(32,3,7)` / `ascii("openhc-oracle-ed25519")` | 573 / 574 |
| `modpBase` / `modpExp` | `pattern(8,3,1)` / `pattern(4,5,2)` | 586 / 587 |
| `payloadKey` / `payloadPlain` / `payloadNonce` | `pattern(16,9,4)` / `pattern(37)` / `incrementing(0x20,12)` | 594 / 595 / 596 |
| `short` / `drawChunk` | `pattern(3,11,6)` / `incrementing(0x70,5)` | 608 / 610 |

## 3. 20 条的映射

`input` 用 `|` 分隔（十六进制；`len`/`max` 十进制）；suite 语义见 `tests/test_vectors.cpp` 头注释。

| oracle 用例 | suite | input 编码 |
|---|---|---|
| `sha256-abc` | `sha256` | `616263` |
| `hmac-sha256` | `hmac_sha256` | `<key>:<data>` |
| `hkdf-sha256-16` / `-32` | `hkdf_sha256` | `<ikm>|<salt>|<info>|<len>` |
| `aes-gcm-encrypt` | `aes_gcm_encrypt` | `<key>|<nonce>|<aad>|<plain>` |
| `aes-gcm-decrypt` | `aes_gcm_decrypt` | `<key>|<nonce>|<aad>|<ct‖tag>`，期望=明文 |
| `aes-gcm-decrypt-tampered` | `aes_gcm_decrypt` | 同上（末字节 +1），期望=`FAIL` |
| `x25519-public-key` | `x25519_pub` | `<私钥>` |
| `x25519-agree` | `x25519_agree` | `<私钥>|<对端私钥>`（对端公钥由对端私钥导出） |
| `ed25519-sign` | `ed25519_sign` | `<种子>|<消息>` |
| `ed25519-public-key` | `ed25519_pub` | `<种子>` |
| `ed25519-verify-ok` / `-bad` | `ed25519_verify` | `<公钥>|<消息>|<签名>`，期望 `YES` / `NO` |
| `modp-modpow-3072` | `modp_pow` | `<底数>|<指数>` |
| `modp-is-valid-public-value` | `modp_valid` | `02`，期望 `YES` |
| `encrypt-payload` | `auth_encrypt_payload` | `<key>|<aad>|<nonce>|<plain>`（nonce 喂给 `FixedRandom`） |
| `decrypt-payload` | `auth_decrypt_payload` | `<key>|<aad>|300|<payload>`，期望=明文 |
| `decrypt-payload-maxplain-too-small` | `auth_decrypt_payload` | 同上但 `max=10`，期望=`FAIL` |
| `padded16` | `padded16` | `<字节>` |
| `draw` | `draw` | `<固定随机块>`，期望=同一块 |

期望值语义：`FAIL` = 必须失败/返回空（GCM 标签被改、明文超 `maxPlain`）；`YES`/`NO` = 布尔返回。

## 4. 怎么重跑

```sh
python tools/vectors/oracle_auth_tsv.py     # 重新生成 oracle-auth.tsv（带一致性断言）
wsl -d Ubuntu-22.04 -- bash -lc 'sh /mnt/c/<repo>/hicar-id7/tools/build/isolated.sh'
```

`build-zig.sh` 会把 `tests/vectors/*.tsv` **全部**喂给回放器，所以新 TSV 不需要改构建脚本。

## 5. 局限与下一步

1. **`draw` 是同一性检查**：它验证的是"固定随机源按段取数"的接线（`FixedRandom.next(5)` 返回喂进去那段），
   不构成对随机数质量的检验——随机质量本就不该由固定向量验证。
2. **覆盖的是原语，不是交互**：这 20 条覆盖 SHA/HMAC/HKDF/AES-GCM/X25519/Ed25519/MODP/载荷封装/补零/取随机；
   **SPEKE/PAKE 的交互过程**（多轮消息、`wrongPin`）不在这里——oracle 另存了
   `oracle/vectors/reference/auth-accessory-vectors.json`（pair/sts/wrongPin/probes，56 KB）作为**上游参考留档**，
   接通它属于 auth 会话状态机（M2 接线时做），届时需要新的交接向量。
3. **AES-GCM 用的是自带实现**：不链 libcrypto；等 M0 确认车机有 libcrypto 后可在 `aes_gcm.cpp` 内换 EVP，
   本文件的向量正是换实现时的回归基线。
