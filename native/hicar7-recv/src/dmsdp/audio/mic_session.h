// SPDX-License-Identifier: GPL-3.0-only
// 麦克风数据会话的**纯函数部分**：触发/端口解析、参数解析、三条消息的构造。
// 逐条镜像上游 OpenHC `core/dmsdp/MicSession.kt` 的 companion（GPL-3.0-only）✓ ——
// 会话状态机（下一步）直接用这些，协议细节（头部顺序、分隔符、缺省值、比特率规则）就不再靠猜 ✗。
//
// 上游对这套流程的说明（照抄要点，便于对照真机）：
//   1. 手机 `SET_PARAMETER`（头部 ServiceID/ServiceType:2/DataSessionID/Simple:1/ParaAudio=…，正文
//      `msdp_trigger_method: OPTIONS`）⇒ 车机先回 200，再发 `OPTIONS * DMSDP/1.0` 做能力协商；
//   2. 手机发 `SETUP`（`Transport: RTP/AVP/UDP;unicast;client_port=P-Q`）⇒ 车机开 TCP 监听（端口 S），
//      回 200，`Transport` 里原样带回 client_port 并加 `server_port=S--1`；
//   3. 手机去连「车机 IP : S」，连上即开始推流（车机 → 手机）；
//   4. 手机 `SET_PARAMETER`（`msdp_trigger_method: TEARDOWN`）或直接 `TEARDOWN` ⇒ 回 200、关资源。
#pragma once

#include <optional>
#include <string>
#include <utility>

#include "common/bytes.h"
#include "dmsdp/audio/mic_stream.h"
#include "dmsdp/dmsdp_message.h"

namespace hicar7::dmsdp::audio {

/** 数据会话消息里麦克风的服务类型（与服务声明相同）。 */
inline constexpr char kMicDataServiceType[] = "2";
inline constexpr char kMicStatusOk[] = "DMSDP/1.0 200 OK";

/** 正文里 `msdp_trigger_method: 值` 这一行的值（名字不分大小写）；正文没有时也看同名头部 ✓。 */
std::optional<std::string> mic_trigger_method(const DmsdpMessage& message);

/** `Transport` 里 `client_port=P-Q` 的两个数：Q 可以是负数（例如 `P--1` ✓），只写一个数时 Q 按 -1 ✓；
    P 不是 1..65535 的端口时返回 nullopt ✓。 */
std::optional<std::pair<int, int>> mic_client_ports(const std::optional<std::string>& transport);

/** `SampleRate=..;Format=..;ChannelNum=..;Codec=..`（分号或逗号分隔、名字不分大小写 ✓）。
    缺采样率按 48000、缺声道按 2、缺位深按 16 ✓；缺编码号时照手机规则推断
    （**采样率×声道×位深 ≤ 520000 ⇒ PCM，否则 AAC** ✓）。只支持 16 位、1..2 声道、8000..48000Hz ✓。
    `parameters` 原文**截到 200 字符** ✓（与上游一致，便于日志）。 */
std::optional<MicParameters> mic_parse_parameters(const std::string& session_id, const std::string& text);

/** 对触发/拆除/设参的 200：头部依次 ServiceID、ServiceType、DataSessionID、CSeq（手机的）✓。 */
common::Bytes mic_reply_message(const std::string& session_id, const std::string& cseq);

/** 车机的能力协商请求。头部**顺序固定**：ServiceID、ServiceType、DataSessionID、CSeq、CryptoVer(1)、
    CryptoAbility(222)、CryptoAlg(aes128-ctr)、Fillp(0)、TCP(1)、Codec(压缩标志)、Simple(1) ✓。
    `Fillp: 0` + `TCP: 1` 让手机的收端走 TCP、由手机来连车机 ✓。 */
common::Bytes mic_options_message(const std::string& session_id, int cseq, MicCodec codec);

/** 对手机 SETUP 的 200：client_port 原样带回，加上车机的数据端口；RTCP 口写 -1（不建）✓ */
common::Bytes mic_setup_reply_message(const std::string& session_id, const std::string& cseq,
                                      int client_rtp, int client_rtcp, int server_port);

} // namespace hicar7::dmsdp::audio
