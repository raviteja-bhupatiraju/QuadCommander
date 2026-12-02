// Quick filter: substring, wildcard ("*.cpp;*.h") or regex. Never throws.
#pragma once
#include <memory>
#include <regex>
#include <string>
#include <string_view>
#include <vector>

namespace qc {

enum class FilterMode { Substring, Wildcard, Regex };

class Filter {
public:
    Filter() = default;  // empty filter matches everything
    Filter(FilterMode mode, std::string_view text);

    bool active() const noexcept { return !text_.empty() && error_.empty(); }
    // Non-empty when a regex failed to compile; the filter then matches everything.
    const std::string& error() const noexcept { return error_; }
    const std::string& text() const noexcept { return text_; }
    FilterMode mode() const noexcept { return mode_; }

    bool matches(std::string_view name) const;

private:
    FilterMode mode_ = FilterMode::Substring;
    std::string text_;
    std::string error_;
    std::string needleLower_;
    std::vector<std::string> globs_;  // lower-cased
    std::shared_ptr<std::regex> regex_;
};

// Case-insensitive (ASCII) glob with '*' and '?'. Both arguments must be pre-lowered.
bool glob_match(std::string_view pattern, std::string_view text);

}  // namespace qc
