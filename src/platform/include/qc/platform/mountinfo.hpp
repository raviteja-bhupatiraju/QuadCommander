// /proc/self/mountinfo parsing (Linux). Pure text in, volumes out.
#pragma once
#include <string>
#include <string_view>
#include <vector>

#include "qc/platform/platform.hpp"

namespace qc {

struct MountEntry {
    std::string mount_point;  // octal escapes (\040) decoded; bytes otherwise untouched
    std::string fs_type;
    std::string source;
    std::string major_minor;
};

std::string unescape_mountinfo(std::string_view field);
std::vector<MountEntry> parse_mountinfo(std::string_view text);

// True for pseudo/virtual file systems and mount points that should not appear as user volumes.
bool is_pseudo_mount(const MountEntry& e);
bool is_network_fs(std::string_view fs_type);

// parse + filter + dedupe by mount point (the last mount on a directory wins). No disk access.
std::vector<MountEntry> user_mounts(std::string_view mountinfo_text);

}  // namespace qc
