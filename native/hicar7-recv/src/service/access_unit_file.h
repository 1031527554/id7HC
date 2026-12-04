// SPDX-License-Identifier: GPL-3.0-only
// 访问单元落盘（M3 用）：把投屏层交出来的 H.264 访问单元原样追加到一个文件里，
// 车上/离线都能用 `ffmpeg -v error -i out.h264` 验——这正是设计文档 M3 的出口判据之一。
//
// 为什么先做落盘而不是解码：解码器要等 M0 的硬解结论，但"码流有没有拿到、是不是完整关键帧起始、
// 丢了多少段"这些事实**现在就能留证**。文件大小有上限（超了记 dropped 并停止写），避免把车机
// 分区写满——上限触发不是错误，是可观测的状态。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "session/layers.h"

namespace hicar7::service {

// 追加写文件，带去重/上限/计数。
class AccessUnitFile {
public:
  // limit_bytes=0 表示不限。文件打不开时构造抛 RangeError（调用方决定是否致命）。
  AccessUnitFile(std::string path, std::size_t limit_bytes);
  ~AccessUnitFile();

  AccessUnitFile(const AccessUnitFile&) = delete;
  AccessUnitFile& operator=(const AccessUnitFile&) = delete;

  // 追加一段；返回是否真的写下去（超上限或写失败返回 false 并计数）。
  bool write(const std::uint8_t* data, std::size_t size);

  bool is_open() const { return fd_ >= 0; }
  std::size_t written_bytes() const { return written_bytes_; }
  std::uint64_t writes() const { return writes_; }
  std::uint64_t dropped_writes() const { return dropped_writes_; }
  std::uint64_t dropped_bytes() const { return dropped_bytes_; }

private:
  std::string path_;
  std::size_t limit_bytes_;
  int fd_ = -1;
  std::size_t written_bytes_ = 0;
  std::uint64_t writes_ = 0;
  std::uint64_t dropped_writes_ = 0;
  std::uint64_t dropped_bytes_ = 0;
};

// 视频回调：只计数、可选落盘。**不**在这里解码（M0 后再接 media::VideoPipeline）。
class RecordingSink : public session::VideoSink {
public:
  explicit RecordingSink(std::string capture_path, std::size_t limit_bytes = 0);

  void on_access_unit(const session::AccessUnit& unit) override;

  std::uint64_t units() const { return units_; }
  std::uint64_t bytes() const { return bytes_; }
  std::uint64_t keyframes() const { return keyframes_; }
  std::uint64_t gaps() const { return gaps_; }              // 上游报"前面丢了数据"的次数
  std::uint64_t gap_units() const { return gap_units_; }    // 丢数据后收到的第一段（可能不是关键帧）
  AccessUnitFile& file() { return file_; }

private:
  AccessUnitFile file_;
  std::uint64_t units_ = 0;
  std::uint64_t bytes_ = 0;
  std::uint64_t keyframes_ = 0;
  std::uint64_t gaps_ = 0;
  std::uint64_t gap_units_ = 0;
  bool gap_pending_ = false;
};

} // namespace hicar7::service
