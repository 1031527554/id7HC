// SPDX-License-Identifier: GPL-3.0-only
// 服务自检用的最小会话逻辑：只做"监听 → 接受 → 回显"，用来证明**服务二进制里的
// SocketRunner + 会话契约**这条链路真的跑得起来（真机/本机都能用）。
//
// 它不是协议实现：没有 nearby/auth/dmsdp/hisight 任何一层。真正的 SessionLogic 实现
// （ReceiverSession）在协议层移植完成后替换它。
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "session/session_types.h"

namespace hicar7::service {

class SmokeLogic : public session::SessionLogic {
public:
  using Reporter = std::function<void(const session::SessionEvent&)>;

  // host：监听地址；port：0 表示由系统分配（实际端口经 ControlListening 事件交回）。
  SmokeLogic(std::string host, int port, Reporter reporter);

  std::optional<std::int64_t> next_tick_at_millis() const override { return std::nullopt; }
  bool is_ended() const override { return ended_; }

  session::SessionOutputs start(std::int64_t now_millis) override;
  session::SessionOutputs on_listening(int id, int port, std::int64_t now_millis) override;
  session::SessionOutputs on_accepted(int id, const std::string& remote_host,
                                      std::int64_t now_millis) override;
  session::SessionOutputs on_connected(int id, std::int64_t now_millis) override;
  session::SessionOutputs on_data(int id, const std::uint8_t* data, std::size_t offset,
                                  std::size_t length, std::int64_t now_millis) override;
  session::SessionOutputs on_datagram(int id, const std::uint8_t* data, std::size_t offset,
                                      std::size_t length, std::int64_t now_millis) override;
  session::SessionOutputs on_closed(int id, std::int64_t now_millis) override;
  session::SessionOutputs on_io_error(int id, const std::string& message,
                                      std::int64_t now_millis) override;
  session::SessionOutputs on_tick(std::int64_t now_millis) override;
  session::SessionOutputs stop(std::int64_t now_millis) override;

  // 已收到的字节总数（自检输出用）。
  std::size_t received_bytes() const { return received_bytes_; }

private:
  void report(const session::SessionEvent& event);

  static constexpr int kListenId = 1;
  static constexpr int kConnectionId = 2;

  std::string host_;
  int port_ = 0;
  Reporter reporter_;
  bool ended_ = false;
  bool listening_reported_ = false;
  std::size_t received_bytes_ = 0;
};

} // namespace hicar7::service
