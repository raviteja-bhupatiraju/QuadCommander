#include "qc/platform/path_rules.hpp"

#include <algorithm>
#include <array>
#include <cctype>

#include "unicode_tables.hpp"
#include "utf8.hpp"

namespace qc {
namespace {

// Applies a code-point transform; undecodable input is returned unchanged.
template <class F>
std::string map_code_points(std::string_view s, F&& f) {
    const auto cps = detail::decode_utf8(s);
    return cps ? detail::encode_utf8(f(*cps)) : std::string(s);
}

bool starts_with_ci(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() &&
           std::equal(prefix.begin(), prefix.end(), s.begin(), [](char a, char b) {
               return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
           });
}

bool is_reserved_device(std::string_view name) {
    const auto dot = name.find('.');
    std::string stem(name.substr(0, dot));  // "CON.txt" is reserved too
    std::ranges::transform(stem, stem.begin(), [](char c) { return static_cast<char>(std::toupper(static_cast<unsigned char>(c))); });
    while (!stem.empty() && stem.back() == ' ') stem.pop_back();
    if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL") return true;
    return stem.size() == 4 && (stem.starts_with("COM") || stem.starts_with("LPT")) && stem[3] >= '1' && stem[3] <= '9';
}

std::size_t utf16_length(std::string_view s) {
    const auto cps = detail::decode_utf8(s);
    if (!cps) return s.size();  // invalid UTF-8 cannot exist on Windows; be conservative
    return std::ranges::fold_left(*cps, std::size_t{0}, [](std::size_t n, char32_t c) { return n + (c > 0xFFFF ? 2 : 1); });
}

bool has_char(std::string_view s, std::string_view set) { return s.find_first_of(set) != std::string_view::npos; }

bool has_control(std::string_view s) {
    return std::ranges::any_of(s, [](char c) { return static_cast<unsigned char>(c) < 0x20; });
}

}  // namespace

bool fs_type_case_sensitive(std::string_view fs_type, OsKind os) {
    static constexpr std::array insensitive{"vfat",  "msdos", "fat",   "exfat",   "ntfs",   "ntfs3", "fuseblk",
                                            "cifs",  "smb3",  "smbfs", "drvfs",   "9p",     "hfs",   "hfsplus"};
    std::string t(fs_type);
    std::ranges::transform(t, t.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    if (std::ranges::find(insensitive, t) != insensitive.end() || t == "fat32" || t == "ntfs-3g") return false;
    return default_case_sensitive(os);  // NTFS on Windows reports "NTFS" and lands in the list above
}

std::string to_nfc_limited(std::string_view utf8) {
    return map_code_points(utf8, [](const std::u32string& s) { return detail::nfc(s); });
}
std::string to_nfd_limited(std::string_view utf8) {
    return map_code_points(utf8, [](const std::u32string& s) { return detail::nfd(s); });
}

std::string strip_long_path_prefix(std::string_view path) {
    if (path.starts_with(R"(\\?\UNC\)")) return R"(\\)" + std::string(path.substr(8));
    if (path.starts_with(R"(\\?\)") || path.starts_with(R"(\\.\)")) return std::string(path.substr(4));
    return std::string(path);
}

std::string normalize_for_compare(std::string_view path, OsKind os) {
    switch (os) {
        case OsKind::Linux:
            return std::string(path);
        case OsKind::Windows: {
            auto s = strip_long_path_prefix(path);
            std::ranges::replace(s, '\\', '/');
            return map_code_points(s, [](const std::u32string& cps) { return detail::fold_case(cps); });
        }
        case OsKind::MacOS:
            return map_code_points(path, [](const std::u32string& cps) { return detail::fold_case(detail::nfd(cps)); });
    }
    return std::string(path);
}

bool same_path_key(std::string_view a, std::string_view b, OsKind os) {
    return normalize_for_compare(a, os) == normalize_for_compare(b, os);
}

bool is_network_path(std::string_view p) {
    if (p.starts_with(R"(\\?\UNC\)")) return true;
    if (p.starts_with(R"(\\?\)") || p.starts_with(R"(\\.\)")) return false;
    if (p.starts_with(R"(\\)")) return p.size() > 2 && p[2] != '\\';
    if (p.starts_with("//")) return p.size() > 2 && p[2] != '/';
    static constexpr std::array schemes{"smb://", "nfs://", "sftp://", "ftp://", "ftps://", "dav://", "davs://", "afp://"};
    return std::ranges::any_of(schemes, [&](std::string_view s) { return starts_with_ci(p, s); });
}

std::string to_long_path(std::string_view p) {
    if (p.starts_with(R"(\\?\)") || p.starts_with(R"(\\.\)")) return std::string(p);
    if (p.starts_with(R"(\\)")) return R"(\\?\UNC\)" + std::string(p.substr(2)); 
    const bool drive_abs = p.size() >= 3 && std::isalpha(static_cast<unsigned char>(p[0])) && p[1] == ':' &&
                           (p[2] == '\\' || p[2] == '/');
    if (!drive_abs) return std::string(p);
    // The \\?\ form disables '/' handling and "." / ".." folding, so normalise the separators first.
    std::string out = R"(\\?\)" + std::string(p);
    std::replace(out.begin() + 4, out.end(), '/', '\\');
    return out;
}

std::optional<std::string_view> validate_filename(std::string_view name, OsKind os) {
    if (name.empty()) return "name.empty";
    if (name == "." || name == "..") return "name.dot";
    if (name.find('\0') != std::string_view::npos || name.find('/') != std::string_view::npos) return "name.invalid_char";
    switch (os) {
        case OsKind::Linux:
            if (name.size() > 255) return "name.too_long";  // NAME_MAX bytes
            return std::nullopt;
        case OsKind::MacOS:
            if (name.find(':') != std::string_view::npos) return "name.invalid_char";  // Finder's path separator
            if (name.size() > 255) return "name.too_long";  // APFS: 255 UTF-8 bytes
            return std::nullopt;
        case OsKind::Windows:
            if (has_control(name) || has_char(name, R"(<>:"\|?*)")) return "name.invalid_char";
            if (name.back() == '.' || name.back() == ' ') return "name.trailing_dot_or_space";
            if (is_reserved_device(name)) return "name.reserved_device";
            if (utf16_length(name) > 255) return "name.too_long";
            return std::nullopt;
    }
    return std::nullopt;
}

}  // namespace qc
