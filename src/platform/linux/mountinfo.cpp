#include "qc/platform/mountinfo.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <sstream>

namespace qc {
namespace {

bool is_octal(char c) { return c >= '0' && c <= '7'; }

std::vector<std::string_view> split_spaces(std::string_view line) {
    std::vector<std::string_view> out;
    for (std::size_t i = 0; i < line.size();) {
        while (i < line.size() && line[i] == ' ') ++i;
        const auto start = i;
        while (i < line.size() && line[i] != ' ') ++i;
        if (i > start) out.push_back(line.substr(start, i - start));
    }
    return out;
}

bool under(std::string_view path, std::string_view root) {
    return path == root || (path.starts_with(root) && path.size() > root.size() && path[root.size()] == '/');
}

}  // namespace

std::string unescape_mountinfo(std::string_view s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 3 < s.size() && is_octal(s[i + 1]) && is_octal(s[i + 2]) && is_octal(s[i + 3])) {
            out.push_back(static_cast<char>(((s[i + 1] - '0') << 6) | ((s[i + 2] - '0') << 3) | (s[i + 3] - '0')));
            i += 3;
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::vector<MountEntry> parse_mountinfo(std::string_view text) {
    std::vector<MountEntry> entries;
    std::istringstream in{std::string(text)};
    for (std::string line; std::getline(in, line);) {
        // id parent major:minor root mount_point options [optional fields...] - fstype source super_options
        const auto f = split_spaces(line);
        const auto dash = std::ranges::find(f, std::string_view("-"));
        if (f.size() < 7 || dash == f.end() || static_cast<std::size_t>(f.end() - dash) < 3) continue;
        entries.push_back({unescape_mountinfo(f[4]), std::string(dash[1]), unescape_mountinfo(dash[2]), std::string(f[2])});
    }
    return entries;
}

bool is_network_fs(std::string_view t) {
    static constexpr std::array exact{"nfs", "nfs4", "cifs", "smb3", "smbfs", "afs", "ceph", "glusterfs", "lustre", "davfs"};
    return std::ranges::find(exact, t) != exact.end() || t == "fuse.sshfs" || t == "fuse.rclone" ||
           t == "fuse.davfs2" || t == "fuse.s3fs" || t == "fuse.gcsfuse";
}

bool is_pseudo_mount(const MountEntry& e) {
    static constexpr std::array pseudo{
        "proc", "sysfs", "devpts", "devtmpfs", "cgroup", "cgroup2", "securityfs", "debugfs", "tracefs", "configfs",
        "fusectl", "pstore", "bpf", "autofs", "mqueue", "hugetlbfs", "binfmt_misc", "rpc_pipefs", "nsfs", "efivarfs",
        "selinuxfs", "ramfs", "squashfs",  // squashfs = read-only snap/appimage images, never a place users browse
        "fuse.gvfsd-fuse", "fuse.portal", "fuse.lxcfs"};
    if (std::ranges::find(pseudo, e.fs_type) != pseudo.end()) return true;
    // Never list anything below the kernel's virtual trees or WSL's plumbing mounts.
    for (const std::string_view root : {"/proc", "/sys", "/dev", "/run/user", "/run/credentials", "/var/lib/docker",
                                        "/mnt/wslg", "/usr/lib/wsl", "/snap"}) {
        if (under(e.mount_point, root) && e.mount_point != "/dev/shm") return true;
    }
    // tmpfs is memory-backed scratch space; only /tmp is a place users go to.
    if (e.fs_type == "tmpfs") return e.mount_point != "/tmp";
    return false;
}

std::vector<MountEntry> user_mounts(std::string_view text) {
    std::vector<MountEntry> kept;
    for (auto& e : parse_mountinfo(text)) {
        if (is_pseudo_mount(e)) continue;
        // A later mount on the same directory hides the earlier one.
        std::erase_if(kept, [&](const MountEntry& k) { return k.mount_point == e.mount_point; });
        kept.push_back(std::move(e));
    }
    return kept;
}

}  // namespace qc
