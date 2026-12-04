// SPDX-License-Identifier: GPL-3.0-only
// mgu-render 的视频帧文件契约（上游 docs：mgu-store/native/mgu-render/PROTOCOL.md "Video"）。
//
//   /dev/shm/mgu-video-<name>：64 字节头 + nslot 帧，每帧 w*h*3/2 字节、行间无填充。
//   头是 16 个小端 32 位字：
//     0 magic 0x4656474d("MGVF")  1 version(=1)  2,3 w,h(偶数,16..2048)  4 seq  5 slot
//     6 nslot(1..4)  7 matrix(0 BT.601/1 BT.709)  8 range(0 limited/1 full)  9 format(0 I420/1 NV12)
//     10-15 零
//   **写序**：填 (slot+1)%nslot → 更新 slot → seq+1。nslot=3 时写者与被读帧相隔两帧。
//   路径名只能是字母/数字/-/_/.，不以 '.' 开头，≤64 字符；必须是**普通文件**、打开时不跟随符号链接；
//   属主必须是应用 uid、root 或 nobody（车机侧服务以 root 运行，见 docs/media-input-path.md §4.3）。
//
// 本模块只做"写帧文件/读帧文件"，不碰渲染器连接（那是应用壳的事）。
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "common/bytes.h"
#include "common/error.h"

namespace hicar7::media {

using common::Bytes;
using common::RangeError;

inline constexpr std::uint32_t kHeaderMagic = 0x4656474d; // "MGVF"
inline constexpr std::size_t kHeaderBytes = 64;
inline constexpr int kMinSide = 16;
inline constexpr int kMaxSide = 2048;
inline constexpr std::size_t kAppVideoLimitBytes = 12 * 1024 * 1024; // 单应用（按 w*h*3 计）

enum class VideoFormat : std::uint32_t { I420 = 0, NV12 = 1 };
enum class ColorMatrix : std::uint32_t { BT601 = 0, BT709 = 1 };
enum class ColorRange : std::uint32_t { Limited = 0, Full = 1 };

struct VideoGeometry {
  int width = 0;
  int height = 0;
  VideoFormat format = VideoFormat::I420;
  ColorMatrix matrix = ColorMatrix::BT601;
  ColorRange range = ColorRange::Limited;
  int slots = 3; // 1..4；3 是推荐值（写者领先两帧）
};

// 校验几何：w/h 偶数且 16..2048、slots 1..4。不合法抛 RangeError。
void validate_geometry(const VideoGeometry& geometry);

// 单帧字节数 = w*h*3/2。
std::size_t frame_bytes(const VideoGeometry& geometry);

// 渲染器按 w*h*3 计额度（单应用 12 MiB）。
bool fits_app_limit(const VideoGeometry& geometry, std::size_t limit = kAppVideoLimitBytes);

// 路径是否符合契约（/dev/shm/mgu-video-<name>）。
bool is_valid_video_path(const std::string& path);

// 写帧文件。生命周期内持有 fd；析构关闭（文件留在 /dev/shm，由下次启动复用/覆盖）。
class VideoFrameWriter {
public:
  // 创建/打开并 ftruncate 到 header + slots*frame_bytes；已存在则复用（覆盖写）。
  // 不是普通文件、或打开时遇到符号链接 → RangeError。
  VideoFrameWriter(const std::string& path, const VideoGeometry& geometry);
  ~VideoFrameWriter();

  VideoFrameWriter(const VideoFrameWriter&) = delete;
  VideoFrameWriter& operator=(const VideoFrameWriter&) = delete;

  // frame 必须正好 frame_bytes(geometry) 字节。
  void write_frame(const std::uint8_t* frame);
  void write_frame(const Bytes& frame) { write_frame(frame.data()); }

  std::uint32_t seq() const { return seq_; }
  std::uint32_t slot() const { return slot_; }
  const VideoGeometry& geometry() const { return geometry_; }
  const std::string& path() const { return path_; }

private:
  void write_word(std::size_t index, std::uint32_t value);

  std::string path_;
  VideoGeometry geometry_;
  int fd_ = -1;
  std::uint32_t seq_ = 0;
  std::uint32_t slot_ = 0;
};

// 读帧文件（测试与进程内消费者用）。头不合法时 read_header 返回 false（渲染器此时画上一帧/不画）。
class VideoFrameReader {
public:
  explicit VideoFrameReader(const std::string& path);
  ~VideoFrameReader();

  VideoFrameReader(const VideoFrameReader&) = delete;
  VideoFrameReader& operator=(const VideoFrameReader&) = delete;

  bool read_header();
  const VideoGeometry& geometry() const { return geometry_; }
  std::uint32_t seq() const { return seq_; }
  std::uint32_t slot() const { return slot_; }
  bool header_ok() const { return header_ok_; }

  // 读当前 slot 的帧；失败（头不合法/读不满）返回 false。
  bool read_frame(Bytes& out);

private:
  std::string path_;
  int fd_ = -1;
  VideoGeometry geometry_;
  std::uint32_t seq_ = 0;
  std::uint32_t slot_ = 0;
  bool header_ok_ = false;
};

} // namespace hicar7::media
