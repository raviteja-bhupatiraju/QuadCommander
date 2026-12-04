// Back/forward history for one pane (or tab).
#pragma once
#include <cstddef>
#include <filesystem>
#include <vector>

namespace qc {

class History {
public:
    // Records a navigation; drops the forward list. Consecutive duplicates are ignored.
    void visit(const std::filesystem::path& p);
    bool can_back() const noexcept { return pos_ > 0; }
    bool can_forward() const noexcept { return pos_ + 1 < items_.size(); }
    const std::filesystem::path& back();     // precondition: can_back()
    const std::filesystem::path& forward();  // precondition: can_forward()
    // Jump, keeps the list. An index past the end (the list was trimmed while a menu was open) stays put.
    const std::filesystem::path& go(std::size_t index) { if (index < items_.size()) { pos_ = index; } return items_[pos_]; }
    const std::filesystem::path& current() const { return items_[pos_]; }
    bool empty() const noexcept { return items_.empty(); }
    const std::vector<std::filesystem::path>& items() const noexcept { return items_; }
    std::size_t position() const noexcept { return pos_; }
    void set_limit(std::size_t n) { limit_ = n; }

private:
    std::vector<std::filesystem::path> items_;
    std::size_t pos_ = 0;
    std::size_t limit_ = 200;
};

}  // namespace qc
