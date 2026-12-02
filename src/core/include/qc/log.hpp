// Logging interface. qc_core only emits; the app installs a sink (rotating file, stderr, ...).
#pragma once
#include <functional>
#include <string_view>

namespace qc {

enum class LogLevel { Error, Warn, Info, Debug };
using LogSink = std::function<void(LogLevel, std::string_view)>;

// Thread-safe. Passing an empty function disables logging.
void set_log_sink(LogSink sink);
void log(LogLevel level, std::string_view message);

}  // namespace qc
