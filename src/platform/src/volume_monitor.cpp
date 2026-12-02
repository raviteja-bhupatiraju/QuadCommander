#include "qc/platform/volume_monitor.hpp"

#include <algorithm>
#include <utility>

namespace qc {

bool same_volume(const Volume& a, const Volume& b) {
    return a.mount == b.mount && a.device == b.device && a.fs_type == b.fs_type && a.label == b.label;
}

VolumeChange diff_volumes(const std::vector<Volume>& before, const std::vector<Volume>& after) {
    const auto missing_from = [](const std::vector<Volume>& haystack, const std::vector<Volume>& wanted) {
        std::vector<Volume> out;
        std::ranges::copy_if(wanted, std::back_inserter(out), [&](const Volume& v) {
            return std::ranges::none_of(haystack, [&](const Volume& h) { return same_volume(h, v); });
        });
        return out;
    };
    return {missing_from(before, after), missing_from(after, before)};
}

bool VolumeMonitor::poll() {
    auto next = provider_();
    auto change = diff_volumes(current_, next);
    current_ = std::move(next);
    const bool first = !std::exchange(primed_, true);
    if (change.empty() && !first) return false;
    if (on_change_) on_change_(change, current_);
    return !change.empty();
}

}  // namespace qc
