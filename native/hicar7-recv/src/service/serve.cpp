// SPDX-License-Identifier: GPL-3.0-only
#include "service/serve.h"

#include <fcntl.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

#include "auth/system_random.h"
#include "auth/trust_store.h"
#include "auth/trust_store_file.h"
#include "common/error.h"
#include "media/vaapi_decoder.h"
#include "media/alsa_audio_sink.h"
#include "media/alsa_audio_capture.h"   // 麦克风采集（--mic ✓）
#include "nearby/pairing_qr_code.h"
#include "nearby/pairing_code.h"

#include <random>
#include <fstream>   // 连接码持久化（自动重连：跨重启沿用同一个码）

#include "net/ap_process.h"
#include "net/posix_ap_launcher.h"
#include "net/spawn_command_runner.h"
#include "session/wifi_network_platform.h"
#include "session/wireless_platform_driver.h"
#include "session/wireless_session.h"
#include "common/identity.h"
#include "common/json.h"
#include "io/socket_runner.h"
#include "service/access_unit_file.h"
#include "service/video_pipeline_sink.h"
#include "service/app_link.h"
#include "service/log_ring.h"
#include "service/serve_bridge.h"
#include "session/layers.h"
#include "session/receiver_config.h"
#include "session/receiver_session.h"

namespace hicar7::service {
namespace {

/* SIGTERM/SIGINT：systemd 停服务时要能**干净收尾并写摘要**（否则 --summary-json 白设）。
   信号处理器里只置标志，真正收尾在主循环里做（async-signal-safe）。 */
volatile std::sig_atomic_t g_shutdown = 0;

extern "C" void on_shutdown_signal(int) { g_shutdown = 1; }

bool shutdown_requested() { return g_shutdown != 0; }

using common::IdentityAssets;
using common::JsonValue;
using common::RangeError;

std::string read_text_file(const std::string& path, std::string& error) {
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    error = "读不到身份文件：" + path + "（" + std::strerror(errno) + "）";
    return std::string();
  }
  std::string out;
  char buffer[4096];
  for (;;) {
    const ssize_t n = ::read(fd, buffer, sizeof(buffer));
    if (n > 0) {
      if (out.size() + static_cast<std::size_t>(n) > 1024 * 1024) { // 身份文件不该有 1 MiB
        error = "身份文件过大：" + path;
        break;
      }
      out.append(buffer, static_cast<std::size_t>(n));
      continue;
    }
    if (n == 0) break;
    if (errno == EINTR) continue;
    error = "读身份文件失败：" + path;
    break;
  }
  ::close(fd);
  return out;
}

JsonValue number(std::uint64_t value) { return JsonValue::make_number(std::to_string(value)); }

/* 应用给的"要几行日志"：只接受十进制正整数，钳到 [1, limit]；解析不了就用 fallback
   （坏输入不致命 —— 与协议层"不因为一条坏报文打死任何一方"一致 ✓）。 */
std::uint64_t clamp_count(const std::string& text, std::uint64_t fallback, std::uint64_t limit) {
  if (text.empty() || text.size() > 9) return fallback;
  std::uint64_t value = 0;
  for (const char ch : text) {
    if (ch < '0' || ch > '9') return fallback;
    value = value * 10 + static_cast<std::uint64_t>(ch - '0');
  }
  if (value == 0) return 1;
  return value > limit ? limit : value;
}

JsonValue log_event(const std::string& text) {
  JsonValue event = JsonValue::make_object();
  event.put("ev", JsonValue::make_string("log"));
  event.put("text", JsonValue::make_string(text));
  return event;
}

/* 结束时把计数器写成 JSON：回归脚本按字段比对（见 docs/serve.md §7）。
   只写**确定性**字段；端口/时间一类会变的不写进去。 */
void write_summary_json(const std::string& path, const JsonValue& summary) {
  const std::string text = common::JsonCodec::encode_compact(summary) + "\n";
  const std::string tmp = path + ".tmp";
  const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  if (fd < 0) throw RangeError("写服务摘要失败：" + tmp);
  const char* data = text.data();
  std::size_t left = text.size();
  while (left > 0) {
    const ssize_t n = ::write(fd, data, left);
    if (n > 0) {
      data += n;
      left -= static_cast<std::size_t>(n);
      continue;
    }
    if (n < 0 && errno == EINTR) continue;
    ::close(fd);
    throw RangeError("写服务摘要失败：" + tmp);
  }
  ::fsync(fd);
  ::close(fd);
  if (::rename(tmp.c_str(), path.c_str()) != 0) {
    throw RangeError("服务摘要落盘失败：" + path);
  }
}

} // namespace

int run_serve(const ServeOptions& options, const volatile std::sig_atomic_t* stop) {
  // systemd stop / Ctrl-C：置标志 → 主循环收尾 → 写摘要
  g_shutdown = 0;
  std::signal(SIGTERM, on_shutdown_signal);
  std::signal(SIGINT, on_shutdown_signal);

  /* 日志环形缓冲：应用里"查看日志"浮层的数据源（**只内存、不落盘** —— 2026-12-04 车主决定）。
     挂上钩子之后，下面所有 logf_out/logf_err 的日志都会**同时**留一份最近 256 行给应用来取；
     标准输出/标准错误的内容**一个字节都不变**（既有 harness 仍按原文解析 ✓）。 */
  LogRing log_ring;
  set_global_log_ring(&log_ring);

  // ── 身份
  std::string error;
  const std::string identity_text = read_text_file(options.identity_path, error);
  if (!error.empty()) {
    logf_err("hicar7-recv: %s\n", error.c_str());
    return 2;
  }
  IdentityAssets identity = IdentityAssets::parse(identity_text); // 不合法会抛，由调用方兜

  // ── 随机源与信任库
  auth::SystemRandom random;
  // 信任库落盘：免码回连要活过重启。文件不存在 = 首次运行；**损坏/版本不认识 = 启动失败**——
  // 静默清空会悄悄让用户重新配对，是最难排查的那种"体验故障"。
  std::unique_ptr<auth::FileTrustStore> trust;
  try {
    trust = std::make_unique<auth::FileTrustStore>(
        auth::FileTrustStore::Options{options.trust_path, /*fsync=*/true, /*sync_directory=*/true});
  } catch (const std::exception& e) {
    throw RangeError("信任库打不开（" + options.trust_path + "）：" + e.what() +
                     "。损坏的信任库不会被自动清空；确实要重新配对时请手动删除该文件");
  }

  // ── 配置
  session::DisplaySettings display;
  display.width = options.width;
  display.height = options.height;
  display.fps = options.fps;
  display.dpi = options.dpi;
  display.density = 1.0;
  /* --bluetooth 的值必须**真的可用**（systemd 变量没展开、空串、写错都会走到这里）。
     必须在下面构造 config **之前**判断：config 不接受坏值，会直接抛出去，
     那样就永远走不到"说明并退回有线"的分支。 */
  const bool bluetooth_usable = options.bluetooth_address.has_value() &&
                                !options.bluetooth_address->empty() &&
                                common::BluetoothAddress::is_valid(*options.bluetooth_address);
  const std::optional<std::string> bluetooth_for_config =
      bluetooth_usable ? options.bluetooth_address : std::nullopt;
  session::ReceiverConfig config(std::move(identity), bluetooth_for_config, options.local_ip,
                                 options.control_port, display, *trust, random, /*wall_clock=*/{},
                                 options.pin, options.touch_input, options.key_input,
                                 options.media_key_input,
                                 /*control_bind_host=*/session::ReceiverConfig::WILDCARD(),
                                 /*control_local_filter=*/options.local_ip_set);
  if (!options.local_ip_set) {
    logf_err("hicar7-recv: 有线控制通道：关闭本机地址筛选（未给 --local-ip；车机在 USB 侧的地址是动态的，"
                 "开着筛选会把手机连上就踢掉）\n");
  }

  // ── 层、视频汇、编排器
  session::ProductionLayers layers(config);  // 配对二维码载荷：扫码配对的前提是"知道车机真实蓝牙地址 + 这次要用的 6 位连接码"。
  /* 无线流程**必须由车机预先把码定下来**（写进二维码；否则手机无从得知）。
     没给 --pin 就自己生成一个 —— 装上就能用，不需要谁在车机上敲数字。
     有线流程保持原样：码由手机配对时给出（见 ServeOptions::pin 的注释）。
     码本身**不打日志**：它只上屏（二维码 + 应用显示）。 */
  std::optional<std::string> effective_pin = options.pin;
  /* 自动重连：连接码要**跨重启稳定**，否则手机记住的旧码会认证失败 ✗。
     规则：显式 --pin 优先 ✓；否则看 pin_file 里有没有可用的码（有就沿用 ✓）；都没有才生成并写回 ✓。 */
  bool pin_loaded_from_file = false;
  if (!effective_pin.has_value() && !options.pin_file.empty()) {
    std::ifstream in(options.pin_file);
    std::string saved;
    if (in && std::getline(in, saved)) {
      while (!saved.empty() && (saved.back() == '\n' || saved.back() == '\r' || saved.back() == ' ')) {
        saved.pop_back();
      }
      if (nearby::is_valid_pin_code(saved)) {
        effective_pin = saved;
        pin_loaded_from_file = true;
      }
    }
  }
  if (options.wireless && !effective_pin.has_value()) {
    std::random_device device;
    std::uniform_int_distribution<int> digit(0, 9);
    effective_pin = nearby::generate_pin_code([&device, &digit] { return digit(device); });
    logf_out("hicar7-recv: 无线模式：本次连接码由车机生成（上屏显示，二维码里也带）\n");
    /* 新生成的码**写回文件**：下次启动沿用它 ⇒ 已配对的手机可直接重连（自动重连的前提 ✓）*/
    if (!options.pin_file.empty()) {
      std::ofstream out(options.pin_file, std::ios::trunc);
      if (out) {
        out << *effective_pin << "\n";
        logf_err("hicar7-recv: 已保存连接码到 %s（下次启动沿用；改它=换码）\n",
                     options.pin_file.c_str());
      } else {
        logf_err("hicar7-recv: 连接码保存不了（%s）：重启后会换新码，手机需重新配对\n",
                     options.pin_file.c_str());
      }
    }
  } else if (pin_loaded_from_file) {
    logf_err("hicar7-recv: 沿用已保存的连接码（%s）⇒ 已配对的手机可直接重连\n",
                 options.pin_file.c_str());
  }
  /* --bluetooth 的可用性上面已经判过：不可用就当作"没给"，无线分支会说明并退回有线。 */
  std::optional<std::string> effective_bluetooth = bluetooth_for_config;
  /* 起网受阻时给应用的**短 ASCII 码**（屏幕字体只有 ASCII；详细中文原因进日志）。
     最典型的一种：原生无线 CarPlay 占着 Wi-Fi ⇒ 我们拒绝开热点，屏幕显示 WIFI BUSY。 */
  std::string wireless_error_code;
  /* **启动就过护栏**，别等手机来请求热点才发现：Wi-Fi 被原生 CarPlay/上行占着时，
     这里就说明并退回有线（有线也能用；这正是不破坏 CarPlay 的做法）。 */
  bool wireless_radio_ok = true;
  /* 给屏幕看的状态：`wired`（退回有线）/ `wireless`（无线，未接管）/ `takeover`（按你的选择接管了无线电，
     期间 CarPlay 暂停）；再加一个后端名（hostapd / connmanctl / busctl）让现场一眼看出走的哪条路。 */
  std::string wireless_mode = "wired";
  std::string wireless_backend;
  /* 起网**运行期**失败（不是参数问题）：那就**放弃无线**、本次及以后只跑有线。
     否则服务会留在无线分支里空等一台永远连不上的手机 ✗（承诺的是"起不来就退回有线" ✓）。 */
  bool wireless_gave_up = false;
  /* 起网工具：优先 connmanctl，其次 busctl（车机实测 busctl 在、net.connman 在 D-Bus 上）。
     两个都没有 ⇒ 无线这条路现在走不了，明确说明并**退回有线**（不静默、不空转）。 */
  std::optional<net::TetherTool> tether_tool;
  if (options.wireless && effective_bluetooth.has_value() && !options.wifi_ssid.empty() &&
      !options.wifi_local_ip.empty()) {
    tether_tool = net::pick_tether_tool(net::connmanctl_available(), net::busctl_available());
    if (!tether_tool.has_value()) {
      logf_err("hicar7-recv: 起网需要 connmanctl 或 busctl，两样都没有：本次退回有线路径\n");
      wireless_radio_ok = false;
    } else {
      logf_err("hicar7-recv: 起网工具 %s\n",
                   *tether_tool == net::TetherTool::Connmanctl ? "connmanctl" : "busctl(connman D-Bus)");
    }
  }
  /* 前提：配置面得先齐（SSID 与车机 IP 都给了）—— 否则先报"起网参数不可用"更有用，
     不要在还没配好时就去抱怨无线电。 */
  if (options.wireless && effective_bluetooth.has_value() && !options.wifi_ssid.empty() &&
      !options.wifi_local_ip.empty()) {
    const net::RadioFacts facts =
        net::read_radio_facts(options.wifi_interface, options.wifi_local_ip);
    net::RadioFacts intent = facts;
    intent.takeover_allowed = options.wifi_take_radio;   // 车主的选择：允许互斥，但不能弄坏
    const net::GuardDecision guard = net::check_wifi_radio(intent);
    if (!guard.ok) {
      wireless_error_code = net::wifi_start_error_code(guard.reason);
      logf_err("hicar7-recv: 无线起网被护栏拒绝（%s）：%s；本次退回有线路径\n",
                   wireless_error_code.c_str(), guard.reason.c_str());
      wireless_radio_ok = false;
    } else if (!guard.warning.empty()) {
      logf_err("hicar7-recv: 无线接管无线电：%s\n", guard.warning.c_str());
      wireless_mode = "takeover";   // 软条件放行 ⇒ 屏幕要能看出"这是接管，CarPlay 暂停中"
    }
  }
  if (options.wireless && options.bluetooth_address.has_value() && !bluetooth_usable) {
    logf_err("hicar7-recv: --bluetooth 的值不可用（空或格式不对）：无线要车机真实公共地址，"
                 "本次退回有线路径\n");
  }
  // 缺任何一样都**如实给出原因**（屏幕要能说清为什么没有二维码），而不是崩掉或静默。
  nearby::PairingInfo pairing;
  if (!effective_pin.has_value()) {
    pairing.reason = "还没定下这次配对的 6 位连接码（--pin 未给），二维码要等码定下来才能显示";
  } else {
    nearby::PairingQrInput qr_input;
    qr_input.host = config.identity().host();
    qr_input.bluetooth_address = effective_bluetooth.value_or("");
    qr_input.pin = *effective_pin;
    qr_input.supports_usb = false;   // 本机只做无线（USB 路线尚未实现）
    pairing = nearby::make_pairing_info(qr_input);
  }
  // 音频播放（M6）：打开就交给层（层用自己的会话密钥建数据面）；打不开**明确报告并继续**——
  // 数据连接照样建立、字节照样计数，只是不放声音（不静默降级、不假装出声）。
  std::unique_ptr<media::AlsaAudioSink> audio_sink;
  if (options.audio) {
    media::AlsaSinkConfig alsa_config;
    alsa_config.device = options.audio_device;
    // 面向车机 SmartX sink 的三项（默认全关 ⇒ 与以前一致 ✓，见 docs/on-car-runbook.md §3）
    alsa_config.device_channels = options.audio_channels;
    alsa_config.fill_pairs = options.audio_fill_pairs;
    alsa_config.prefill_ms = options.audio_prefill_ms;

    std::string audio_error;
    audio_sink = media::AlsaAudioSink::create(alsa_config, &audio_error);
    if (audio_sink == nullptr) {
      logf_err("hicar7-recv: --audio：%s——本次不播声音（数据连接仍会建立并计数）\n",
                   audio_error.c_str());
    } else {
      layers.set_audio_sink(audio_sink.get());
      logf_err("hicar7-recv: --audio：%s\n", audio_sink->describe().c_str());
    }
  }
  // 麦克风采集（M6c）：**只有真的打开成功才对外声明** ✓（声明与能力一致的原则）。
  // 打不开（没有设备 / 被厂商栈占着 / alsa-lib 缺 snd_pcm_readi）就**不声明麦克风** ✓，
  // 如实报告原因并继续 —— 投屏与控制完全不受影响 ✓（麦克风是加分项，不能连累主功能）。
  std::unique_ptr<media::AlsaAudioCapture> mic_capture;
  if (options.mic) {
    media::AlsaCaptureConfig mic_config;
    mic_config.device = options.mic_device;
    std::string mic_error;
    mic_capture = media::AlsaAudioCapture::create(mic_config, &mic_error);
    if (mic_capture == nullptr) {
      logf_err("hicar7-recv: --mic：%s——本次不声明麦克风（投屏不受影响）\n",
                   mic_error.c_str());
    } else if (!mic_capture->open(16000, 1)) {
      // 采样率/声道必须与声明一致（16kHz 单声道 ⇒ 手机侧算出来是 PCM ✓）
      logf_err("hicar7-recv: --mic：打不开采集设备 %s：%s——本次不声明麦克风\n",
                   mic_config.device.c_str(), mic_capture->last_error().c_str());
      mic_capture.reset();
    } else {
      // 采集打开成功 ⇒ 才声明麦克风 ✓ 并把采集交给层 ✓（**声明与能力一致**）
      config.set_mic_profile_json(hicar7::dmsdp::audio::MicProfile::pcm_16k_mono().json());
      layers.set_mic_capture(mic_capture.get());
      logf_err("hicar7-recv: --mic：%s\n", mic_capture->describe().c_str());
    }
  }
  // 事件桥先建好：视频汇写了帧要立刻通知应用（协议线程 → 队列 → 主线程发出去）
  EventQueue queue;
  // M3 通路：访问单元先落盘/计数；**注入解码器后**才会写帧文件并通知应用。
  // `--decode` 打开真硬解（VA-API）；打不开时**明确报告原因并继续**（不静默降级、不假装出画面）。
  std::unique_ptr<media::VaapiDecoder> decoder;
  int drm_fd = -1;
  if (options.decode) {
    drm_fd = ::open(options.drm_device.c_str(), O_RDWR | O_CLOEXEC);
    if (drm_fd < 0) {
      logf_err("hicar7-recv: --decode：打不开 %s（%s）——本次不解码\n",
                   options.drm_device.c_str(), std::strerror(errno));
    } else {
      media::VaapiDecoderConfig decode_config;
      decode_config.drm_fd = drm_fd;
      std::string decode_error;
      decoder = media::VaapiDecoder::create(decode_config, &decode_error);
      if (decoder == nullptr) {
        logf_err("hicar7-recv: --decode：解码器初始化失败：%s——本次不解码\n",
                     decode_error.c_str());
      } else {
        logf_err("hicar7-recv: --decode：硬解已启用（%s）\n", decoder->describe().c_str());
      }
    }
  }
  PipelineVideoSink::Options sink_options;
  sink_options.capture_path = options.capture_path;
  sink_options.capture_limit_bytes = options.capture_limit_bytes;
  sink_options.frame_path = options.frame_path;
  sink_options.geometry.width = options.width;
  sink_options.geometry.height = options.height;
  sink_options.geometry.format = media::VideoFormat::NV12; // 渲染器 ≥0.6.24 支持 NV12（应用会按能力再选）
  sink_options.geometry.slots = 3;
  sink_options.max_lead = 1;
  sink_options.on_frame = [&queue](std::uint32_t seq, int width, int height, int format) {
    common::JsonValue event = common::JsonValue::make_object();
    event.put("ev", common::JsonValue::make_string("frame"));
    event.put("seq", common::JsonValue::make_number(std::to_string(seq)));
    event.put("w", common::JsonValue::make_number(std::to_string(width)));
    event.put("h", common::JsonValue::make_number(std::to_string(height)));
    event.put("format", common::JsonValue::make_number(std::to_string(format)));
    queue.push(std::move(event));
  };
  PipelineVideoSink sink(sink_options, decoder.get());
  session::IdSource ids;

  // ── 事件桥 + I/O 执行器
  // 控制通道的实际监听端口要能被**后连上来的**应用查到：瞬时事件（listening）可能被错过，
  // 所以状态查询必须带上它（这正是 app-shell §3 里 "状态由服务侧的重连/查询补齐" 的做法）。
  std::atomic<int> listening_port{0};

  // ── 应用链路
  std::uint64_t ops_unknown = 0;
  std::uint64_t ops_input_forwarded = 0;
  std::uint64_t ops_input_dropped = 0;
  std::uint64_t ops_frame_shown = 0;
  // op 回调要在**当前**会话上动作（--relisten 下每轮会话都是新对象），所以用指针指向当前这一轮。
  session::ReceiverSession* current_session = nullptr;
  io::SocketRunner* current_runner = nullptr;

  AppLink::Options app_options;
  app_options.control_path = options.control_path;
  app_options.events_path = options.events_path;
  app_options.socket_mode = options.socket_mode;
  app_options.log = [](const std::string& text) {
    logf_out("applink: %s\n", text.c_str());
    std::fflush(stdout);
  };
  AppLink app(app_options, [&](const JsonValue& op) {
    const JsonValue* name = op.find("op");
    const std::string text = (name != nullptr && name->is_string()) ? name->text() : std::string();
    if (text == "stop") {
      if (current_runner != nullptr) current_runner->stop(); // 非阻塞：会话按协议收尾
      return;
    }
    if (text == "status") {
      JsonValue status = JsonValue::make_object();
      status.put("ev", JsonValue::make_string("status"));
      status.put("ended", JsonValue::make_bool(current_session == nullptr || current_session->is_ended()));
      // `--relisten` 下服务一直在监听：光有 ended 分不清"在等手机"和"手机已连上"，
      // 所以额外给 peer（是否有活着的对端）与 phase（waiting/connected/authenticated/projecting/ended）。
      status.put("peer", JsonValue::make_bool(current_session != nullptr && current_session->has_open_peer()));
      status.put("phase", JsonValue::make_string(current_session == nullptr ? "waiting" : current_session->phase()));
      status.put("listeningPort", number(static_cast<std::uint64_t>(listening_port.load())));
      status.put("ops", number(app.ops_received()));
      status.put("units", number(sink.units()));
      status.put("frames", number(static_cast<std::uint64_t>(current_session == nullptr ? 0 : current_session->video_frames())));
      status.put("gaps", number(sink.gaps()));
      /* 配对二维码载荷（应用用它画二维码）。给不出时**如实给原因字段**，让屏幕能说清为什么。 */
      status.put("pairingQr", JsonValue::make_string(pairing.available ? pairing.qr : std::string()));
      status.put("pairingQrReason",
                 JsonValue::make_string(pairing.available ? std::string() : pairing.reason));
    /* 连接码也随 status 下发：无线模式下它由车机生成，应用必须显示出来（手机照着输）。码不进日志。 */
    if (effective_pin.has_value()) status.put("pin", JsonValue::make_string(*effective_pin));
    /* 屏幕用：有线/无线/接管 三态 + 起网后端（两者都是字符串，语义一目了然） */
    status.put("wirelessMode", JsonValue::make_string(wireless_mode));
    if (!wireless_backend.empty()) {
      status.put("wirelessBackend", JsonValue::make_string(wireless_backend));
    }
    /* 起网受阻的原因（短 ASCII 码）：应用上屏用；详细中文原因在日志里。 */
    if (!wireless_error_code.empty()) {
      status.put("wirelessErrorCode", JsonValue::make_string(wireless_error_code));
    }
      app.send_event(status);
      return;
    }
    if (text == "logs") {
      /* 应用"查看日志"浮层的数据源：回**按时间顺序**的最近若干行（行首带 HH:MM:SS；只内存、不落盘）。
         应用给 max（钳到 1..200，缺省 100）；顺带回容量与被挤掉/被截断的计数，界面能说清"前面还有多少没显示"。 */
      std::uint64_t asked = 100;
      const JsonValue* max_value = op.find("max");
      if (max_value != nullptr && max_value->is_number()) {
        asked = clamp_count(max_value->text(), 100, 200);
      }
      const std::vector<std::string> lines = log_ring.tail(static_cast<std::size_t>(asked));
      JsonValue logs = JsonValue::make_object();
      logs.put("ev", JsonValue::make_string("logs"));
      JsonValue array = JsonValue::make_array();
      for (const std::string& line : lines) {
        array.items().push_back(JsonValue::make_string(line));
      }
      logs.put("lines", std::move(array));
      logs.put("count", number(static_cast<std::uint64_t>(lines.size())));
      logs.put("capacity", number(static_cast<std::uint64_t>(log_ring.capacity())));
      logs.put("evicted", number(log_ring.evicted()));
      logs.put("truncated", number(log_ring.truncated()));
      app.send_event(logs);
      return;
    }
    if (text == "frameShown") {
      // 应用报"这一帧已经显示" → 放行下一帧（限流窗口前移）。经执行器 submit 走协议线程，
      // 避免与 on_access_unit 并发碰同一个管线。
      ops_frame_shown += 1;
      if (current_runner != nullptr) current_runner->submit([&sink](std::int64_t) {
        sink.on_frame_shown();
        return session::SessionOutputs{};
      });
      return;
    }
    if (text == "input") {
      // 界面输入 → 会话层 → 回控。解析失败（含契约要求丢弃的 cancel）要**如实回一条原因**，
      // 而不是静默吞掉；转发走执行器的 submit()，因此调用发生在协议线程上，与层调用天然串行。
      std::string why;
      const std::optional<session::HiSightInput> parsed = input_from_op(op, &why);
      if (!parsed.has_value()) {
        ops_input_dropped += 1;
        app.send_event(log_event("输入未转发：" + why));
        return;
      }
      ops_input_forwarded += 1;
      const session::HiSightInput input = *parsed;
      if (current_runner != nullptr) {
        current_runner->submit([current_session, input](std::int64_t) {
          return current_session->send_input(input);
        });
      }
      return;
    }
    if (text == "start") {
      // 会话在 runner.start() 时就已经开始监听，这里无需动作
      return;
    }
    ops_unknown += 1;
  });

  app.start();
  logf_out("hicar7-recv: serving on %s / %s (control port %d)\n", options.control_path.c_str(),
              options.events_path.c_str(), options.control_port);
  if (!options.capture_path.empty()) {
    logf_out("hicar7-recv: capturing access units to %s (limit %zu bytes)\n",
                options.capture_path.c_str(), options.capture_limit_bytes);
  }
  if (options.relisten) {
    // 车机上的常态：一次会话结束后**不重启进程**，直接回到监听等下一台手机。
    // 好处：身份/信任库/计数器留在内存里（重启会丢掉会话状态），也不需要靠 systemd 重启来续命。
    logf_out("hicar7-recv: --relisten：会话结束后继续监听（SIGTERM/SIGINT 退出并写摘要）\n");
  }
  std::fflush(stdout);

  // ── 服务循环：默认只服务一次会话（联调/测试用）；--relisten 则由同一进程继续服务下一台手机
  std::uint64_t sessions = 0;
  // sessions：启动过的会话轮数（**含当前正等着手机的那一轮**）
  // sessions_completed：真正跑完的会话数。两者差 1 = "现在正在监听等下一台手机"——
  // 只报一个数会让"到底服务过几次"和"现在在干什么"混在一起（我自己就先被这个绊了一下）。
  std::uint64_t sessions_completed = 0;
  for (;;) {
    sessions += 1;
    if (sessions > 1) {
      logf_out("hicar7-recv: 上一会话已结束，继续监听等下一台手机（第 %llu 次）\n",
                  static_cast<unsigned long long>(sessions));
      std::fflush(stdout);
    }
    /* 无线（Wi-Fi）与有线跑**同一套** SocketRunner + 同一套泵；区别只在"谁当 SessionLogic"。
       无线侧起网/收网两条动作交给 WirelessPlatformDriver（其余动作由桥自己给执行器）。 */
    session::ProductionLayers* unused_layers = &layers;   // 无线不走有线那套层
    (void)unused_layers;
    if (options.wireless && !effective_bluetooth.has_value()) {
      /* 无线要真实蓝牙地址（二维码与车机 ID 都用它）。缺了/坏值就**退回有线**并说明——
         比直接退出 2 好：车机上至少还有个能跑的路径，日志也说得清为什么没走无线。 */
      logf_err("hicar7-recv: --wireless 缺可用的 --bluetooth（车机真实蓝牙地址）："
                   "二维码与车机 ID 都要它，本次退回有线路径\n");
    }
    /* 无线参数没配齐（SSID / 计划地址为空）⇒ **根本不进无线分支**，直接走有线 ✓。
       为什么必须这样：车上的单元默认就是 `--wireless` + 一堆空参数（这样"没配无线也能用"），
       而无线分支里"起网参数不可用"是**致命**的（return 2）⇒ 那样会让服务起来就退出、被
       Restart=always 无限重启 ✗（这个坑是靠"用单元那种调用方式跑一遍"测出来的）。 */
    const bool wifi_params_usable =
        !options.wifi_ssid.empty() && !options.wifi_local_ip.empty();
    if (options.wireless && effective_bluetooth.has_value() && !wifi_params_usable) {
      logf_err("hicar7-recv: --wireless 但没配齐 --wifi-ssid/--wifi-local-ip："
                   "本次退回有线路径（要无线请按 systemd/hicar7-recv.default.example 填好）\n");
    }
    /* 可观测性：一眼看出"这一轮以哪条路径服务"。此前没有这行，导致回放时分不清
       控制 socket 背后跑的到底是有线会话还是无线会话 ✗（我自己就被绊了一次）。 */
    if (wireless_gave_up) {
      logf_err("hicar7-recv: 无线已放弃（上轮起网失败）：本次以**有线**路径服务\n");
    } else if (options.wireless && effective_bluetooth.has_value() && wireless_radio_ok &&
               wifi_params_usable) {
      logf_err("hicar7-recv: 本次以**无线**路径服务\n");
    }
    if (options.wireless && effective_bluetooth.has_value() && wireless_radio_ok &&
        wifi_params_usable && !wireless_gave_up) {
      session::WirelessReceiverConfig wconfig(
          config.identity(), *effective_bluetooth, config.display(), config.trust_store(),
          config.random(), /*supports_usb=*/false, config.auth_envelope_version(),
          [&config] { return config.wall_clock(); }, /*utc_offset_minutes=*/0, effective_pin,
          options.touch_input, options.key_input, options.media_key_input,
          /*timeouts=*/session::WirelessTimeouts(), /*wifi_port=*/options.control_port);
      session::ProductionWirelessLayers wlayers(wconfig);
    // 麦克风（无线）：与有线**同一套语义** ✓ —— 只有采集真的打开了才设 profile 并注入 ✓，
    // 否则无线阶段不声明麦克风 ✓（绝不出"声明了却收不到" ✗，见 docs/audio.md §16）。
    if (mic_capture != nullptr) {
      wconfig.set_mic_profile_json(hicar7::dmsdp::audio::MicProfile::pcm_16k_mono().json());
      wlayers.set_mic_capture(mic_capture.get());
    }
      session::WirelessReceiverSession wsession(wconfig, sink, wlayers);

      /* 起网取值还没接上配置（本网段 IP/BSSID/真实信道要上车读）：plan 先留空，
         起网会因参数不合法而**如实失败**，不编一个假网络。 */
      net::PosixApLauncher ap_launcher("hostapd");
      net::HostapdManager ap_manager(ap_launcher, "/run/hicar7-recv");
      /* 起网取值：配置面来自 `--wifi-*`，系统面（BSSID/车机 IP）**现读**；
         任一读不到就明确拒绝，不编一个看起来合法的网络。 */
      session::WifiPlanInputs plan_inputs;
      plan_inputs.interface = options.wifi_interface;
      plan_inputs.ssid = options.wifi_ssid;
      plan_inputs.passphrase = options.wifi_passphrase;
      plan_inputs.frequency_mhz = options.wifi_frequency_mhz;
      plan_inputs.local_ip = options.wifi_local_ip;   // 车机 IP 由我们指定（AP 场景的正路）
      plan_inputs.takeover_allowed = options.wifi_take_radio;   // 显式接管无线电（用户选择）
      session::WifiNetworkPlan plan;
      std::string plan_reason;
      if (!session::build_wifi_network_plan(plan_inputs, &plan, &plan_reason)) {
        logf_err("hicar7-recv: --wireless 起网参数不可用：%s\n", plan_reason.c_str());
        return 2;
      }
      /* 保险：上次异常退出可能把热点留在 on ⇒ 先收掉（**只收我们自己开过的**：靠标记文件判断 ✓）。
         用户自己开的热共享绝不碰 ✗。 */
      net::SpawnCommandRunner tether_runner;
      if (tether_tool.has_value()) {
        std::string recovery_note;
        const bool recovered = net::recover_stale_tether(
            tether_runner, "/run/hicar7-recv/tether-owned", *tether_tool, &recovery_note);
        if (recovered || !recovery_note.empty()) {
          logf_err("hicar7-recv: 启动兜底（遗留热点）：%s\n", recovery_note.c_str());
        }
      }
      if (tether_tool.has_value()) plan.tether_tool = *tether_tool;   // connmanctl 或 busctl
      if (wireless_mode != "takeover") wireless_mode = "wireless";
      /* 起网后端：真车实测这台车**没有 hostapd**，而 connmand 常驻 ⇒ auto 会选 connman 共享热点
         （A 方案：借原生栈起网，用完 tether off 即恢复，不改它的任何配置）。 */
      bool use_connman_tether = false;
      if (options.wifi_ap_backend == "connman-tether") {
        use_connman_tether = true;
      } else if (options.wifi_ap_backend == "hostapd") {
        use_connman_tether = false;
      } else {
        use_connman_tether = !net::hostapd_available();
      }
      /* 屏幕要能看出走的哪条路（后端名与上面的决策一起定下来） */
      if (use_connman_tether) {
        wireless_backend = (tether_tool.has_value() &&
                            *tether_tool == net::TetherTool::Connmanctl)
                               ? "connmanctl"
                               : "busctl";
      } else {
        wireless_backend = "hostapd";
      }
      logf_err("hicar7-recv: 起网后端 %s\n",
                   use_connman_tether ? "connman 共享热点（tether）" : "hostapd");
      std::unique_ptr<session::WifiNetworkPlatform> ap_platform;
      if (use_connman_tether) {
        ap_platform.reset(new session::WifiNetworkPlatform(ap_manager, plan, tether_runner));
      } else {
        ap_platform.reset(new session::WifiNetworkPlatform(ap_manager, plan));
      }
      session::SessionWifiNetworkSink wsink(wsession);
      session::WirelessPlatformDriver wdriver(*ap_platform, wsink);

      session::WirelessRunnerBridge* bridge_ptr = nullptr;
      session::WirelessRunnerBridge bridge(
          wsession,
          [&wdriver, &bridge_ptr, &wireless_error_code, &wireless_gave_up,
           use_connman_tether](const session::WirelessOutput& output) {
            const auto* action = std::get_if<session::WirelessAction>(&output);
            if (action == nullptr) return;
            if (!std::holds_alternative<session::StartWifiNetwork>(*action) &&
                !std::holds_alternative<session::StopWifiNetwork>(*action)) {
              return;   // 其余动作由桥自己交给执行器
            }
            const session::WirelessPlatformDriver::Applied applied = wdriver.apply({*action}, 0);
            if (!applied.outputs.empty() && bridge_ptr != nullptr) {
              /* 起网成功后会话产出的输出（例如把连接参数发给手机）**回灌**进桥：
                 由桥按顺序交给执行器（`deliver` 是 `route` 的公开入口）。 */
              bridge_ptr->deliver(applied.outputs);
            }
            if (!wdriver.last_error().empty()) {
              wireless_error_code = net::wifi_start_error_code(wdriver.last_error());
              wireless_gave_up = true;   // 起网失败：别再空等，跳出无线分支去服务有线
              logf_err("hicar7-recv: 起网失败（%s）：%s\n", wireless_error_code.c_str(),
                           wdriver.last_error().c_str());
              logf_err("hicar7-recv: 无线起网失败 ⇒ 本次及以后只跑有线路径（重启服务可再试无线）\n");
            } else if (wdriver.network_up()) {
              wireless_error_code.clear();   // 这次起来了：清掉旧码，屏幕不用再挂提示
              if (!wdriver.last_warning().empty()) {
                logf_err("hicar7-recv: 起网提醒：%s\n", wdriver.last_warning().c_str());
              }
              /* 记下"这个热点是我们开的"：异常退出后靠它才敢自动收（收网时删掉） */
              if (use_connman_tether) {
                std::string marker_error;
                if (!net::write_tether_marker("/run/hicar7-recv/tether-owned", &marker_error)) {
                  logf_err("hicar7-recv: 写热点标记失败：%s\n", marker_error.c_str());
                }
              }
            }
          });
      bridge_ptr = &bridge;
      io::SocketRunner wrunner(bridge, [&queue](const session::SessionEvent& event) {
        queue.push(app_event_for(event));
      });
      bridge.attach(wrunner);
      current_runner = &wrunner;
      wrunner.start();
      while (stop == nullptr || *stop == 0) {
        if (wrunner.is_terminated()) break;
        if (shutdown_requested()) break;
        if (wireless_gave_up) break;   // 起网失败：不再空等，交给下面的有线路径
        app.poll(50);
        JsonValue event;
        while (queue.pop(event)) app.send_event(event);
      }
      wrunner.close();
      current_runner = nullptr;
      /* 关键判据：这一轮无线**从未就绪**（起网失败、或会话立刻结束）⇒ 放弃无线、下一轮走有线。
         没有这条，服务会在无线分支里 ~1 秒一轮地空转 ✗：屏幕上二维码/PIN 不停闪断、手机来不及配对 ✗✗
         （回放实测：8 秒内刷了 9 次"以无线路径服务" ✗）。真机上若手机配上了、会话正常结束，
         network_up() 会是 true ⇒ **不会**误判为放弃 ✓。 */
      if (!wdriver.network_up()) {
        wireless_gave_up = true;
        logf_err("hicar7-recv: 本轮无线从未就绪（起网失败或会话立刻结束）⇒ 放弃无线，"
                     "下一轮以**有线**路径服务\n");
      }
      /* 自动重连：热点常驻时**不在会话结束时收网** —— 手机离开再回来要还能看到这个网络 ✓。
         真正收网放在"服务确实要退出/不再监听"的那条路上（下面 if (!options.relisten)）✓。 */
      if (options.wifi_keep_hotspot && options.relisten) {
        logf_out("hicar7-recv: 无线会话结束，热点**保持**（自动重连：手机回来即可加入）\n");
      } else {
        ap_manager.stop();   // 会话结束就收网：不把热点留在车上
        if (ap_platform) ap_platform->stop();   // tether 走法：真正的"收网"在这里（tether off）
        if (use_connman_tether) (void)net::remove_tether_marker("/run/hicar7-recv/tether-owned");
        logf_out("hicar7-recv: 无线会话结束，热点已收\n");
      }
      /* **break 而不是 return**：这样会落到函数收尾的 `--summary-json` 写出（有线路径也这么做）。
         上一版这里写的是 `return 0`，导致无线模式永远写不出摘要。 */
      if (!options.relisten) {
        /* 不再监听 ⇒ 这时才是真正要收网的时候（热点常驻模式也在此收）✓ */
        if (options.wifi_keep_hotspot) {
          ap_manager.stop();
          if (ap_platform) ap_platform->stop();
          if (use_connman_tether) (void)net::remove_tether_marker("/run/hicar7-recv/tether-owned");
          logf_err("hicar7-recv: 退出前收网（不再监听）\n");
        }
        break;
      }
      continue;
    }

    session::ReceiverSession session(config, sink, layers, ids);
    current_session = &session;
    io::SocketRunner runner(session, [&queue, &listening_port](const session::SessionEvent& event) {
      if (event.kind == session::SessionEventKind::CONTROL_LISTENING) {
        listening_port.store(event.port);
      }
      queue.push(app_event_for(event));
    });
    current_runner = &runner;
    runner.start();
    while (stop == nullptr || *stop == 0) {
      if (runner.is_terminated()) break;
      if (shutdown_requested()) break;
      app.poll(50);
      JsonValue event;
      while (queue.pop(event)) app.send_event(event);
    }

    // 这一轮是"真的跑完了一次会话"（而不是被 SIGTERM 打断在等手机）吗？
    const bool session_finished =
        !shutdown_requested() && (stop == nullptr || *stop == 0) && runner.is_terminated();
    if (session_finished) sessions_completed += 1;
    runner.close();
    current_runner = nullptr;
    current_session = nullptr;
    // 收尾后可能还有最后几条事件（Ended 等）：排空再发一次
    JsonValue event;
    while (queue.pop(event)) app.send_event(event);
    app.poll(50);

    if (stop != nullptr && *stop != 0) break;
    if (shutdown_requested()) {
      logf_out("hicar7-recv: 收到退出信号，收尾\n");
      break;
    }
    if (!options.relisten) break;
  }

  logf_out("hicar7-recv: session ended\n"
              "  ops=%llu malformed=%llu unknown=%llu input_forwarded=%llu input_dropped=%llu frame_ops=%llu\n"
              "  events_sent=%llu dropped=%llu\n"
              "  units=%llu bytes=%llu keyframes=%llu gaps=%llu\n"
              "  frames_written=%llu frames_notified=%llu frames_shown=%llu decoder=%s\n"
              "  trust_writes=%llu\n",
              static_cast<unsigned long long>(app.ops_received()),
              static_cast<unsigned long long>(app.ops_malformed()),
              static_cast<unsigned long long>(ops_unknown),
              static_cast<unsigned long long>(ops_input_forwarded),
              static_cast<unsigned long long>(ops_input_dropped),
              static_cast<unsigned long long>(ops_frame_shown),
              static_cast<unsigned long long>(app.events_sent()),
              static_cast<unsigned long long>(app.events_dropped()),
              static_cast<unsigned long long>(sink.units()),
              static_cast<unsigned long long>(sink.bytes()),
              static_cast<unsigned long long>(sink.keyframes()),
              static_cast<unsigned long long>(sink.gaps()),
              static_cast<unsigned long long>(sink.frames_written()),
              static_cast<unsigned long long>(sink.frames_notified()),
              static_cast<unsigned long long>(sink.frames_shown()),
              sink.can_write_frames() ? "active" : (sink.has_decoder() ? "no-frame-path" : "absent"),
              static_cast<unsigned long long>(trust->writes()));
  if (!sink.capture().file().is_open() && !options.capture_path.empty()) {
    logf_out("  (capture file was not opened)\n");
  } else if (!options.capture_path.empty()) {
    logf_out("  captured %zu bytes (dropped writes=%llu)\n", sink.capture().file().written_bytes(),
                static_cast<unsigned long long>(sink.capture().file().dropped_writes()));
  }
  std::fflush(stdout);

  if (!options.summary_json_path.empty()) {
    JsonValue summary = JsonValue::make_object();
    summary.put("schema", JsonValue::make_number("1"));
    summary.put("sessions", number(sessions));
    summary.put("sessions_completed", number(sessions_completed));
    summary.put("ops", number(app.ops_received()));
    summary.put("malformed", number(app.ops_malformed()));
    summary.put("unknown", number(ops_unknown));
    summary.put("input_forwarded", number(ops_input_forwarded));
    summary.put("input_dropped", number(ops_input_dropped));
    summary.put("frame_ops", number(ops_frame_shown));
    summary.put("events_sent", number(app.events_sent()));
    summary.put("events_dropped", number(app.events_dropped()));
    summary.put("units", number(sink.units()));
    summary.put("bytes", number(sink.bytes()));
    summary.put("keyframes", number(sink.keyframes()));
    summary.put("gaps", number(sink.gaps()));
    summary.put("frames_written", number(sink.frames_written()));
    summary.put("frames_notified", number(sink.frames_notified()));
    summary.put("frames_shown", number(sink.frames_shown()));
    summary.put("decoder", JsonValue::make_string(sink.can_write_frames()
                                                     ? "active"
                                                     : (sink.has_decoder() ? "no-frame-path" : "absent")));
    /* 音频：区分"没要求播声音"与"配了但一包没解出来"——后者是实机排查最需要的信号 */
    if (audio_sink == nullptr) {
      summary.put("audio", JsonValue::make_string(options.audio ? "unavailable" : "not-configured"));
    } else {
      summary.put("audio", JsonValue::make_string("active"));
      summary.put("audio_packets", number(audio_sink->packets()));
      summary.put("audio_frames_written", number(audio_sink->frames_written()));
      summary.put("audio_bytes_written", number(audio_sink->bytes_written()));
      summary.put("audio_unsupported", number(audio_sink->unsupported()));
      summary.put("audio_write_errors", number(audio_sink->write_errors()));
      summary.put("audio_recoveries", number(audio_sink->recoveries()));
      /* 车机 SmartX sink 相关（默认全关 ⇒ 0/0 ✓）：上车排查"写进去了但没声音"时看这几项 */
      summary.put("audio_device_channels", number(audio_sink->channels()));
      summary.put("audio_source_channels", number(audio_sink->source_channels()));
      summary.put("audio_upmixed_packets", number(audio_sink->upmixed_packets()));
      summary.put("audio_prefill_bytes", number(audio_sink->prefill_bytes()));
    }
    /* 麦克风：与音频同风格 —— 区分"没开 --mic"、"开了但打不开"、"开了且在推流" ✓。
       上车若"手机听不到车厢声音"，这几个字段能一眼区分是**没采集**还是**没推上去** ✓。 */
    const hicar7::dmsdp::audio::MicSessionState* mic = layers.mic_state();
    if (mic_capture == nullptr) {
      summary.put("mic", JsonValue::make_string(options.mic ? "unavailable" : "not-configured"));
    } else {
      const bool streaming =
          mic != nullptr &&
          mic->state() == hicar7::dmsdp::audio::MicSessionState::State::kStreaming;
      summary.put("mic", JsonValue::make_string(streaming ? "streaming" : "opened"));
      summary.put("mic_frames_read", number(mic_capture->frames_read()));
      summary.put("mic_bytes_read", number(mic_capture->bytes_read()));
      summary.put("mic_read_errors", number(mic_capture->read_errors()));
      summary.put("mic_recoveries", number(mic_capture->recoveries()));
      if (mic != nullptr) {
        summary.put("mic_packets", number(mic->packets()));
        summary.put("mic_bytes", number(mic->bytes()));
      }
    }
    summary.put("trust_writes", number(trust->writes()));
    write_summary_json(options.summary_json_path, summary);
    logf_out("hicar7-recv: summary written to %s\n", options.summary_json_path.c_str());
  }

  app.close();
  return 0;
}

} // namespace hicar7::service
