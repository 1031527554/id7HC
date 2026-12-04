// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/hisight/AccessUnit.kt。
//
// 一个已解密的 H.264 访问单元（一帧，Annex-B 格式，带起始码）。
//
// **生命周期（与上游同义，别弄错）**：本对象与 data 指向的缓冲区都会被复用，
// 只在 AccessUnitSink 回调期间有效。回调返回后下一帧会覆盖它们；要留到回调之后用
// （例如解码器暂时没有空闲输入缓冲），必须在回调里调用 copy_bytes() 自己留一份。
//
// 这里用「指针 + 长度」而不是持有容器：这正好表达"缓冲属于拆包器、回调期有效"，
// 也让上屏侧可以直接零拷贝交给硬解。
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "common/bytes.h"

namespace hicar7::hisight {

// 两帧之间视频断过档（RTP 序号跳变）。手机发送端拥塞时会把排队的普通帧整批丢掉、直接发关键帧，
// 序号随之跳过。断档时中间的帧丢了，之前的参考帧可能不全，解码要从关键帧接上。
struct VideoGap {
  int expected_sequence = 0;  // 第一次跳变时应该收到的序号
  int received_sequence = 0;  // 第一次跳变时实际收到的序号
  int jumps = 0;              // 这两帧之间跳变了几次
  std::int64_t packets_lost = 0;       // 按序号推算手机少发的包数（只算往前跳的）
  std::int64_t packets_discarded = 0;  // 本机丢掉的包数

  std::string to_string() const;
};

class AccessUnit {
public:
  AccessUnit() = default;

  // 存放这一帧的缓冲区，有效区间是 [offset, offset + length)。仅在回调期有效。
  const std::uint8_t* data = nullptr;
  std::size_t offset = 0;
  std::size_t length = 0;

  std::uint32_t rtp_timestamp = 0;  // 这一帧 RTP 包头里的时间戳（无符号 32 位原值）
  std::int64_t pts90k = 0;          // PES 头里的 PTS，90kHz（协议只保留低 32 位）
  int first_sequence = 0;           // 这一帧第一个 RTP 包序号
  int last_sequence = 0;            // 这一帧最后一个 RTP 包序号

  // 非空表示这一帧之前断过档（只在接上后的第一帧上出现）。
  std::shared_ptr<const VideoGap> gap_before;

  // pts90k 换算成微秒，可直接作为解码器的显示时间戳。
  std::int64_t presentation_time_us() const { return pts90k * 100 / 9; }

  common::Bytes copy_bytes() const {
    return common::Bytes(data + offset, data + offset + length);
  }

  // 按出现顺序列出各 NAL 单元类型（起始码后一字节的低 5 位）：7=SPS、8=PPS、5=IDR。
  // 每次调用都扫描整帧，不需要时不要调用。
  std::vector<int> nal_types() const;
};

// 接收视频访问单元：与 feed() 调用同线程同步回调。
using AccessUnitSink = std::function<void(const AccessUnit&)>;

} // namespace hicar7::hisight
