// Optional timing counters for the UI (QC_PERF=1 in the environment): how often and how long the
// hot paths run (painting, selection sync, layout). Reported to the log when the app exits.
#pragma once
#include <chrono>
#include <cstdlib>
#include <map>
#include <string>

#include "qc/log.hpp"

namespace qc::ui::perf {

struct Stat {
    long count = 0;
    double totalMs = 0, maxMs = 0;
};

inline bool enabled() {
    static const bool on = std::getenv("QC_PERF") != nullptr;
    return on;
}
inline std::map<std::string, Stat>& stats() {
    static std::map<std::string, Stat> s;
    return s;
}

class Scope {
public:
    explicit Scope(const char* name) : name_(enabled() ? name : nullptr) {
        if (name_) { start_ = std::chrono::steady_clock::now(); }
    }
    ~Scope() {
        if (!name_) { return; }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start_).count();
        auto& s = stats()[name_];
        ++s.count;
        s.totalMs += ms;
        s.maxMs = ms > s.maxMs ? ms : s.maxMs;
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    const char* name_;
    std::chrono::steady_clock::time_point start_;
};

inline void report() {
    for (const auto& [name, s] : stats()) {
        qc::log(LogLevel::Info, "perf " + name + ": n=" + std::to_string(s.count) + " total=" + std::to_string(static_cast<long>(s.totalMs)) +
                                    "ms avg=" + std::to_string(s.totalMs / static_cast<double>(s.count)).substr(0, 5) + "ms max=" + std::to_string(s.maxMs).substr(0, 6) + "ms");
    }
    stats().clear();
}

}  // namespace qc::ui::perf
