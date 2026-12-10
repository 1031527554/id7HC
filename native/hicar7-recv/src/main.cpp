// SPDX-License-Identifier: GPL-3.0-only
// hicar7-recv —— BMW MGU (iDrive 7) HiCar 车机端原生服务
//
// 车机上真正跑的是 `--serve`（随包的 unit 就是这么起的）：协议 / 媒体 / 输入 / 音频 / 无线都在那里。
// 本文件是**入口点与自检**：
//   hicar7-recv --serve …      长驻服务（有线与无线共用一套 SocketRunner 泵；选项见启动时的 `usage:`）
//   hicar7-recv --version      打印版本
//   hicar7-recv --selftest     协议核心自检（不联网、不碰车辆；`check.sh` 用它）
//   hicar7-recv --selfcheck    只读环境自检（装机前/排障）
//   hicar7-recv --check-radio  只读：这块网卡现在能不能开热点、为什么不能
//   hicar7-recv --smoke-*      诊断模式（listen / video / applink）
//   无参数                     受监控的空转循环（**只为兜底**：万一有人不带参数起进程也不该退出）
//
// 无参数为什么空转：tool 单元（分支通道）由 updater 合成 Restart=always
// （mgu-store native/mgu-updater/js/sources.js:716-717），立即退出会变成重启风暴。
// 我们随包的 unit 走 `--serve …` ⇒ 车上不会走到这条分支 ✓。
#include <csignal>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "common/byte_reader.h"
#include "common/byte_writer.h"
#include "common/crc16_arc.h"
#include "common/ea.h"
#include "common/json.h"
#include "common/utf8.h"

#include "io/socket_runner.h"
#include "media/frame_file.h"
#include "net/wifi_radio_guard.h"
#include "service/app_link.h"
#include "service/selfcheck.h"
#include "service/serve.h"
#include "service/smoke_logic.h"

namespace {

// 服务自报的版本。必须与 native/hicar7-recv/component.json 的 version 一致
// （`--version` 与 `--selftest` 都打它，而 `check.sh` 的自证式诊断会把 `selftest: ok (x.y.z)` 打在装机日志里 ✓）。
constexpr const char* kVersion = "0.1.2";

volatile std::sig_atomic_t g_stop = 0;

void on_signal(int) { g_stop = 1; }

int self_test() {
  using namespace hicar7::common;
  int failures = 0;

  // CRC-16/ARC 公开校验值
  const std::string check = "123456789";
  const std::uint16_t crc = Crc16Arc::compute(reinterpret_cast<const std::uint8_t*>(check.data()),
                                              check.size());
  if (crc != 0xBB3D) {
    std::fprintf(stderr, "selftest: crc16 = %04x, expected bb3d\n", crc);
    ++failures;
  }

  // EA 变长整数往返
  // 注意：ByteReader 不持有缓冲区（见 common/byte_reader.h 的生命周期说明），
  // 必须先把字节放进具名变量，不能直接传 w.to_bytes() 的临时对象。
  const std::int32_t values[] = {0, 1, 127, 128, 300, 16383, 65535, Ea::MAX_VALUE};
  for (std::int32_t v : values) {
    ByteWriter w;
    w.ea(v);
    const Bytes encoded = w.to_bytes();
    ByteReader r(encoded);
    if (r.ea() != v) {
      std::fprintf(stderr, "selftest: ea round trip failed for %d\n", v);
      ++failures;
    }
  }

  // 严格 UTF-8 拒绝坏序列
  try {
    const Bytes bad = from_hex("eda080"); // 代理项码位
    (void)Utf8::decode_strict(bad);
    std::fprintf(stderr, "selftest: utf8 accepted a surrogate\n");
    ++failures;
  } catch (const Utf8Error&) {
    // 预期
  }

  // JSON 紧凑输出
  JsonValue obj = JsonValue::make_object();
  obj.put("cmdId", JsonValue::make_string("9"));
  const std::string compact = JsonCodec::encode_compact(obj);
  if (compact != "{\"cmdId\":\"9\"}") {
    std::fprintf(stderr, "selftest: json compact = %s\n", compact.c_str());
    ++failures;
  }

  if (failures == 0) {
    std::printf("selftest: ok (%s)\n", kVersion);
  }
  return failures == 0 ? 0 : 1;
}

int idle_loop() {
  std::signal(SIGTERM, on_signal);
  std::signal(SIGINT, on_signal);
  /* 这条是**兜底**，不是"功能未实现"：车上跑的是 `--serve …`（见本文件顶部）。
     真走到这里说明有人没带参数起了进程 —— 打印一句可自查的话，然后受监控地空转
     （立即退出会变成 systemd/unpacker 的重启风暴，见顶部注释）。 */
  std::printf("hicar7-recv %s: no mode argument (idling); run with --serve for the receiver, --selftest for a check\n",
              kVersion);
  std::fflush(stdout);
  while (!g_stop) {
    struct timespec ts;
    ts.tv_sec = 1;
    ts.tv_nsec = 0;
    nanosleep(&ts, nullptr);
  }
  std::printf("hicar7-recv: stopped\n");
  return 0;
}

// 自检模式：用真的 SocketRunner 跑一个最小的会话逻辑（监听 → 接受 → 回显），
// 证明"服务二进制 + 会话契约 + I/O 执行器"这条链路可用。**不是协议实现**。
int smoke_listen(const std::string& host, int port) {
  auto printer = [](const hicar7::session::SessionEvent& ev) {
    const std::string text = ev.to_string();
    std::printf("event: %s\n", text.c_str());
    std::fflush(stdout);
  };
  // 事件由执行器统一上报（SmokeLogic 自己的 reporter 留给单独驱动它的测试用）。
  hicar7::service::SmokeLogic logic(host, port, nullptr);
  hicar7::io::SocketRunner runner(logic, printer);

  std::signal(SIGTERM, on_signal);
  std::signal(SIGINT, on_signal);
  runner.start();
  while (!g_stop && !runner.is_terminated()) {
    runner.await_termination(200);
  }
  runner.close();
  const std::string failure = runner.failure_message();
  if (!failure.empty()) {
    std::fprintf(stderr, "hicar7-recv: runner failed: %s\n", failure.c_str());
    return 1;
  }
  std::printf("hicar7-recv: smoke session ended cleanly\n");
  return 0;
}

} // namespace

// 自检模式：写若干合成帧到帧文件并读回验证（M3 上机 bring-up 用）。
// 在车机上配合应用壳（gpu.video + videoOp）就能**不连手机先看到画面**。
int smoke_video(const std::string& path, int width, int height, int frames) {
  using namespace hicar7::media;
  if (!frames || frames < 1) frames = 30;

  if (!is_valid_video_path(path)) {
    std::fprintf(stderr,
                 "note: %s 不符合 /dev/shm/mgu-video-<name> 契约（本机自测可继续；上车必须是该路径）\n",
                 path.c_str());
  }

  VideoGeometry geometry;
  geometry.width = width;
  geometry.height = height;
  geometry.format = VideoFormat::I420;
  geometry.matrix = ColorMatrix::BT601;
  geometry.range = ColorRange::Limited;
  geometry.slots = 3;

  VideoFrameWriter writer(path, geometry);
  const std::size_t size = frame_bytes(geometry);
  const std::size_t y_size = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
  Bytes frame(size, 0);
  for (int i = 0; i < frames; ++i) {
    // Y：横向渐变 + 每帧右移 4 像素（人眼能看出在动）；U/V 恒定 128（灰）
    for (int y = 0; y < height; ++y) {
      const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(width);
      for (int x = 0; x < width; ++x) {
        frame[row + static_cast<std::size_t>(x)] =
            static_cast<std::uint8_t>((x + i * 4) & 0xFF);
      }
    }
    std::memset(frame.data() + y_size, 128, size - y_size);
    writer.write_frame(frame);
  }
  std::printf("smoke-video: wrote %d frame(s) %dx%d %s slots=%d seq=%u slot=%u frame_bytes=%zu\n",
              frames, width, height, "I420", geometry.slots, writer.seq(), writer.slot(), size);

  // 读回验证：头必须合法，最新帧的 U/V 平面必须是 128
  VideoFrameReader reader(path);
  if (!reader.read_header()) {
    std::fprintf(stderr, "smoke-video: read-back header invalid\n");
    return 1;
  }
  Bytes back;
  if (!reader.read_frame(back)) {
    std::fprintf(stderr, "smoke-video: read-back frame failed\n");
    return 1;
  }
  bool uv_ok = true;
  for (std::size_t i = y_size; i < back.size(); ++i) {
    if (back[i] != 128) {
      uv_ok = false;
      break;
    }
  }
  std::printf("smoke-video: read-back ok seq=%u slot=%u uv_all_128=%s\n", reader.seq(), reader.slot(),
              uv_ok ? "yes" : "no");
  if (!uv_ok) return 1;
  std::printf("smoke-video: OK\n");
  return 0;
}

// 自检模式：跑**应用链路**（control/events 两个 unix socket，行分隔 JSON）。
// 只验证"线"——收到的 op 按契约回一条形状正确的事件；真业务在编排器里。配 tools/app/interop-applink.js
// 用应用侧**真的** protocol.js 客户端来连，验证两边照同一份实现。
int smoke_applink(const std::string& control_path, const std::string& events_path, int seconds) {
  using hicar7::common::JsonValue;
  hicar7::service::AppLink::Options options;
  options.control_path = control_path;
  options.events_path = events_path;
  options.log = [](const std::string& text) {
    std::printf("applink: %s\n", text.c_str());
    std::fflush(stdout);
  };

  auto frame_event = [](std::uint32_t seq) {
    JsonValue event = JsonValue::make_object();
    event.put("ev", JsonValue::make_string("frame"));
    event.put("seq", JsonValue::make_number(std::to_string(seq)));
    event.put("w", JsonValue::make_number("1280"));
    event.put("h", JsonValue::make_number("720"));
    event.put("format", JsonValue::make_number("1"));
    return event;
  };
  auto ended_event = [](const std::string& reason) {
    JsonValue event = JsonValue::make_object();
    event.put("ev", JsonValue::make_string("ended"));
    event.put("reason", JsonValue::make_string(reason));
    return event;
  };

  std::uint32_t seq = 0;
  std::uint64_t unknown_ops = 0;
  hicar7::service::AppLink link(options, [&](const JsonValue& op) {
    const JsonValue* name = op.find("op");
    const std::string text = (name != nullptr && name->is_string()) ? name->text() : std::string();
    if (text == "start" || text == "status") {
      seq += 1;
      link.send_event(frame_event(seq));
    } else if (text == "stop") {
      link.send_event(ended_event("stopped"));
    } else {
      unknown_ops += 1;
    }
  });

  link.start();
  std::printf("smoke-applink: listening %s / %s\n", control_path.c_str(), events_path.c_str());
  std::fflush(stdout);

  std::signal(SIGTERM, on_signal);
  std::signal(SIGINT, on_signal);
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  while (!g_stop && std::chrono::steady_clock::now() < deadline) {
    link.poll(100);
  }
  std::printf("smoke-applink: ops=%llu malformed=%llu events_sent=%llu unknown=%llu\n",
              static_cast<unsigned long long>(link.ops_received()),
              static_cast<unsigned long long>(link.ops_malformed()),
              static_cast<unsigned long long>(link.events_sent()),
              static_cast<unsigned long long>(unknown_ops));
  link.close();
  return 0;
}

int main(int argc, char** argv) {
  // `--serve` 的选项：与模式开关分开收集（选项跟在 --serve 前后面都可以）
  bool serve_mode = false;
  // `--check-radio`：只读诊断"这块网卡能不能开热点、为什么不能"（不起服务、不需要身份文件）
  bool check_radio_mode = false;
  hicar7::service::ServeOptions serve_options;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--serve") {
      serve_mode = true;
      continue;
    }
    if (arg == "--identity" && i + 1 < argc) {
      serve_options.identity_path = argv[++i];
      continue;
    }
    if (arg == "--control" && i + 1 < argc) {
      serve_options.control_path = argv[++i];
      continue;
    }
    if (arg == "--events" && i + 1 < argc) {
      serve_options.events_path = argv[++i];
      continue;
    }
    if (arg == "--capture" && i + 1 < argc) {
      serve_options.capture_path = argv[++i];
      continue;
    }
    if (arg == "--frames" && i + 1 < argc) {
      serve_options.frame_path = argv[++i];
      continue;
    }
    if (arg == "--summary-json" && i + 1 < argc) {
      serve_options.summary_json_path = argv[++i];
      continue;
    }
    if (arg == "--relisten") {
      serve_options.relisten = true;
      continue;
    }
    if (arg == "--decode") {
      serve_options.decode = true;
      continue;
    }
    if (arg == "--drm" && i + 1 < argc) {
      serve_options.drm_device = argv[++i];
      continue;
    }
    if (arg == "--audio") {
      serve_options.audio = true;
      continue;
    }
    if (arg == "--mic") {
      serve_options.mic = true;
      continue;
    }
    if (arg == "--wireless") {
      serve_options.wireless = true;
      continue;
    }
    if (arg == "--check-radio") {
      check_radio_mode = true;
      continue;
    }
    if (arg == "--wifi-interface" && i + 1 < argc) {
      serve_options.wifi_interface = argv[++i];
      continue;
    }
    if (arg == "--wifi-ssid" && i + 1 < argc) {
      serve_options.wifi_ssid = argv[++i];
      continue;
    }
    if (arg == "--wifi-passphrase" && i + 1 < argc) {
      serve_options.wifi_passphrase = argv[++i];
      continue;
    }
    if (arg == "--wifi-frequency" && i + 1 < argc) {
      serve_options.wifi_frequency_mhz = std::atoi(argv[++i]);
      continue;
    }
    if (arg == "--wifi-local-ip" && i + 1 < argc) {
      serve_options.wifi_local_ip = argv[++i];
      continue;
    }
    if (arg == "--wifi-take-radio") {
      serve_options.wifi_take_radio = true;
      continue;
    }
    if (arg == "--pin-file" && i + 1 < argc) {
      serve_options.pin_file = argv[++i];
      continue;
    }
    if (arg == "--wifi-keep-hotspot") {
      serve_options.wifi_keep_hotspot = true;
      continue;
    }
    if (arg == "--wifi-ap-backend" && i + 1 < argc) {
      serve_options.wifi_ap_backend = argv[++i];
      continue;
    }
    if (arg == "--audio-channels" && i + 1 < argc) {
      const long value = std::strtol(argv[++i], nullptr, 10);
      if (value < 1 || value > 8) {
        std::fprintf(stderr, "hicar7-recv: --audio-channels 取值不合法：1..8（收到 %ld）\n", value);
        return 2;
      }
      serve_options.audio_channels = static_cast<int>(value);
      continue;
    }
    if (arg == "--audio-fill-pairs") {
      serve_options.audio_fill_pairs = true;   // 强制多声道时把 L/R 复制进每一对 ✓
      continue;
    }
    if (arg == "--audio-prefill-ms" && i + 1 < argc) {
      const long value = std::strtol(argv[++i], nullptr, 10);
      if (value < 0 || value > 2000) {
        std::fprintf(stderr, "hicar7-recv: --audio-prefill-ms 取值不合法：0..2000（收到 %ld）\n", value);
        return 2;
      }
      serve_options.audio_prefill_ms = static_cast<int>(value);
      continue;
    }
    if (arg == "--audio-device" && i + 1 < argc) {
      serve_options.audio_device = argv[++i];
      continue;
    }
    if (arg == "--mic-device" && i + 1 < argc) {
      serve_options.mic_device = argv[++i];
      continue;
    }
    if (arg == "--socket-mode" && i + 1 < argc) {
      // 八进制。默认 0666：不显式设置的话 root 下 socket 会是 0755，而应用是另一个 uid（连不上）
      const std::string text = argv[++i];
      char* end = nullptr;
      const long parsed = std::strtol(text.c_str(), &end, 8);
      if (end == nullptr || *end != '\0' || parsed <= 0 || parsed > 0777) {
        std::fprintf(stderr, "hicar7-recv: --socket-mode 需要 1..777 的八进制数（收到 \"%s\"）\n",
                     text.c_str());
        return 2;
      }
      serve_options.socket_mode = static_cast<int>(parsed);
      continue;
    }
    if (arg == "--trust" && i + 1 < argc) {
      serve_options.trust_path = argv[++i];
      continue;
    }
    if (arg == "--bluetooth" && i + 1 < argc) {
      serve_options.bluetooth_address = std::string(argv[++i]);
      continue;
    }
    if (arg == "--ip" && i + 1 < argc) {
      serve_options.local_ip = argv[++i];
      serve_options.local_ip_set = true;
      continue;
    }
    if (arg == "--port" && i + 1 < argc) {
      serve_options.control_port = static_cast<int>(std::strtol(argv[++i], nullptr, 10));
      continue;
    }
    if (arg == "--pin" && i + 1 < argc) {
      serve_options.pin = std::string(argv[++i]);
      continue;
    }
    if (arg == "--video" && i + 3 < argc) { // --video <w> <h> <fps>
      const long width = std::strtol(argv[++i], nullptr, 10);
      const long height = std::strtol(argv[++i], nullptr, 10);
      const long fps = std::strtol(argv[++i], nullptr, 10);
      /* 取值**当时就说清楚**：不合法的值会让手机协商出垃圾画面 ✗，静默夹取又会让人以为生效了 ✗。
         例：`--video 1920 720 60`（面板整屏 60fps，本机默认仍是 1280 720 30 ✓）。 */
      if (width < 320 || width > 4096 || height < 240 || height > 4096 || fps < 10 || fps > 120) {
        std::fprintf(stderr,
                     "hicar7-recv: --video 取值不合法：宽 320..4096、高 240..4096、帧率 10..120（收到 %ld %ld %ld）\n",
                     width, height, fps);
        return 2;
      }
      serve_options.width = static_cast<int>(width);
      serve_options.height = static_cast<int>(height);
      serve_options.fps = static_cast<int>(fps);
      continue;
    }
    if (arg == "--version" || arg == "-v") {
      std::printf("hicar7-recv %s\n", kVersion);
      return 0;
    }
    if (arg == "--selftest") {
      return self_test();
    }
    if (arg == "--help" || arg == "-h") {
      std::printf("usage: hicar7-recv [--version|--selftest|--selfcheck|--smoke-listen <port>|"
                  "--smoke-video <path> <w> <h> [frames]|--smoke-applink <control> <events> [秒]|"
                  "--serve [options]|--help]\n"
                  "  --selftest             协议核心的轻量自检（不联网、不碰车辆）\n"
                  "  --selfcheck            在**本机**用公开向量核对已移植模块（上车第一步跑这个）\n"
                  "  --smoke-listen <port>  自检：监听并回显（CONNECT 后立刻收到一行问候）\n"
                  "  --smoke-video <path>   自检：写合成帧到帧文件并读回验证（M3 上机 bring-up）\n"
                  "  --smoke-applink <control> <events>  自检：跑应用链路（行分隔 JSON；路径可用 tcp:host:port）\n"
                  "  --serve                正式模式：跑真会话（选项见下）\n"
                  "     --identity <path>   身份文件（默认 /var/opt/hicar7-recv/current/openhc-identity.json）\n"
                  "     --control/--events <path>  应用 socket（默认 /run/hicar7-recv/{control,events}.sock）\n"
                  "     --capture <path>    把投屏访问单元原样落盘（车机上用 ffmpeg 验）\n"
                  "     --frames <path>     帧文件路径（默认 /dev/shm/mgu-video-hicar7；**注入解码器后**才写）\n"
                  "     --summary-json <path>  结束时写计数器 JSON（回归基线用，见 docs/serve.md §7）\n"
                  "     --socket-mode <octal>  unix socket 权限（默认 666；知道应用组后可收紧为 660）\n"
                  "     --relisten          会话结束后继续监听（车机常驻用；默认服务一次就退出）\n"
                  "     --ip <ip> --port <n> --bluetooth <addr> --pin <code> --video <w> <h> <fps>\n"
                  "  (no arguments: idle)\n");
      return 0;
    }
    if (arg == "--selfcheck") {
      return hicar7::service::run_selfcheck();
    }
    if (arg == "--smoke-applink") {
      if (i + 2 >= argc) {
        std::fprintf(stderr, "hicar7-recv: --smoke-applink needs <control.sock> <events.sock> [seconds]\n");
        return 2;
      }
      const std::string control = argv[++i];
      const std::string events = argv[++i];
      int seconds = 20;
      if (i + 1 < argc) seconds = static_cast<int>(std::strtol(argv[++i], nullptr, 10));
      if (seconds <= 0) seconds = 20;
      return smoke_applink(control, events, seconds);
    }
    if (arg == "--smoke-video") {
      if (i + 3 >= argc) {
        std::fprintf(stderr, "hicar7-recv: --smoke-video needs <path> <w> <h> [frames]\n");
        return 2;
      }
      const std::string path = argv[++i];
      const int width = static_cast<int>(std::strtol(argv[++i], nullptr, 10));
      const int height = static_cast<int>(std::strtol(argv[++i], nullptr, 10));
      int frames = 30;
      if (i + 1 < argc) frames = static_cast<int>(std::strtol(argv[++i], nullptr, 10));
      return smoke_video(path, width, height, frames);
    }
    if (arg == "--smoke-listen") {
      if (i + 1 >= argc) {
        std::fprintf(stderr, "hicar7-recv: --smoke-listen needs a port\n");
        return 2;
      }
      const std::string port_text = argv[++i];
      const long parsed = std::strtol(port_text.c_str(), nullptr, 10);
      if (parsed < 0 || parsed > 65535) {
        std::fprintf(stderr, "hicar7-recv: bad port: %s\n", port_text.c_str());
        return 2;
      }
      return smoke_listen("127.0.0.1", static_cast<int>(parsed));
    }
    std::fprintf(stderr, "hicar7-recv: unknown argument: %s\n", arg.c_str());
    return 2;
  }
  if (check_radio_mode) {
    /* 只读诊断：这块网卡现在能不能开热点、为什么不能。**复用同一份护栏逻辑**（不会跟服务跑偏），
       不起服务、也不需要身份文件。退出码：0 = 可以开；3 = 被护栏拒绝。 */
    const hicar7::net::RadioFacts facts =
        hicar7::net::read_radio_facts(serve_options.wifi_interface, serve_options.wifi_local_ip);
    const hicar7::net::GuardDecision decision = hicar7::net::check_wifi_radio(facts);
    if (decision.ok) {
      std::printf("check-radio: OK —— 可以在 %s 上开热点\n", serve_options.wifi_interface.c_str());
      return 0;
    }
    std::printf("check-radio: 拒绝 —— %s\n", decision.reason.c_str());
    std::printf("check-radio: 短码 %s（应用会显示这个）\n",
                hicar7::net::wifi_start_error_code(decision.reason));
    return 3;
  }
  if (serve_mode) {
    std::signal(SIGTERM, on_signal);
    std::signal(SIGINT, on_signal);
    try {
      return hicar7::service::run_serve(serve_options, &g_stop);
    } catch (const std::exception& e) {
      // 启动阶段的问题（身份文件不合法、socket 建不起来）给明确原因与退出码，别只在日志里留一行
      std::fprintf(stderr, "hicar7-recv: serve failed: %s\n", e.what());
      return 3;
    }
  }
  return idle_loop();
}
