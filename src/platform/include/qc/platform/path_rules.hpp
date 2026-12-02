// Portable, pure path rules. Every function takes an OsKind so all three rule sets are testable on any host.
#pragma once
#include <optional>
#include <string>
#include <string_view>

namespace qc {

enum class OsKind { Linux, Windows, MacOS };

constexpr OsKind host_os() noexcept {
#if defined(_WIN32)
    return OsKind::Windows;
#elif defined(__APPLE__)
    return OsKind::MacOS;
#else
    return OsKind::Linux;
#endif
}

// Whether names that differ only by case are different files, absent better information.
constexpr bool default_case_sensitive(OsKind os = host_os()) noexcept { return os == OsKind::Linux; }

// Case sensitivity of a mounted file system type ("ext4", "vfat", ...). Unknown types follow the OS default.
// WSL's drvfs/9p mounts are reported insensitive: treating them as insensitive is the safe error
// (a false "same file" prompts the user; a false "different file" could overwrite data).
bool fs_type_case_sensitive(std::string_view fs_type, OsKind os = host_os());

// Key under which two paths name the same file. Input is a UTF-8 path string.
//  Linux:   bytes unchanged.
//  Windows: "\\?\" / "\\?\UNC\" stripped, '\' -> '/', simple case folding.
//  macOS:   canonical decomposition (NFD) then simple case folding.
// Folding/decomposition cover ASCII, Latin-1, Latin Extended-A, Greek and Cyrillic basics only; other
// scripts compare byte-exact. Invalid UTF-8 passes through unchanged.
std::string normalize_for_compare(std::string_view path, OsKind os = host_os());
bool same_path_key(std::string_view a, std::string_view b, OsKind os = host_os());

// Canonical composition/decomposition limited to Latin-1 and Latin Extended-A precomposed letters.
std::string to_nfc_limited(std::string_view utf8);
std::string to_nfd_limited(std::string_view utf8);

// Syntactic network-path test: UNC (\\host\share, //host/share) and scheme URLs (smb://, nfs://, ...).
// Mapped drives and network mounts are detected through Volume::network instead.
bool is_network_path(std::string_view path);

// Windows long paths: prefixes absolute paths with \\?\ (UNC -> \\?\UNC\) so MAX_PATH does not apply.
// Relative paths and already prefixed paths are returned unchanged.
std::string to_long_path(std::string_view path);
std::string strip_long_path_prefix(std::string_view path);

// Validates a single file name (not a path). Returns a message id, or nullopt when valid:
// "name.empty", "name.dot", "name.invalid_char", "name.reserved_device", "name.trailing_dot_or_space",
// "name.too_long".
std::optional<std::string_view> validate_filename(std::string_view name, OsKind os = host_os());

}  // namespace qc
