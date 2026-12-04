// SPDX-License-Identifier: GPL-3.0-only
// `ParaAudio` 解析与 `AudioStreamInfo` 拼装的测试（上游 SpeakerSession.streamInfo 的语义）：
// `名=值` 以分号**或**逗号分隔、键不区分大小写、值须是 1..6 位十进制且在范围内，
// 缺的或不合理的按 48kHz / 双声道 / 16 位。
#include "dmsdp/audio/audio_session_messages.h"

#include "check.h"

#include <string>

using hicar7::dmsdp::audio::AudioCodec;
using hicar7::dmsdp::audio::AudioTransport;
using hicar7::dmsdp::audio::ParaAudioFields;
using hicar7::dmsdp::audio::parse_para_audio;

HICAR7_TEST(para_audio_parses_all_named_fields) {
  const ParaAudioFields fields = parse_para_audio("SampleRate=44100;Format=24;ChannelNum=1;Codec=1");
  CHECK_EQ(fields.sample_rate, 44100);
  CHECK_EQ(fields.bits_per_sample, 24);
  CHECK_EQ(fields.channels, 1);
  CHECK_TRUE(fields.requested_codec.has_value());
  CHECK_EQ(*fields.requested_codec, 1);
  CHECK_EQ(fields.parameters, std::string("SampleRate=44100;Format=24;ChannelNum=1;Codec=1"));
}

HICAR7_TEST(para_audio_defaults_when_missing_or_empty) {
  const ParaAudioFields empty = parse_para_audio("");
  CHECK_EQ(empty.sample_rate, 48000);
  CHECK_EQ(empty.channels, 2);
  CHECK_EQ(empty.bits_per_sample, 16);
  CHECK_TRUE(!empty.requested_codec.has_value());

  const ParaAudioFields partial = parse_para_audio("SampleRate=16000");
  CHECK_EQ(partial.sample_rate, 16000);
  CHECK_EQ(partial.channels, 2);          // 缺的走缺省
  CHECK_EQ(partial.bits_per_sample, 16);
}

HICAR7_TEST(para_audio_accepts_commas_spaces_and_case_insensitive_keys) {
  const ParaAudioFields fields = parse_para_audio(" samplerate = 8000 , CHANNELNUM=2; Format =16 ");
  CHECK_EQ(fields.sample_rate, 8000);
  CHECK_EQ(fields.channels, 2);
  CHECK_EQ(fields.bits_per_sample, 16);

  /* 没有 `=` 或 `=` 在开头：整段忽略，不抛异常 */
  const ParaAudioFields junk = parse_para_audio("SampleRate;=5;ChannelNum=3");
  CHECK_EQ(junk.sample_rate, 48000);
  CHECK_EQ(junk.channels, 3);
}

HICAR7_TEST(para_audio_rejects_out_of_range_and_bad_values) {
  CHECK_EQ(parse_para_audio("SampleRate=10").sample_rate, 48000);      // 低于 8000
  CHECK_EQ(parse_para_audio("SampleRate=999999").sample_rate, 48000);  // 高于 192000
  CHECK_EQ(parse_para_audio("Format=7").bits_per_sample, 16);          // 低于 8
  CHECK_EQ(parse_para_audio("Format=64").bits_per_sample, 16);         // 高于 32
  CHECK_EQ(parse_para_audio("ChannelNum=0").channels, 2);
  CHECK_EQ(parse_para_audio("ChannelNum=9").channels, 2);
  CHECK_TRUE(!parse_para_audio("Codec=123").requested_codec.has_value());
  CHECK_EQ(parse_para_audio("SampleRate=48k").sample_rate, 48000);      // 不是十进制
  CHECK_EQ(parse_para_audio("SampleRate=1234567").sample_rate, 48000);  // 超过 6 位
  CHECK_EQ(parse_para_audio("Codec=0").requested_codec.value_or(-1), 0);   // 0 是合法值
}

HICAR7_TEST(para_audio_truncates_long_parameters) {
  std::string long_text = "SampleRate=48000";
  while (long_text.size() < 300) long_text += ";Pad=0";
  const ParaAudioFields fields = parse_para_audio(long_text);
  CHECK_EQ(fields.parameters.size(), std::size_t{200});
  CHECK_EQ(fields.sample_rate, 48000);
}

HICAR7_TEST(stream_info_carries_session_transport_codec_and_parameters) {
  const hicar7::dmsdp::audio::AudioStreamInfo info = hicar7::dmsdp::audio::stream_info(
      "42", "SampleRate=48000;Format=16;ChannelNum=2;Codec=0", AudioTransport::TCP, AudioCodec::PCM);
  CHECK_EQ(info.data_session_id, std::string("42"));
  CHECK_EQ(info.sample_rate, 48000);
  CHECK_EQ(info.channels, 2);
  CHECK_EQ(info.bits_per_sample, 16);
  CHECK_EQ(info.requested_codec.value_or(-1), 0);
  CHECK_TRUE(info.codec == AudioCodec::PCM);
  CHECK_TRUE(info.transport == AudioTransport::TCP);

  /* 车机选的是 AAC 时，codec 字段跟车机（不是手机要的 requested_codec） */
  const hicar7::dmsdp::audio::AudioStreamInfo aac = hicar7::dmsdp::audio::stream_info(
      "7", "", AudioTransport::UDP, AudioCodec::AAC);
  CHECK_TRUE(aac.codec == AudioCodec::AAC);
  CHECK_TRUE(!aac.requested_codec.has_value());
  CHECK_EQ(aac.sample_rate, 48000);
}
