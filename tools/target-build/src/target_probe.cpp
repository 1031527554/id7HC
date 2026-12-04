// target_probe.cpp — 目标构建路径的"真实代码"探针
//
// 目的：不要用空 main 证明工具链可用。这里刻意用到计划在 HiCar 车机端服务里真的会用到的
// 标准库能力：<thread>/<mutex>/<atomic>（协议线程与 I/O 线程）、<filesystem>（/var/opt 下的
// 目录与帧文件）、<fstream>（日志与信任库落盘）、<chrono>（单调时钟注入）、<vector>/<string>。
//
// 它做一件可验证的事：用 4 个线程通过互斥量累加一个计数器、通过原子量累加另一个，
// 其中一个线程把结果写成文本文件，主线程读回并校验一致性；不一致就返回非 0。
// 这样"能编译"之外，还能在目标 glibc 环境里"能运行且结果正确"。
//
// 构建：见 build-zig.sh / build-docker.sh（目标 x86_64-linux，glibc ≤2.27）

#include <atomic>
#include <chrono>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

// GCC 7（Ubuntu 18.04 的 g++ 7.5）没有 <filesystem>，只有 <experimental/filesystem>。
// 这一段让同一份源码在 GCC 7 / GCC 8+ / clang（含 zig 的 libc++）下都能编。
#if defined(__has_include)
#  if __has_include(<filesystem>)
#    include <filesystem>
namespace fs = std::filesystem;
#    define HICAR7_STD_FILESYSTEM 1
#  elif __has_include(<experimental/filesystem>)
#    include <experimental/filesystem>
namespace fs = std::experimental::filesystem;
#    define HICAR7_STD_FILESYSTEM 0
#  else
#    error "neither <filesystem> nor <experimental/filesystem> is available"
#  endif
#else
#  include <filesystem>
namespace fs = std::filesystem;
#  define HICAR7_STD_FILESYSTEM 1
#endif

namespace {

constexpr int kThreads = 4;
constexpr int kIterations = 50000;

std::mutex g_mutex;
long g_mutex_count = 0;
std::atomic<long> g_atomic_count{0};

void worker(int id, const fs::path& report) {
    for (int i = 0; i < kIterations; ++i) {
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            ++g_mutex_count;
        }
        g_atomic_count.fetch_add(1, std::memory_order_relaxed);
    }
    std::ofstream out(report, std::ios::app);
    out << "thread " << id << " done\n";
}

std::string compiler_id() {
#if defined(__clang__)
    std::ostringstream os;
    os << "clang " << __clang_major__ << "." << __clang_minor__ << "." << __clang_patchlevel__;
    return os.str();
#elif defined(__GNUC__)
    std::ostringstream os;
    os << "gcc " << __GNUC__ << "." << __GNUC_MINOR__ << "." << __GNUC_PATCHLEVEL__;
    return os.str();
#else
    return "unknown";
#endif
}

}  // namespace

int main(int argc, char** argv) {
    const fs::path base = (argc > 1) ? fs::path(argv[1])
                                     : fs::temp_directory_path() / "hicar7-target-probe";
    std::error_code ec;
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);
    if (ec) {
        std::cerr << "create_directories failed: " << ec.message() << "\n";
        return 2;
    }
    const fs::path report = base / "threads.txt";

    const auto t0 = std::chrono::steady_clock::now();
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (int i = 0; i < kThreads; ++i) threads.emplace_back(worker, i, std::cref(report));
    for (auto& t : threads) t.join();
    const auto elapsed_ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();

    int lines = 0;
    {
        std::ifstream in(report);
        std::string line;
        while (std::getline(in, line)) ++lines;
    }

    const long expected = static_cast<long>(kThreads) * kIterations;
    const bool ok = (g_mutex_count == expected) && (g_atomic_count.load() == expected) && (lines == kThreads);
    std::cout << "{\"compiler\":\"" << compiler_id() << "\""
              << ",\"cpp\":" << __cplusplus
              << ",\"std_filesystem\":" << HICAR7_STD_FILESYSTEM
              << ",\"hardware_threads\":" << std::thread::hardware_concurrency()
              << ",\"mutex_count\":" << g_mutex_count
              << ",\"atomic_count\":" << g_atomic_count.load()
              << ",\"report_lines\":" << lines
              << ",\"elapsed_ms\":" << elapsed_ms
              << ",\"dir\":\"" << base.string() << "\""
              << ",\"ok\":" << (ok ? "true" : "false") << "}\n";
    return ok ? 0 : 1;
}
