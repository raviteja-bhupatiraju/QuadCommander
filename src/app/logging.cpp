#include "logging.hpp"
#include "wx_all.hpp"

#include <atomic>
#include <chrono>
#include <ctime>
#include <fstream>
#include <mutex>

namespace qc::app {
namespace fs = std::filesystem;

namespace {
std::atomic<int> g_verbosity{static_cast<int>(Verbosity::Info)};

class RotatingLog {
public:
    explicit RotatingLog(fs::path file) : file_(std::move(file)) {
        std::error_code ec;
        fs::create_directories(file_.parent_path(), ec);
        open();
    }
    void write(LogLevel level, std::string_view msg) {
        std::lock_guard lock(mu_);
        if (!out_) {
            return;
        }
        const std::time_t t = std::time(nullptr);
        std::tm tm{};
#ifdef _WIN32
        localtime_s(&tm, &t);
#else
        localtime_r(&t, &tm);
#endif
        char stamp[32];
        std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S", &tm);
        static const char* names[] = {"ERROR", "WARN ", "INFO ", "DEBUG"};
        out_ << stamp << ' ' << names[static_cast<int>(level)] << ' ' << msg << '\n';
        out_.flush();
        if (static_cast<std::size_t>(out_.tellp()) > kMaxBytes) {
            rotate();
        }
    }

private:
    static constexpr std::size_t kMaxBytes = 1U << 20;  // 1 MiB per file, 3 files kept
    void open() { out_.open(file_, std::ios::app); }
    void rotate() {
        out_.close();
        std::error_code ec;
        for (int i = 2; i >= 1; --i) {
            const auto from = fs::path(file_.string() + "." + std::to_string(i - 1));
            const auto to = fs::path(file_.string() + "." + std::to_string(i));
            fs::rename(i == 1 ? file_ : from, to, ec);
        }
        open();
    }
    fs::path file_;
    std::ofstream out_;
    std::mutex mu_;
};
}  // namespace

void install_file_logging(const fs::path& logFile, Verbosity v) {
    g_verbosity = static_cast<int>(v);
    auto log = std::make_shared<RotatingLog>(logFile);
    set_log_sink([log](LogLevel level, std::string_view msg) {
        if (static_cast<int>(level) <= g_verbosity.load()) {
            log->write(level, msg);
        }
    });
}

void set_verbosity(Verbosity v) { g_verbosity = static_cast<int>(v); }

Verbosity parse_verbosity(const std::string& s) {
    if (s == "errors") { return Verbosity::Errors; }
    if (s == "warnings") { return Verbosity::Warnings; }
    if (s == "debug") { return Verbosity::Debug; }
    return Verbosity::Info;
}

}  // namespace qc::app
