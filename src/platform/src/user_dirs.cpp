#include "qc/platform/user_dirs.hpp"

#include "qc/path_util.hpp"

#include <cctype>

namespace qc {
namespace fs = std::filesystem;
namespace {

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

// Value is a double-quoted shell string; only \" \\ \$ escapes and a leading $HOME are meaningful.
std::string unquote(std::string_view v, const std::string& home) {
    v = trim(v);
    if (v.size() < 2 || v.front() != '"' || v.back() != '"') return {};
    v = v.substr(1, v.size() - 2);
    std::string out;
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (v[i] == '\\' && i + 1 < v.size()) {
            out.push_back(v[++i]);
        } else if (v.substr(i).starts_with("$HOME")) {
            out += home;
            i += 4;
        } else {
            out.push_back(v[i]);
        }
    }
    return out;
}

}  // namespace

std::unordered_map<std::string, fs::path> parse_user_dirs(std::string_view text, const fs::path& home) {
    std::unordered_map<std::string, fs::path> dirs;
    const std::string home_s = to_utf8(home);
    while (!text.empty()) {
        const auto nl = text.find('\n');
        const auto line = trim(text.substr(0, nl));
        text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
        constexpr std::string_view prefix = "XDG_", suffix = "_DIR";
        const auto eq = line.find('=');
        if (!line.starts_with(prefix) || eq == std::string_view::npos) continue;
        const auto key = trim(line.substr(0, eq));
        if (!key.ends_with(suffix) || key.size() <= prefix.size() + suffix.size()) continue;
        const auto value = unquote(line.substr(eq + 1), home_s);
        if (value.empty() || value.front() != '/') continue;
        dirs[std::string(key.substr(prefix.size(), key.size() - prefix.size() - suffix.size()))] = from_utf8(value);
    }
    return dirs;
}

}  // namespace qc
