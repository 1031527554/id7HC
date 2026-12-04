// SPDX-License-Identifier: GPL-3.0-only
// 派生自 OpenHC (GPL-3.0-only) core/dmsdp/Framing.kt 与 Codecs.kt。
//
// 三层线上格式：
//   · 业务 20 TCP 会话帧：`0x7F ‖ EA(module) ‖ EA(载荷长度) ‖ 载荷 ‖ CRC16(小端)`
//   · 控制连接帧：`标志(1) ‖ 长度(BE16) ‖ 载荷`（0x00 明文 / 0xAB 加密 = IV(16) ‖ AES-CTR 密文）
//   · 控制载荷里的设备记录：`'$'(0x24) ‖ module(BE32) ‖ type(BE32) ‖ 长度(BE16) ‖ 数据`
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "common/aes_ctr.h"
#include "common/bytes.h"
#include "common/receive_buffer.h"

namespace hicar7::dmsdp {

using common::Bytes;

// ── 业务 20 TCP 的外层帧（Framing.kt:14-85）
struct SessionFrames {
  static constexpr std::uint8_t HEAD = 0x7F;
  static constexpr int MODULE_SESSION = 1;
  // 本机对单帧载荷的上限（不是协议规定的值）：首轮协商只有 16 字节。
  static constexpr int MAX_PAYLOAD = 10240;
  // 首轮协商的载荷长度（实测）。
  static constexpr int NEGOTIATION_BYTES = 16;

  static Bytes encode(int module, const Bytes& payload);

  // 首轮协商的应答载荷：`结果(1) ‖ 控制端口(BE16) ‖ 13 个 0`，结果 0 表示成功。
  // 端口是另开的控制连接监听端口，不是业务 20 自己的端口。
  static Bytes negotiation_reply(int control_port);
};

struct SessionFrame {
  int module = 0;
  Bytes payload;
};

// 业务 20 TCP 的流式拆帧，处理半包与粘包。
class SessionFrameDecoder {
public:
  void append(const std::uint8_t* data, std::size_t size, std::size_t offset, std::size_t length);
  void append(const Bytes& data) { append(data.data(), data.size(), 0, data.size()); }

  bool has_partial() const { return buffer_.size() > 0; }

  // 取下一个完整帧；字节不够返回 nullopt；格式或校验错误抛 MalformedMessage。
  std::optional<SessionFrame> next();

private:
  common::ReceiveBuffer buffer_;
};

// ── 控制连接的外层帧（Framing.kt:91-130）
struct ControlFrames {
  static constexpr std::uint8_t FLAG_PLAIN = 0x00;
  static constexpr std::uint8_t FLAG_ENCRYPTED = 0xAB;
  static constexpr int MAX_PAYLOAD = 0xFFFF;

  // 载荷不能为空且不超过 MAX_PAYLOAD；否则抛 RangeError。
  static Bytes encode(std::uint8_t flag, const Bytes& payload);
};

struct ControlFrame {
  bool encrypted = false;
  Bytes payload;
};

// 加密状态由会话逐帧判断，这里只拆。
class ControlFrameDecoder {
public:
  void append(const std::uint8_t* data, std::size_t size, std::size_t offset, std::size_t length);
  void append(const Bytes& data) { append(data.data(), data.size(), 0, data.size()); }

  bool has_partial() const { return buffer_.size() > 0; }
  std::optional<ControlFrame> next();

private:
  common::ReceiveBuffer buffer_;
};

// ── 控制载荷里的设备二进制记录（Framing.kt:132-183）
struct DeviceRecord {
  std::uint32_t module = 0;
  std::int32_t type = 0;
  Bytes data;
};

struct DeviceRecords {
  static constexpr std::uint8_t MARKER = 0x24;
  static constexpr int HEADER_BYTES = 11;
  // 发送时数据的上限：加密后整帧 `IV(16) + 记录头(11) + 数据` 不能超过两字节长度。
  static constexpr int MAX_SEND_DATA =
      ControlFrames::MAX_PAYLOAD - static_cast<int>(common::AesCtr::IV_BYTES) - HEADER_BYTES;

  static bool is_record(const Bytes& payload) {
    return !payload.empty() && payload[0] == MARKER;
  }

  // 一个载荷里可以连着多条记录；格式不对抛 MalformedMessage。
  static std::vector<DeviceRecord> parse_all(const Bytes& payload);

  // module 超出 32 位或数据为空/超长抛 RangeError。
  static Bytes encode(std::uint32_t module, std::int32_t type, const Bytes& data);
};

// ── Codecs.kt 的小工具（供本层各处使用）
// 大端写/读有符号 32 位整数（原样保留位模式）。
void put_s32_be(std::uint8_t* out, std::size_t offset, std::int32_t value);
std::int32_t read_s32_be(const std::uint8_t* data, std::size_t offset);

// 非空且全部是 ASCII 数字 0-9。
bool is_ascii_decimal(const std::string& text);

// 严格的 UTF-8 解码，非法序列抛 MalformedMessage（信息为 "$what 不是合法的 UTF-8"）。
std::string strict_utf8(const std::uint8_t* data, std::size_t size, std::size_t offset,
                        std::size_t length, const std::string& what);
inline std::string strict_utf8(const Bytes& data, const std::string& what) {
  return strict_utf8(data.data(), data.size(), 0, data.size(), what);
}

} // namespace hicar7::dmsdp
