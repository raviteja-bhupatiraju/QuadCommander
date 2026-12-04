#include "qc/platform/command_template.hpp"

#include <algorithm>
#include <cctype>

namespace qc {
namespace {

std::optional<std::vector<std::string>> split_words(std::string_view s) {
    std::vector<std::string> words;
    std::string cur;
    bool in_word = false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '\'' || c == '"') {
            const auto close = [&] {
                for (std::size_t j = i + 1; j < s.size(); ++j) {
                    if (c == '"' && s[j] == '\\' && j + 1 < s.size() && s[j + 1] == '"') { ++j; continue; }  // \" only: other backslashes are path separators
                    if (s[j] == c) return j;
                }
                return std::string_view::npos;
            }();
            if (close == std::string_view::npos) return std::nullopt;
            for (std::size_t j = i + 1; j < close; ++j) {
                if (c == '"' && s[j] == '\\' && j + 1 < close && s[j + 1] == '"') ++j;
                cur.push_back(s[j]);
            }
            in_word = true;
            i = close;
        } else if (std::isspace(static_cast<unsigned char>(c))) {
            if (in_word) words.push_back(std::exchange(cur, {}));
            in_word = false;
        } else {
            cur.push_back(c);
            in_word = true;
        }
    }
    if (in_word) words.push_back(std::move(cur));
    return words;
}

// Single pass, so a substituted value that itself contains "{name}" is left alone.
std::string substitute(const std::string& token, const std::vector<Substitution>& subs) {
    std::string out;
    for (std::size_t i = 0; i < token.size(); ++i) {
        const auto close = token[i] == '{' ? token.find('}', i) : std::string::npos;
        const auto name = close == std::string::npos ? std::string_view{} : std::string_view(token).substr(i + 1, close - i - 1);
        const auto hit = std::ranges::find_if(subs, [&](const Substitution& s) { return s.first == name; });
        if (close != std::string::npos && hit != subs.end()) {
            out += hit->second;
            i = close;
        } else {
            out.push_back(token[i]);
        }
    }
    return out;
}

}  // namespace

std::optional<std::vector<std::string>> expand_command_template(std::string_view tmpl,
                                                                const std::vector<Substitution>& subs) {
    auto words = split_words(tmpl);
    if (!words || words->empty()) return std::nullopt;
    for (auto& w : *words) w = substitute(w, subs);
    return words;
}

}  // namespace qc
