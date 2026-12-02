// freedesktop.org Trash specification 1.0 (used on Linux; the struct is portable so options compile everywhere).
#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace qc {

struct TrashRoots {
    std::filesystem::path home_trash;     // e.g. $XDG_DATA_HOME/Trash
    std::vector<std::filesystem::path> mount_points;  // top directories of other volumes
    unsigned uid = 0;
};

struct TrashInfo {
    std::filesystem::path original_path;  // absolute, or relative to the volume top directory
    std::string deletion_date;            // "YYYY-MM-DDThh:mm:ss", local time
};

// Percent-encoding used by .trashinfo Path= (RFC 3986 unreserved characters and '/' stay literal).
std::string trash_encode_path(std::string_view path);
std::optional<std::string> trash_decode_path(std::string_view encoded);

std::string format_trashinfo(const std::filesystem::path& original, std::string_view deletion_date);
std::optional<TrashInfo> parse_trashinfo(std::string_view text);

// Moves `path` to the trash. Same device as the home trash -> home trash. Otherwise $topdir/.Trash/$uid or
// $topdir/.Trash-$uid on the file's own volume; if neither can be made, the item is copied into the home
// trash and the original removed (home trash only, never a silent permanent delete).
std::error_code trash_item(const TrashRoots& roots, const std::filesystem::path& path);

}  // namespace qc
