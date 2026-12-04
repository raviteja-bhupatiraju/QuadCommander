#include "qc/log.hpp"

#include <mutex>

namespace qc {
namespace {
std::mutex g_mu;
LogSink g_sink;
thread_local bool t_inSink = false;  // a sink that logs would otherwise wait on the lock it holds

struct SinkScope {
    SinkScope() { t_inSink = true; }
    ~SinkScope() { t_inSink = false; }
};
}  // namespace

void set_log_sink(LogSink sink) {
    std::lock_guard lock(g_mu);
    g_sink = std::move(sink);
}

void log(LogLevel level, std::string_view message) {
    if (t_inSink) {
        return;  // dropped: the sink's own diagnostics must not recurse
    }
    std::lock_guard lock(g_mu);
    if (g_sink) {
        const SinkScope scope;
        g_sink(level, message);
    }
}
}  // namespace qc
