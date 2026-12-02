#include "qc/history.hpp"

namespace qc {

void History::visit(const std::filesystem::path& p) {
    if (!items_.empty() && items_[pos_] == p) {
        return;
    }
    if (!items_.empty()) {
        items_.resize(pos_ + 1);
    }
    items_.push_back(p);
    if (items_.size() > limit_) {
        items_.erase(items_.begin(), items_.begin() + static_cast<std::ptrdiff_t>(items_.size() - limit_));
    }
    pos_ = items_.size() - 1;
}

const std::filesystem::path& History::back() { return items_[--pos_]; }
const std::filesystem::path& History::forward() { return items_[++pos_]; }

}  // namespace qc
