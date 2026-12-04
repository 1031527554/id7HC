// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/dmsdp/DmsdpConfig.kt。
//
// 一次 DMSDP 会话的本机配置。设备名称与车型编号取自身份资产 host：名称同时用作设备名与蓝牙名，
// 完整车型编号（8 位十六进制）是设备属性 2003。
//
// **范围**：主机/网络字段 + 声明服务所需的子配置（显示、扬声器、麦克风、扩展服务）已就位
// （DeviceMessageHandler 要用）。文件分享（FileShare）与扬声器的"按手机退回 AAC / 传输方式"等
// 仍属音频/文件分享切片，见 docs/dmsdp.md §3。
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "common/bytes.h"
#include "common/identity.h"
#include "common/json.h"

namespace hicar7::dmsdp {

// DmsdpConfig.Display 里的视频编码号（DmsdpConfig.kt:113-116）。
inline constexpr int CODEC_H264 = 1;
inline constexpr int CODEC_H265 = 2;

// 服务类型号与固定服务 ID（DmsdpConfig.kt:198-208）。服务类型号同时是 104 掩码里对应的位。
inline constexpr int SERVICE_TYPE_DISPLAY = 8;
inline constexpr char DISPLAY_SERVICE_ID[] = "display1";
inline constexpr int SERVICE_TYPE_SPEAKER = 4;
inline constexpr char SPEAKER_SERVICE_ID[] = "speaker1";
inline constexpr int SERVICE_TYPE_MIC = 2;
inline constexpr char MIC_SERVICE_ID[] = "mic1";

// 2102 里声明多音频总线的 extendInfo（DmsdpConfig.kt:233）。
inline constexpr char MULTI_BUS_EXTEND_INFO[] =
    "{\"MultiAudioBusCap\":\"true\",\"MultiAudioBusPolicy\":\"8:4096:1\"}";

// 音频编码号（DmsdpConfig.kt 的 AudioCodec，本轮只用到"声明哪一种"这一面）。
enum class AudioCodec { PCM, AAC };

// `Double.toString` 风格：缩放比例必须是带小数点的数（1.5、2.0），整数也要补 `.0`。
std::string format_density(double value);

// 显示服务（DmsdpConfig.kt:81-117）：服务类型 8、服务 ID `display1`。
class DisplayConfig {
public:
  // video_width/video_height 传 0 表示与屏幕相同（上游 `videoWidth = width` 的默认值）。
  DisplayConfig(int width, int height, double density, int dpi, int fps, int video_width = 0,
                int video_height = 0, int codec = CODEC_H264, std::optional<int> gop = std::nullopt,
                std::optional<int> bitrate = std::nullopt);

  int width() const { return width_; }
  int height() const { return height_; }
  double density() const { return density_; }
  int dpi() const { return dpi_; }
  int fps() const { return fps_; }
  int video_width() const { return video_width_; }
  int video_height() const { return video_height_; }
  int codec() const { return codec_; }
  const std::optional<int>& gop() const { return gop_; }
  const std::optional<int>& bitrate() const { return bitrate_; }

private:
  int width_ = 0;
  int height_ = 0;
  double density_ = 0;
  int dpi_ = 0;
  int fps_ = 0;
  int video_width_ = 0;
  int video_height_ = 0;
  int codec_ = CODEC_H264;
  std::optional<int> gop_;
  std::optional<int> bitrate_;
};

// 一条服务声明（102 的内容，DmsdpConfig.kt:123-134）：
// `{deviceId, deviceName, serviceType, serviceId, properties, status}`，设备 ID 与名称自动填本机的。
struct ServiceConfig {
  int service_type = 0;
  std::string service_id;
  common::JsonValue properties = common::JsonValue::make_object();
  common::JsonValue status = common::JsonValue::make_object();

  ServiceConfig() = default;
  ServiceConfig(int service_type_, std::string service_id_, common::JsonValue properties_,
                common::JsonValue status_ = common::JsonValue::make_object());

  // serviceType 必须是正整数、serviceId 不能为空、properties/status 必须是 JSON 对象。
  void validate() const;
};

// 扬声器服务（DmsdpConfig.kt:156-175 的一部分）：本轮只取"声明哪一种编码 + 是否声明多音频总线"。
// 传输方式、按手机退回 AAC、按手机改 UDP 等属于音频切片。
class SpeakerConfig {
public:
  explicit SpeakerConfig(AudioCodec codec = AudioCodec::AAC, bool multi_bus = true);

  AudioCodec codec() const { return codec_; }
  bool multi_bus() const { return multi_bus_; }
  // 属性 2102 的值：一段 JSON 文本，作为**字符串**放进属性（DmsdpConfig.kt:219-227）。
  const std::string& audio_profile() const { return audio_profile_; }

private:
  AudioCodec codec_ = AudioCodec::AAC;
  bool multi_bus_ = true;
  std::string audio_profile_;
};

// 麦克风服务（DmsdpConfig.kt:182-184）：profile 为空时不挂 2102，手机按自己的默认参数要。
class MicConfig {
public:
  explicit MicConfig(std::string profile_json = std::string());

  const std::optional<std::string>& profile() const { return profile_; }

private:
  std::optional<std::string> profile_;
};

class DmsdpConfig {
public:
  // 校验失败抛 RangeError（对应上游的 require → IllegalArgumentException）：
  //   deviceId 1..64 个字符；bluetoothMac 形如 XX:XX:XX:XX:XX:XX（统一转大写）；
  //   localIp/phoneIp 必须是规范 IPv4 文本；keepAliveRetry 1..10000；platform 0..9；
  //   声明的服务 ID（display1/speaker1/mic1 与扩展服务）不能重复。
  DmsdpConfig(common::HostIdentity host, std::string device_id, std::string bluetooth_mac,
              std::string local_ip, std::string phone_ip, bool advertise_udp_keep_alive = true,
              int keep_alive_retry = 160, int platform = 0, std::string phone_version = std::string(),
              std::optional<DisplayConfig> display = std::nullopt,
              std::optional<SpeakerConfig> speaker = std::nullopt,
              std::optional<MicConfig> mic = std::nullopt,
              std::vector<ServiceConfig> additional_services = {});

  const common::HostIdentity& host() const { return host_; }
  const std::string& device_id() const { return device_id_; }
  // 统一大写。
  const std::string& bluetooth_mac() const { return bluetooth_mac_; }
  const std::string& local_ip() const { return local_ip_; }
  const std::string& phone_ip() const { return phone_ip_; }
  // OPTIONS 里是否声明支持 UDP 保活（`UdpKA: 1`）；最终用哪种由手机选。
  bool advertise_udp_keep_alive() const { return advertise_udp_keep_alive_; }
  // OPTIONS 的 `KaRetry`，同时是 UDP 保活检测窗口的系数。
  int keep_alive_retry() const { return keep_alive_retry_; }
  // 加密选择应答里的 `Platform`。
  int platform() const { return platform_; }
  // 认证时手机报的 HiCar 版本（可为空）。
  const std::string& phone_version() const { return phone_version_; }

  // 显示服务；nullopt（默认）表示不声明，手机不会来投屏。
  const std::optional<DisplayConfig>& display() const { return display_; }
  // 扬声器服务；nullopt（默认）表示不声明，声音留在手机上。
  const std::optional<SpeakerConfig>& speaker() const { return speaker_; }
  // 麦克风服务；nullopt（默认）表示不声明，手机用自己的麦克风。
  const std::optional<MicConfig>& mic() const { return mic_; }
  // 显示以外要声明的服务（扩展点）。104 时按「显示在前、这里的顺序在后」逐条回 102。
  const std::vector<ServiceConfig>& additional_services() const { return additional_services_; }

  // 完整车型编号（8 位十六进制，设备属性 2003）。
  std::string full_model() const { return host_.model_id + host_.sub_model_id; }

  std::string describe() const;

private:
  common::HostIdentity host_;
  std::string device_id_;
  std::string bluetooth_mac_;
  std::string local_ip_;
  std::string phone_ip_;
  bool advertise_udp_keep_alive_ = true;
  int keep_alive_retry_ = 160;
  int platform_ = 0;
  std::string phone_version_;
  std::optional<DisplayConfig> display_;
  std::optional<SpeakerConfig> speaker_;
  std::optional<MicConfig> mic_;
  std::vector<ServiceConfig> additional_services_;
};

// `XX:XX:XX:XX:XX:XX`（大小写都行，必须用冒号分隔）。
bool is_bluetooth_mac(const std::string& text);

} // namespace hicar7::dmsdp
