#include "qc/platform/clipboard_formats.hpp"

#include "qc/path_util.hpp"
#include "qc/platform/path_rules.hpp"

#include <algorithm>
#include <cctype>

namespace qc {
namespace fs = std::filesystem;
namespace {

bool is_unreserved(unsigned char c) { return std::isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~'; }

std::string percent_encode(std::string_view s) {
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        if (is_unreserved(c) || c == '/') {
            out.push_back(ch);
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 15]);
        }
    }
    return out;
}

int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::optional<std::string> percent_decode(std::string_view s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '%') {
            out.push_back(s[i]);
            continue;
        }
        if (i + 2 >= s.size()) return std::nullopt;
        const int hi = hex_value(s[i + 1]), lo = hex_value(s[i + 2]);
        if (hi < 0 || lo < 0) return std::nullopt;
        out.push_back(static_cast<char>(hi * 16 + lo));
        i += 2;
    }
    return out;
}

bool is_drive_path(std::string_view s) {
    return s.size() >= 2 && std::isalpha(static_cast<unsigned char>(s[0])) && s[1] == ':';
}

std::string to_slashes(std::string s) {
    std::ranges::replace(s, '\\', '/');
    return s;
}

std::string trim_line(std::string_view line) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.remove_suffix(1);
    return std::string(line);
}

template <class F>
void for_each_line(std::string_view text, F&& f) {
    while (!text.empty()) {
        const auto nl = text.find('\n');
        f(trim_line(text.substr(0, nl)));
        text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
    }
}

}  // namespace

std::string path_to_file_uri(const fs::path& p) {
    const std::string s = to_utf8(p);
    if (s.starts_with(R"(\\)") || s.starts_with("//")) {  // UNC: the server becomes the URI authority
        return "file:" + percent_encode(to_slashes(s));
    }
    if (is_drive_path(s)) return "file:///" + s.substr(0, 2) + percent_encode(to_slashes(s.substr(2)));  // keep "C:"
    return "file://" + percent_encode(s);
}

std::optional<fs::path> file_uri_to_path(std::string_view uri) {
    constexpr std::string_view scheme = "file://";
    if (uri.size() < scheme.size() ||
        !std::equal(scheme.begin(), scheme.end(), uri.begin(), [](char a, char b) {
            return a == std::tolower(static_cast<unsigned char>(b));
        }))
        return std::nullopt;
    uri.remove_prefix(scheme.size());
    const auto slash = uri.find('/');
    const auto authority = uri.substr(0, slash);
    auto path = percent_decode(slash == std::string_view::npos ? std::string_view{} : uri.substr(slash));
    if (!path || path->empty()) return std::nullopt;
    if (!authority.empty() && authority != "localhost") {
        if (host_os() != OsKind::Windows) return std::nullopt;  // remote hosts only map to UNC paths on Windows
        return fs::path("//" + std::string(authority) + *path);
    }
    if (path->size() >= 3 && (*path)[0] == '/' && is_drive_path(std::string_view(*path).substr(1)))
        path->erase(0, 1);  // "/C:/x" -> "C:/x"
    return fs::path(*path);
}

std::string encode_gnome_files(ClipOp op, const std::vector<fs::path>& paths) {
    std::string out = op == ClipOp::Cut ? "cut" : "copy";
    for (const auto& p : paths) out += "\n" + path_to_file_uri(p);
    return out;
}

std::optional<ClipboardFiles> decode_gnome_files(std::string_view text) {
    ClipboardFiles result;
    bool first = true;
    bool ok = true;
    for_each_line(text, [&](const std::string& line) {
        if (first) {
            first = false;
            if (line == "cut") result.op = ClipOp::Cut;
            else if (line == "copy") result.op = ClipOp::Copy;
            else ok = false;
            return;
        }
        if (line.empty()) return;
        if (const auto p = file_uri_to_path(line)) result.paths.push_back(*p);
    });
    if (first || !ok) return std::nullopt;
    return result;
}

std::string encode_uri_list(const std::vector<fs::path>& paths) {
    std::string out;
    for (const auto& p : paths) out += path_to_file_uri(p) + "\r\n";
    return out;
}

std::vector<fs::path> decode_uri_list(std::string_view text) {
    std::vector<fs::path> paths;
    for_each_line(text, [&](const std::string& line) {
        if (line.empty() || line.front() == '#') return;
        if (const auto p = file_uri_to_path(line)) paths.push_back(*p);
    });
    return paths;
}

}  // namespace qc
