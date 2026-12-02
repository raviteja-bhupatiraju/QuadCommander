// Poll-based volume change detection. No timers or threads: the UI schedules poll().
#pragma once
#include <functional>
#include <vector>

#include "qc/platform/platform.hpp"

namespace qc {

struct VolumeChange {
    std::vector<Volume> added;
    std::vector<Volume> removed;
    bool empty() const noexcept { return added.empty() && removed.empty(); }
};

// Identity of a volume across polls (free/total space is deliberately excluded: it changes constantly).
bool same_volume(const Volume& a, const Volume& b);
VolumeChange diff_volumes(const std::vector<Volume>& before, const std::vector<Volume>& after);

class VolumeMonitor {
public:
    using Provider = std::function<std::vector<Volume>()>;
    using Callback = std::function<void(const VolumeChange&, const std::vector<Volume>& current)>;

    VolumeMonitor(Provider provider, Callback on_change)
        : provider_(std::move(provider)), on_change_(std::move(on_change)) {}

    // Runs the provider and fires the callback on a change; the first poll reports every volume as added.
    // The provider may block on dead network mounts, so call this from a worker thread and marshal the
    // callback to the UI thread. Returns true when something changed.
    bool poll();
    const std::vector<Volume>& current() const noexcept { return current_; }

private:
    Provider provider_;
    Callback on_change_;
    std::vector<Volume> current_;
    bool primed_ = false;
};

}  // namespace qc
