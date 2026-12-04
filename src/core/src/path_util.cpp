#include "qc/path_util.hpp"

#include <cctype>

#include "qc/natural.hpp"

namespace qc {
namespace fs = std::filesystem;

std::string to_utf8(const fs::path& p) {
#ifdef _WIN32
    // UTF-16 never leaves this function: core is UTF-8 everywhere else.
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
#else
    return p.string();  // POSIX paths are bytes; treat them as UTF-8 (non-UTF-8 passes through)
#endif
}

fs::path from_utf8(std::string_view s) {
#ifdef _WIN32
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
#else
    return fs::path(std::string(s));
#endif
}

namespace {
bool is_name_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

// Parses a variable reference at text[i]; returns its end index and name, or npos.
std::size_t parse_var(std::string_view t, std::size_t i, std::string& name) {
    if (t[i] == '$') {
        if (i + 1 < t.size() && t[i + 1] == '{') {
            const auto close = t.find('}', i + 2);
            if (close == std::string_view::npos) {
                return std::string_view::npos;
            }
            name = std::string(t.substr(i + 2, close - i - 2));
            return close + 1;
        }
        std::size_t j = i + 1;
        while (j < t.size() && is_name_char(t[j])) {
            ++j;
        }
        if (j == i + 1) {
            return std::string_view::npos;
        }
        name = std::string(t.substr(i + 1, j - i - 1));
        return j;
    }
    // %VAR%
    const auto close = t.find('%', i + 1);
    if (close == std::string_view::npos || close == i + 1) {
        return std::string_view::npos;
    }
    name = std::string(t.substr(i + 1, close - i - 1));
    for (char c : name) {
        if (!is_name_char(c)) {
            return std::string_view::npos;
        }
    }
    return close + 1;
}
}  // namespace

std::string expand_user_path(std::string_view text, const std::string& home, const EnvLookup& env) {
    std::string out;
    std::size_t i = 0;
    if (!text.empty() && text[0] == '~' &&
        (text.size() == 1 || text[1] == '/' || text[1] == '\\')) {
        out = home;
        i = 1;
    }
    while (i < text.size()) {
        if (text[i] == '$' || text[i] == '%') {
            std::string name;
            const auto end = parse_var(text, i, name);
            if (end != std::string_view::npos) {
                if (auto v = env(name)) {
                    out += *v;
                    i = end;
                    continue;
                }
            }
        }
        out += text[i++];
    }
    return out;
}

bool is_same_or_descendant(const fs::path& parent, const fs::path& child, bool caseSensitive) {
    const auto p = parent.lexically_normal();
    const auto c = child.lexically_normal();
    auto ci = c.begin();
    for (const auto& part : p) {
        if (part.empty()) {
            continue;  // trailing separator yields an empty last component
        }
        if (ci == c.end() || (part != *ci && (caseSensitive || !equal_folded(to_utf8(part), to_utf8(*ci))))) {
            return false;
        }
        ++ci;
    }
    return true;
}

std::vector<Crumb> breadcrumbs(const fs::path& p) {
    std::vector<Crumb> out;
    const auto norm = p.lexically_normal();
    fs::path acc = norm.root_path();  // the root has its own button; "C:" alone would mean the drive's current folder
    for (const auto& part : norm.relative_path()) {
        if (part.empty()) {
            continue;
        }
        acc /= part;
        out.push_back({to_utf8(part), acc});
    }
    return out;
}

}  // namespace qc
