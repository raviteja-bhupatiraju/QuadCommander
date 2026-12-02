#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <vector>

#include "qc/platform/platform.hpp"

namespace qc {
namespace fs = std::filesystem;
namespace {

std::string user_name(uid_t uid) {
    std::vector<char> buf(4096);
    passwd pw{}, *res = nullptr;
    while (getpwuid_r(uid, &pw, buf.data(), buf.size(), &res) == ERANGE) buf.resize(buf.size() * 2);
    return res ? std::string(res->pw_name) : std::to_string(uid);
}

std::string group_name(gid_t gid) {
    std::vector<char> buf(4096);
    group gr{}, *res = nullptr;
    while (getgrgid_r(gid, &gr, buf.data(), buf.size(), &res) == ERANGE) buf.resize(buf.size() * 2);
    return res ? std::string(res->gr_name) : std::to_string(gid);
}

struct RawStat {
    std::uint32_t mode = 0;
    uid_t uid = 0;
    gid_t gid = 0;
    bool has_birth = false;
    std::int64_t birth_us = 0;
};

#ifdef __linux__
std::expected<RawStat, std::error_code> raw_stat(const char* path) {
    // statx is the only Linux interface exposing the creation time; it needs kernel 4.11 / glibc 2.28.
    struct statx sx {};
    if (statx(AT_FDCWD, path, AT_SYMLINK_NOFOLLOW, STATX_BASIC_STATS | STATX_BTIME, &sx) != 0)
        return std::unexpected(std::error_code(errno, std::generic_category()));
    RawStat r{sx.stx_mode, sx.stx_uid, sx.stx_gid, false, 0};
    // Not every file system records a birth time; the mask says whether the field is valid.
    if (sx.stx_mask & STATX_BTIME) {
        r.has_birth = true;
        r.birth_us = static_cast<std::int64_t>(sx.stx_btime.tv_sec) * 1'000'000 + sx.stx_btime.tv_nsec / 1000;
    }
    return r;
}
#else
std::expected<RawStat, std::error_code> raw_stat(const char* path) {
    struct stat st {};
    if (lstat(path, &st) != 0) return std::unexpected(std::error_code(errno, std::generic_category()));
    RawStat r{st.st_mode, st.st_uid, st.st_gid, false, 0};
#ifdef __APPLE__
    r.has_birth = true;
    r.birth_us = static_cast<std::int64_t>(st.st_birthtimespec.tv_sec) * 1'000'000 + st.st_birthtimespec.tv_nsec / 1000;
#endif
    return r;
}
#endif

bool hidden_flag(const fs::path& p, const char* path) {
#ifdef __APPLE__
    struct stat st {};
    if (lstat(path, &st) == 0 && (st.st_flags & UF_HIDDEN)) return true;  // Finder's "hidden" flag
#else
    (void)path;
#endif
    const auto name = p.filename().string();
    return name.size() > 1 && name.front() == '.' && name != "..";
}

}  // namespace

std::expected<FileAttributes, std::error_code> host_file_attributes(const fs::path& p) {
    const auto raw = raw_stat(p.c_str());
    if (!raw) return std::unexpected(raw.error());
    FileAttributes a;
    const bool is_link = S_ISLNK(raw->mode);
    a.reparse_point = is_link;
    a.hidden = hidden_flag(p, p.c_str());
    // access() follows links, so a link is never reported read-only; its target's mode is not its own.
    a.readonly = !is_link && faccessat(AT_FDCWD, p.c_str(), W_OK, AT_EACCESS) != 0 && errno == EACCES;
    a.has_birth_time = raw->has_birth;
    a.birth_time_us = raw->birth_us;
    a.mode = raw->mode & 07777;
    a.permissions = permissions_string(a.mode);
    a.owner = user_name(raw->uid);
    a.group = group_name(raw->gid);
    return a;
}

}  // namespace qc
