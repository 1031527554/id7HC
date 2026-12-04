// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/hisight/control/Capabilities.kt。
//
// 能力协商：按配置生成 GET_PARAMETER 应答，校验手机 SET_PARAMETER 的选择。
// 选择要么整体通过、要么什么都不改：失败的一次选择不会污染上一次的有效结果。
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "common/bytes.h"
#include "hisight/hisight_config.h"
#include "hisight/parameter_text.h"

namespace hicar7::hisight {

// 手机选定的视频参数。
struct VideoSelection {
  int width = 0;
  int height = 0;
  int fps = 0;
};

// SETUP 完成后交给会话的结果。remote_control_port 为 -1 表示手机没给回控端口。
struct MediaSetup {
  VideoSelection selection;
  int video_port = 0;
  int remote_control_port = -1;
  std::vector<std::string> input_events;
  std::vector<std::string> input_vendors;
  std::optional<int> source_device_type;
};

// SETUP 应答 Transport 里的端口。
struct TransportPorts {
  int server_port = 0;
  int remote_control_port = -1;
};

// 解析 SETUP 应答的 Transport：前缀只接受 RTP/AVP/UDP 或 RTP/AVP/TCP；字段只认
// server_port、remotectl_port、rtcp_port、client_port 与 unicast。rtcp_port、remotectl_port
// 可以是 -1；server_port 必须是有效端口。不合法抛 MalformedMessage。
TransportPorts parse_transport(const std::string& value);

class Capabilities {
public:
  explicit Capabilities(const HiSightConfig& config);

  const std::vector<std::string>& advertised_events() const { return advertised_events_; }
  const std::vector<std::string>& advertised_vendors() const { return advertised_vendors_; }
  const std::optional<VideoSelection>& selection() const { return selection_; }

  // 按查询顺序拼应答；查询了但没实现的名字直接省略，不声称支持。
  std::string response_body(const common::Bytes& query) const;

  // 校验一次能力选择（不含触发命令）。返回要写进诊断日志的说明。
  std::vector<std::string> select(const OrderedFields& fields);

  // SETUP 触发时手机还没选过视频参数：按声明的尺寸和帧率收，返回要写的说明。
  std::string select_declared();

  // SETUP 应答到达后生成媒体参数（输入能力用不了时不断开，把原因写进 notes）。
  MediaSetup media_setup(int video_port, int remote_control_port, std::vector<std::string>* notes);

  static const std::vector<std::string>& touch_events();
  static const std::vector<std::string>& key_events();
  static const char* text_vendor() { return "input_content"; }

private:
  // 手机的输入选择结果（事件 + vendor），与上游 inputSelection 的二元组一一对应。
  struct InputChoice {
    std::vector<std::string> events;
    std::vector<std::string> vendors;
  };

  InputChoice input_selection(const std::string& value, std::vector<std::string>* notes) const;
  OrderedIntFields lenient_integers(const std::string& value, const std::vector<std::string>& known,
                                    std::vector<std::string>* notes, const std::string& what) const;
  static std::optional<int> decimal_or_null(const std::string& text);
  static bool is_accepted_version(const std::string& text);
  static std::string shown(const std::string& text);
  std::string video_formats() const;
  bool is_required(const std::string& event) const { return contains(required_events_, event); }

  static bool contains(const std::vector<std::string>& list, const std::string& value);

  const HiSightConfig* config_;
  std::vector<std::string> advertised_events_;
  std::vector<std::string> optional_events_;
  std::vector<std::string> required_events_;
  std::vector<std::string> advertised_vendors_;
  std::optional<VideoSelection> selection_;
  std::vector<std::string> input_events_;
  std::vector<std::string> input_vendors_;
  std::optional<int> source_device_type_;
  bool input_off_ = false;
};

} // namespace hicar7::hisight
