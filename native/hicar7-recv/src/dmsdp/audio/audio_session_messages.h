// SPDX-License-Identifier: GPL-3.0-only
// 音频数据会话的**消息层**（派生自 OpenHC GPL-3.0-only core/dmsdp/SpeakerSession.kt）。
//
// 这是"车机开好数据端口 → 发 SETUP 给手机 → 手机应答后连上来推流"里**文本消息的部分**：
// 头部名字、顺序、取值都是线上格式的一部分（顺序错了手机不认）。会话状态机在 audio_session.*。
//
// 两个服务类型号不能混用（上游原话）：**服务声明里扬声器是 4**（见 dmsdp_config.h 的
// SERVICE_TYPE_SPEAKER），而**数据会话消息（SETUP、200）里是 3**。
#pragma once

#include <optional>
#include <string>

#include "common/bytes.h"
#include "dmsdp/audio/audio_types.h"
#include "dmsdp/dmsdp_message.h"

namespace hicar7::dmsdp::audio {

/* 头部名（保持原大小写：线上格式） */
inline constexpr char HEADER_SERVICE_ID[] = "ServiceID";
inline constexpr char HEADER_SERVICE_TYPE[] = "ServiceType";
inline constexpr char HEADER_DATA_SESSION_ID[] = "DataSessionID";
inline constexpr char HEADER_CSEQ[] = "CSeq";
inline constexpr char HEADER_SIMPLE[] = "Simple";
inline constexpr char HEADER_CRYPTO_VER[] = "CryptoVer";
inline constexpr char HEADER_CRYPTO_ABILITY[] = "CryptoAbility";
inline constexpr char HEADER_CRYPTO_ALG[] = "CryptoAlg";
inline constexpr char HEADER_FILLP[] = "Fillp";
inline constexpr char HEADER_TCP[] = "TCP";
inline constexpr char HEADER_CODEC[] = "Codec";
inline constexpr char HEADER_TRANSPORT[] = "Transport";
inline constexpr char HEADER_AUDIO_PARAMETER[] = "AudioParameter";
inline constexpr char HEADER_PARA_AUDIO[] = "ParaAudio";

/* 数据会话消息里的服务类型（**不是**服务声明里的 4） */
inline constexpr char DATA_SERVICE_TYPE[] = "3";
inline constexpr char STATUS_OK[] = "DMSDP/1.0 200 OK";

/* 触发字段：正文里的 `msdp_trigger_method: <值>`，正文没有时也看同名头部 */
inline constexpr char TRIGGER_FIELD[] = "msdp_trigger_method";
inline constexpr char TRIGGER_OPTIONS[] = "OPTIONS";
inline constexpr char TRIGGER_TEARDOWN[] = "TEARDOWN";
inline constexpr char TRIGGER_CLOSE[] = "CLOSE";

/* Codec 的线上取值：0 = 不压缩 PCM，1 = AAC */
int codec_wire(AudioCodec codec);
const char* codec_label(AudioCodec codec);

/** 车机的 SETUP（头部顺序是线上格式的一部分，别调换）。service_id 必须与 102 服务声明里的一致。 */
common::Bytes setup_message(const std::string& service_id, const std::string& session_id, int cseq,
                            int port, AudioTransport transport, AudioCodec codec);

/** 对手机触发的 200：头部依次 ServiceID、ServiceType、DataSessionID、CSeq。 */
common::Bytes reply_message(const std::string& service_id, const std::string& session_id,
                            const std::string& cseq);

/** 这条（请求）消息是不是发给扬声器服务的。 */
bool is_speaker_request(const DmsdpMessage& message, const std::string& speaker_service_id);

/** DataSessionID：十进制整数，可能带负号，1..19 位。取第一个合法值。 */
std::optional<std::string> data_session_id(const DmsdpMessage& message);

/** CSeq：十进制正整数文本，最多 9 位（上游 MAX_CSEQ_DIGITS）。 */
std::optional<std::string> valid_cseq(const DmsdpMessage& message);

/** 正文里的触发字段，其次看同名头部。 */
std::optional<std::string> trigger_method(const DmsdpMessage& message);

/** 数据会话消息里的 AudioParameter 原文（截断由调用方决定）。 */
std::optional<std::string> audio_parameter(const DmsdpMessage& message);

/** ParaAudio 的解析结果（上游 streamInfo 的输入）。 */
struct ParaAudioFields {
  int sample_rate = 48000;        // 缺省/不合理 → 48kHz
  int channels = 2;               // → 双声道
  int bits_per_sample = 16;       // → 16 位
  std::optional<int> requested_codec;   // Codec=0..99；没写或不是数字时为空
  std::string parameters;         // 原文（最多 200 字）
};

/** `ParaAudio`：`名=值` 以分号隔开（也接受逗号）；键小写；缺的或不合理的按 48kHz/双声道/16 位。 */
ParaAudioFields parse_para_audio(const std::string& parameters);

/** 拼出一次音频数据会话的参数（上游 SpeakerSession.streamInfo）。 */
AudioStreamInfo stream_info(const std::string& session_id, const std::string& parameters,
                            AudioTransport transport, AudioCodec codec);

} // namespace hicar7::dmsdp::audio
