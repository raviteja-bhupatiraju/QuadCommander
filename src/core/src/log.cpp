#include "qc/log.hpp"

#include <mutex>

namespace qc {
namespace {
std::mutex g_mu;
LogSink g_sink;
}  // namespace

void set_log_sink(LogSink sink) {
    std::lock_guard lock(g_mu);
    g_sink = std::move(sink);
}

void log(LogLevel level, std::string_view message) {
    std::lock_guard lock(g_mu);
    if (g_sink) {
        g_sink(level, message);
    }
}
}  // namespace qc
