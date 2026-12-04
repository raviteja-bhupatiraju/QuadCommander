#include "qc/platform/trash.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <ctime>
#include <expected>
#include <filesystem>

#include "qc/path_util.hpp"

namespace qc {
namespace fs = std::filesystem;
namespace {

std::error_code errno_code(int e = errno) { return {e, std::generic_category()}; }

int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string now_local_iso() {
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_r(&t, &tm);
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%S", &tm);
    return buf;
}

// A trash directory with files/ and info/ (mode 0700 as the spec requires for private trash).
struct TrashDir {
    fs::path files, info;
    fs::path top;      // volume top directory for relative Path=, empty for the home trash
};

std::error_code make_private_dir(const fs::path& p) {
    if (mkdir(p.c_str(), 0700) != 0 && errno != EEXIST) return errno_code();
    return {};
}

std::error_code ensure_trash_dir(const fs::path& base, TrashDir& out, fs::path top) {
    std::error_code ec;
    fs::create_directories(base.parent_path(), ec);  // $XDG_DATA_HOME may not exist yet
    if (ec) return ec;
    for (const auto& d : {base, base / "files", base / "info"})
        if ((ec = make_private_dir(d))) return ec;
    out = {base / "files", base / "info", std::move(top)};
    return {};
}

bool is_real_dir(const fs::path& p, mode_t required_bits = 0) {
    struct stat st {};
    return lstat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode) && (st.st_mode & required_bits) == required_bits;
}

// $topdir/.Trash/$uid when the admin-created .Trash is a sticky, non-symlink directory; otherwise
// $topdir/.Trash-$uid. Any failure tries the next candidate.
std::error_code ensure_topdir_trash(const fs::path& top, unsigned uid, TrashDir& out) {
    const std::string uid_s = std::to_string(uid);
    if (const fs::path shared = top / ".Trash"; is_real_dir(shared, S_ISVTX)) {
        if (!ensure_trash_dir(shared / uid_s, out, top)) return {};
    }
    return ensure_trash_dir(top / (".Trash-" + uid_s), out, top);
}

dev_t device_of(const fs::path& p, std::error_code& ec) {
    struct stat st {};
    if (lstat(p.c_str(), &st) != 0) {
        ec = errno_code();
        return 0;
    }
    return st.st_dev;
}

const fs::path* mount_for(const TrashRoots& roots, const fs::path& item, dev_t dev) {
    const fs::path* best = nullptr;
    std::size_t best_len = 0;
    for (const auto& m : roots.mount_points) {
        std::error_code ec;
        const auto len = m.native().size();
        if (is_same_or_descendant(m, item) && device_of(m, ec) == dev && !ec && (!best || len > best_len)) {
            best = &m;
            best_len = len;
        }
    }
    return best;
}

// Reserves a unique name by creating info/<name>.trashinfo with O_EXCL; returns the chosen name.
std::expected<std::string, std::error_code> reserve_name(const TrashDir& dir, const std::string& base,
                                                         const std::string& info_text) {
    for (int n = 1; n < 10000; ++n) {
        const std::string name = n == 1 ? base : base + "." + std::to_string(n);
        if (name.size() > 240) return std::unexpected(std::make_error_code(std::errc::filename_too_long));
        std::error_code ec;
        if (fs::exists(fs::symlink_status(dir.files / name, ec))) continue;  // orphan without .trashinfo
        const fs::path info_path = dir.info / (name + ".trashinfo");
        const int fd = open(info_path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd < 0) {
            if (errno == EEXIST) continue;
            return std::unexpected(errno_code());
        }
        const auto written = write(fd, info_text.data(), info_text.size());
        const int werr = errno;
        close(fd);
        if (written != static_cast<ssize_t>(info_text.size())) {
            unlink(info_path.c_str());
            return std::unexpected(errno_code(werr));
        }
        return name;
    }
    return std::unexpected(std::make_error_code(std::errc::file_exists));
}

void remove_info(const TrashDir& dir, const std::string& name) {
    std::error_code ignored;
    fs::remove(dir.info / (name + ".trashinfo"), ignored);
}

// Bytes of regular files below `p` (links are not followed).
std::uintmax_t tree_bytes(const fs::path& p, std::error_code& ec) {
    const auto st = fs::symlink_status(p, ec);
    if (ec || fs::is_symlink(st)) return 0;
    if (!fs::is_directory(st)) return fs::file_size(p, ec);
    std::uintmax_t total = 0;
    for (fs::recursive_directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end;
         it.increment(ec)) {
        if (fs::is_regular_file(it->symlink_status(ec))) total += it->file_size(ec);
    }
    return total;
}

// rename() cannot cross devices; copy then delete. Used only for the home trash fallback, so it first
// checks that the copy fits: a full disk must not be the price of deleting a large item.
std::error_code move_across_devices(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    const auto needed = tree_bytes(from, ec);
    if (ec) return ec;
    const auto space = fs::space(to.parent_path(), ec);
    if (ec) return ec;
    if (space.available < needed) return std::make_error_code(std::errc::no_space_on_device);
    fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
    if (ec) {
        std::error_code ignored;
        fs::remove_all(to, ignored);  // never leave a half copy in the trash
        return ec;
    }
    fs::remove_all(from, ec);
    return ec;
}

std::error_code trash_into(const TrashDir& dir, const fs::path& item) {
    const fs::path recorded = dir.top.empty() ? item : item.lexically_relative(dir.top);
    const auto info = format_trashinfo(recorded, now_local_iso());
    const auto name = reserve_name(dir, item.filename().string(), info);
    if (!name) return name.error();
    std::error_code ec;
    fs::rename(item, dir.files / *name, ec);
    if (ec == std::errc::cross_device_link) ec = move_across_devices(item, dir.files / *name);
    if (ec) remove_info(dir, *name);
    return ec;
}

}  // namespace

std::string trash_encode_path(std::string_view path) {
    static constexpr char hex[] = "0123456789ABCDEF";
    std::string out;
    for (const char ch : path) {
        const auto c = static_cast<unsigned char>(ch);
        if (std::isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~' || c == '/') {
            out.push_back(ch);
        } else {
            out += {'%', hex[c >> 4], hex[c & 15]};
        }
    }
    return out;
}

std::optional<std::string> trash_decode_path(std::string_view s) {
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

std::string format_trashinfo(const fs::path& original, std::string_view deletion_date) {
    return "[Trash Info]\nPath=" + trash_encode_path(to_utf8(original)) + "\nDeletionDate=" + std::string(deletion_date) + "\n";
}

std::optional<TrashInfo> parse_trashinfo(std::string_view text) {
    if (!text.starts_with("[Trash Info]")) return std::nullopt;
    std::optional<fs::path> path;
    std::string date;
    while (!text.empty()) {
        const auto nl = text.find('\n');
        const auto line = text.substr(0, nl);
        text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
        if (line.starts_with("Path=")) {
            if (const auto decoded = trash_decode_path(line.substr(5))) path = from_utf8(*decoded);
        } else if (line.starts_with("DeletionDate=")) {
            date = std::string(line.substr(13));
        }
    }
    if (!path) return std::nullopt;
    return TrashInfo{*path, date};
}

std::error_code trash_item(const TrashRoots& roots, const fs::path& given) {
    std::error_code ec;
    fs::path item = fs::absolute(given, ec).lexically_normal();
    if (ec) return ec;
    if (!item.has_filename()) item = item.parent_path();  // "dir/" names the folder itself
    if (!item.has_filename()) return std::make_error_code(std::errc::invalid_argument);  // "/"
    const dev_t item_dev = device_of(item, ec);  // lstat: a symlink is trashed itself
    if (ec) return ec;

    TrashDir home;
    if ((ec = ensure_trash_dir(roots.home_trash, home, {}))) return ec;
    const dev_t home_dev = device_of(roots.home_trash, ec);
    if (ec) return ec;
    if (item_dev == home_dev) return trash_into(home, item);

    TrashDir vol;
    if (const auto* top = mount_for(roots, item, item_dev); top && !ensure_topdir_trash(*top, roots.uid, vol))
        return trash_into(vol, item);
    // No usable trash on the item's volume (read-only, no permission, unknown mount): the spec allows
    // the home trash, reached by copy because rename cannot cross devices.
    return trash_into(home, item);
}

}  // namespace qc
