#include "qc/filter.hpp"

#include <algorithm>

namespace qc {
namespace {
char fold(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(), fold);
    return out;
}

std::vector<std::string> split_globs(std::string_view text) {
    std::vector<std::string> out;
    std::size_t start = 0;
    while (start <= text.size()) {
        auto end = text.find_first_of(";|", start);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        auto part = text.substr(start, end - start);
        while (!part.empty() && part.front() == ' ') {
            part.remove_prefix(1);
        }
        while (!part.empty() && part.back() == ' ') {
            part.remove_suffix(1);
        }
        if (!part.empty()) {
            out.push_back(part == "*.*" ? "*" : lower(part));  // DOS habit: "*.*" means everything
        }
        start = end + 1;
    }
    return out;
}

// `pat` is already lower-case when `foldText` is set, so names are matched without a lowered copy.
bool glob(std::string_view pat, std::string_view text, bool foldText) {
    std::size_t p = 0, t = 0, star = std::string_view::npos, mark = 0;
    while (t < text.size()) {
        if (p < pat.size() && (pat[p] == '?' || pat[p] == (foldText ? fold(text[t]) : text[t]))) {
            ++p;
            ++t;
        } else if (p < pat.size() && pat[p] == '*') {
            star = p++;
            mark = t;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            t = ++mark;
        } else {
            return false;
        }
    }
    while (p < pat.size() && pat[p] == '*') {
        ++p;
    }
    return p == pat.size();
}
}  // namespace

bool glob_match(std::string_view pat, std::string_view text) { return glob(pat, text, false); }

Filter::Filter(FilterMode mode, std::string_view text) : mode_(mode), text_(text) {
    if (text_.empty()) {
        return;
    }
    switch (mode_) {
    case FilterMode::Substring:
        needleLower_ = lower(text_);
        break;
    case FilterMode::Wildcard:
        globs_ = split_globs(text_);
        break;
    case FilterMode::Regex:
        try {
            regex_ = std::make_shared<std::regex>(
                text_, std::regex::ECMAScript | std::regex::icase | std::regex::optimize);
        } catch (const std::regex_error& e) {
            error_ = e.what();  // invalid pattern: report inline, match everything
        }
        break;
    }
}

bool Filter::matches(std::string_view name) const {
    if (!active()) {
        return true;
    }
    switch (mode_) {
    case FilterMode::Substring: {
        const auto it = std::search(name.begin(), name.end(), needleLower_.begin(),
                                    needleLower_.end(), [](char a, char b) { return fold(a) == b; });
        return it != name.end();
    }
    case FilterMode::Wildcard: {
        if (globs_.empty()) {
            return true;
        }
        return std::ranges::any_of(globs_, [&](const auto& g) { return glob(g, name, true); });
    }
    case FilterMode::Regex:
        try {
            return std::regex_search(name.begin(), name.end(), *regex_);
        } catch (const std::regex_error&) {
            return true;  // pathological backtracking etc.: never throw into the UI
        }
    }
    return true;
}

}  // namespace qc
