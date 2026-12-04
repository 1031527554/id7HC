// SPDX-License-Identifier: GPL-3.0-only
// 麦克风数据模型的用例：把"手机要什么、我们声明什么、20ms 一块多大、两套 Codec 编号"钉死 ✓。
// 判据都取自上游 MicStream.kt 的语义（含它专门警告过的两个易错点）。
#include "dmsdp/audio/mic_stream.h"

#include "check.h"

#include <string>
#include <utility>
#include <vector>

using hicar7::dmsdp::audio::describe_headers;
using hicar7::dmsdp::audio::MicCodec;
using hicar7::dmsdp::audio::MicEndReason;
using hicar7::dmsdp::audio::MicEvent;
using hicar7::dmsdp::audio::MicParameters;
using hicar7::dmsdp::audio::MicProfile;
using hicar7::dmsdp::audio::MicSummary;

HICAR7_TEST(mic_codec_has_two_numbering_schemes_and_never_guesses) {
  MicCodec codec = MicCodec::PCM;
  CHECK_TRUE(hicar7::dmsdp::audio::mic_codec_from_para(0, &codec));
  CHECK_TRUE(codec == MicCodec::AAC);                    // 手机侧：0 = AAC
  CHECK_TRUE(hicar7::dmsdp::audio::mic_codec_from_para(1, &codec));
  CHECK_TRUE(codec == MicCodec::PCM);                    // 手机侧：1 = PCM
  CHECK_TRUE(!hicar7::dmsdp::audio::mic_codec_from_para(2, &codec));   // 不认识 ⇒ 不猜 ✓
  /* 车机在 OPTIONS 的 Codec 头里是**另一套**编号 ✓ */
  CHECK_EQ(hicar7::dmsdp::audio::mic_codec_compressed_flag(MicCodec::AAC), 1);
  CHECK_EQ(hicar7::dmsdp::audio::mic_codec_compressed_flag(MicCodec::PCM), 0);
}

HICAR7_TEST(mic_profile_2102_json_is_exact) {
  const MicProfile profile = MicProfile::pcm_16k_mono();
  CHECK_EQ(profile.json(),
           std::string("{\"codecs\":[1],\"currentVolume\":{\"a\":false},\"extendInfo\":{},"
                       "\"profiles\":[{\"sampleRate\":16000,\"channel\":16,\"format\":1}],"
                       "\"soundEffect\":0}"));

  MicProfile stereo;
  stereo.sample_rate = 48000;
  stereo.channels = 2;
  stereo.pcm_only = false;
  const std::string json = stereo.json();
  CHECK_TRUE(json.find("\"codecs\":[]") != std::string::npos);          // 不给 PCM ⇒ 空数组
  CHECK_TRUE(json.find("\"channel\":12") != std::string::npos);         // 12 = 立体声
  CHECK_TRUE(json.find("\"sampleRate\":48000") != std::string::npos);

  /* 越界必须拒绝（对应上游 require ✓） */
  bool threw_rate = false;
  try {
    MicProfile bad;
    bad.sample_rate = 7999;
    (void)bad.json();
  } catch (const std::exception&) {
    threw_rate = true;
  }
  CHECK_TRUE(threw_rate);

  bool threw_channels = false;
  try {
    MicProfile bad;
    bad.channels = 3;
    bad.validate();
  } catch (const std::exception&) {
    threw_channels = true;
  }
  CHECK_TRUE(threw_channels);
}

HICAR7_TEST(mic_parameters_20ms_chunk_and_format_compare) {
  MicParameters params;
  params.data_session_id = "42";
  params.sample_rate = 16000;
  params.channels = 1;
  params.bits_per_sample = 16;
  params.codec = MicCodec::PCM;
  params.parameters = "sampleRate=16000;channel=1";

  CHECK_EQ(params.frame_bytes(), 2);          // 1 声道 × 16 位
  CHECK_EQ(params.chunk_bytes(), 640);        // 16000/50 × 2 = 20ms 一块 ✓

  MicParameters other = params;
  other.data_session_id = "99";
  CHECK_TRUE(params.same_format(other));      // 会话号不同不影响"格式相同" ✓
  other.sample_rate = 48000;
  CHECK_TRUE(!params.same_format(other));
  CHECK_TRUE(params.to_string().find("16000Hz / 1 声道 / 16 位，PCM") != std::string::npos);
}

HICAR7_TEST(mic_summary_and_events_render_one_line_diagnostics) {
  MicSummary summary;
  summary.data_session_id = "7";
  summary.server_port = 0;
  summary.connected = false;
  summary.packets = 3;
  summary.bytes = 1089;
  summary.audio_millis = 60;
  summary.dropped = 2;
  const std::string line = summary.to_string();
  CHECK_TRUE(line.find("没回 SETUP") != std::string::npos);   // server_port == 0 的说法 ✓
  CHECK_TRUE(line.find("送出 3 包 1089 字节") != std::string::npos);
  CHECK_TRUE(line.find("丢弃 2 块") != std::string::npos);

  MicParameters params;
  params.data_session_id = "7";
  params.sample_rate = 16000;
  params.channels = 1;
  params.bits_per_sample = 16;
  params.codec = MicCodec::PCM;

  MicEvent setup;
  setup.kind = MicEvent::Kind::kSetupReceived;
  setup.parameters = params;
  setup.has_parameters = true;
  setup.client_port = 5000;
  setup.headers = {{"DataSessionID", "7"}, {"Port", "5000"}};
  const std::string setup_text = setup.to_string();
  CHECK_TRUE(setup_text.find("client_port=5000") != std::string::npos);
  CHECK_TRUE(setup_text.find("DataSessionID: 7") != std::string::npos);

  MicEvent stopped;
  stopped.kind = MicEvent::Kind::kStopped;
  stopped.parameters = params;
  stopped.has_parameters = true;
  stopped.reason = MicEndReason::kPeerTeardown;
  stopped.summary = summary;
  CHECK_TRUE(stopped.to_string().find("手机拆除") != std::string::npos);

  MicEvent note;
  note.kind = MicEvent::Kind::kNote;
  note.message = "格式不支持，已忽略";
  CHECK_EQ(note.to_string(), std::string("格式不支持，已忽略"));
}

HICAR7_TEST(mic_describe_headers_truncates_each_value) {
  std::vector<std::pair<std::string, std::string>> headers;
  headers.emplace_back("A", "1");
  headers.emplace_back("B", std::string(300, 'x'));   // 300 字符 ⇒ 截到 200 ✓
  const std::string text = describe_headers(headers);
  CHECK_TRUE(text.find("A: 1；B: ") != std::string::npos);
  const std::size_t b_at = text.find("B: ");
  CHECK_EQ(text.size() - (b_at + 3), std::size_t{200});
  CHECK_EQ(describe_headers({}), std::string(""));
}
