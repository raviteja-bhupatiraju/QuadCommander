#include "native_dir.hpp"

#include <algorithm>
#include <cerrno>
#include <optional>
#include <string>
#include <string_view>

#include "qc/listing.hpp"
#include "qc/path_util.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace qc::detail {
namespace fs = std::filesystem;

namespace {

// Collects entries and hands them to the sink in batches (a small first batch, so rows show early).
class BatchWriter {
public:
    BatchWriter(const BatchSink& sink, std::size_t batchSize, std::size_t firstBatch)
        : sink_(sink), limit_(std::min(batchSize, firstBatch)), batchSize_(batchSize) {}
    void add(std::string_view name, const Entry& e) {
        batch_.add(name, e);
        if (batch_.entries.size() >= limit_) {
            flush();
            limit_ = batchSize_;
        }
    }
    void flush() {
        if (!batch_.entries.empty()) {
            sink_(std::move(batch_));
            batch_ = {};
        }
    }

private:
    const BatchSink& sink_;
    EntryBatch batch_;
    std::size_t limit_, batchSize_;
};

#ifdef _WIN32

std::error_code last_error() { return {static_cast<int>(::GetLastError()), std::system_category()}; }

std::int64_t unix_us(FILETIME ft) {
    constexpr std::int64_t kEpochDiff100ns = 116444736000000000LL;  // 1601-01-01 -> 1970-01-01
    const auto t = (static_cast<std::int64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    return t == 0 ? 0 : (t - kEpochDiff100ns) / 10;
}

std::int64_t size_of(DWORD high, DWORD low) { return (static_cast<std::int64_t>(high) << 32) | low; }

bool executable_ext(std::string_view ext) {
    return ext == "exe" || ext == "com" || ext == "bat" || ext == "cmd";
}

struct WinInfo {
    DWORD attrs = 0;
    std::int64_t size = 0, created = 0, written = 0;
};

// Symbolic links and junctions both redirect; treat both as links so nothing recurses through them.
bool is_link(DWORD attrs, DWORD reparseTag) {
    return (attrs & FILE_ATTRIBUTE_REPARSE_POINT) &&
           (reparseTag == IO_REPARSE_TAG_SYMLINK || reparseTag == IO_REPARSE_TAG_MOUNT_POINT);
}

// `p` made safe to hand to the Win32 API: a bare drive ("C:" is the drive's current folder) gets its
// root backslash, and an absolute path near MAX_PATH takes the extended-length prefix (\\?\ or \\?\UNC\).
fs::path win_path(const fs::path& p) {
    std::wstring s = p.native();
    if (!s.empty() && s.back() == L':') {
        s += L'\\';
    }
    const fs::path q(s);
    constexpr std::size_t kNearMaxPath = 240;
    if (s.size() < kNearMaxPath || s.starts_with(L"\\\\?\\") || !q.is_absolute()) {
        return q;
    }
    auto n = q.lexically_normal().make_preferred().native();  // the prefix turns off Win32's own normalisation
    if (n.starts_with(L"\\\\")) {
        n.replace(0, 2, L"\\\\?\\UNC\\");
    } else {
        n.insert(0, L"\\\\?\\");
    }
    return n;
}

// Attributes, size and times of a link's final target; nullopt if the target is missing.
std::optional<WinInfo> follow(const fs::path& p) {
    const HANDLE h = ::CreateFileW(p.c_str(), FILE_READ_ATTRIBUTES,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return std::nullopt;
    }
    BY_HANDLE_FILE_INFORMATION bi{};
    const bool ok = ::GetFileInformationByHandle(h, &bi);
    ::CloseHandle(h);
    if (!ok) {
        return std::nullopt;
    }
    return WinInfo{bi.dwFileAttributes, size_of(bi.nFileSizeHigh, bi.nFileSizeLow),
                   unix_us(bi.ftCreationTime), unix_us(bi.ftLastWriteTime)};
}

// Shared by listing and stat: `own` describes the item itself, `full` is its path.
struct Described {
    std::uint32_t flags = 0;
    WinInfo info;  // of the target for a working link, else of the item
};

Described describe(const WinInfo& own, DWORD reparseTag, const fs::path& full, std::string_view ext) {
    Described d{0, own};
    if (is_link(own.attrs, reparseTag)) {
        d.flags |= kSymlink;
        if (auto t = follow(full)) {
            d.info = *t;
        } else {
            d.flags |= kBroken;
        }
    }
    const DWORD a = d.info.attrs;
    // Hidden/system belong to the item the user sees, not to a link's target.
    if (own.attrs & FILE_ATTRIBUTE_HIDDEN) { d.flags |= kHidden; }
    if (own.attrs & FILE_ATTRIBUTE_SYSTEM) { d.flags |= kSystem; }
    if (a & FILE_ATTRIBUTE_DIRECTORY) {
        d.flags |= kDir;  // read-only on folders only marks shell customisation; ignore it
    } else {
        if (a & FILE_ATTRIBUTE_READONLY) { d.flags |= kReadOnly; }
        if (executable_ext(ext)) { d.flags |= kExecutable; }
    }
    return d;
}

#else  // POSIX

std::error_code errno_error() { return {errno, std::generic_category()}; }

struct RawStat {
    mode_t mode = 0;
    std::int64_t size = 0, mtime = 0, btime = 0;
    std::uint64_t ino = 0;
};

constexpr std::int64_t us(std::int64_t sec, std::int64_t nsec) { return sec * 1'000'000 + nsec / 1000; }

// One stat of `name` relative to `dirFd` (AT_FDCWD for absolute paths). false + errno on failure.
bool stat_at(int dirFd, const char* name, bool follow, RawStat& out) {
#if defined(__linux__) && defined(STATX_BTIME)
    struct statx sx {};
    const int flags = (follow ? 0 : AT_SYMLINK_NOFOLLOW) | AT_NO_AUTOMOUNT;
    if (::statx(dirFd, name, flags, STATX_TYPE | STATX_MODE | STATX_SIZE | STATX_MTIME | STATX_INO | STATX_BTIME,
                &sx) == 0) {
        out = {sx.stx_mode, static_cast<std::int64_t>(sx.stx_size), us(sx.stx_mtime.tv_sec, sx.stx_mtime.tv_nsec),
               (sx.stx_mask & STATX_BTIME) ? us(sx.stx_btime.tv_sec, sx.stx_btime.tv_nsec) : 0, sx.stx_ino};
        return true;
    }
    if (errno != ENOSYS) {
        return false;
    }
#endif
    struct stat sb {};
    if (::fstatat(dirFd, name, &sb, follow ? 0 : AT_SYMLINK_NOFOLLOW) != 0) {
        return false;
    }
#ifdef __APPLE__
    out = {sb.st_mode, sb.st_size, us(sb.st_mtimespec.tv_sec, sb.st_mtimespec.tv_nsec),
           us(sb.st_birthtimespec.tv_sec, sb.st_birthtimespec.tv_nsec), sb.st_ino};
#else
    out = {sb.st_mode, sb.st_size, us(sb.st_mtim.tv_sec, sb.st_mtim.tv_nsec), 0, sb.st_ino};
#endif
    return true;
}

struct Described {
    std::uint32_t flags = 0;
    RawStat st;  // of the target for a working link, else of the item
};

// `own` is the lstat result; follows a symlink once more through `dirFd`/`name`.
Described describe(const RawStat& own, int dirFd, const char* name, bool hidden) {
    Described d{0, own};
    if (S_ISLNK(own.mode)) {
        d.flags |= kSymlink;
        RawStat target;
        if (stat_at(dirFd, name, true, target)) {
            d.st = target;
        } else {
            d.flags |= kBroken;
        }
    }
    const mode_t m = d.st.mode;
    if (S_ISDIR(m)) {
        d.flags |= kDir;
    } else if (m & S_IXUSR) {
        d.flags |= kExecutable;
    }
    if (!(m & S_IWUSR)) {
        d.flags |= kReadOnly;
    }
    if (hidden) {
        d.flags |= kHidden;
    }
    return d;
}

#endif

}  // namespace

#ifdef _WIN32

std::error_code list_native(const fs::path& requested, StringInterner& interner, const BatchSink& sink,
                            const CancelToken& cancel, std::size_t batchSize, std::size_t firstBatch) {
    const fs::path dir = win_path(requested);
    WIN32_FIND_DATAW fd{};
    const HANDLE h = ::FindFirstFileExW((dir / L"*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr,
                                        FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD err = ::GetLastError();
        return err == ERROR_FILE_NOT_FOUND ? std::error_code{} : std::error_code(static_cast<int>(err), std::system_category());
    }
    BatchWriter out(sink, batchSize, firstBatch);
    do {
        if (cancel.cancelled()) {
            ::FindClose(h);
            return {};
        }
        const std::wstring_view wname(fd.cFileName);
        if (wname == L"." || wname == L"..") {
            continue;
        }
        const std::string name = to_utf8(fs::path(wname));
        const std::string ext = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? std::string() : lower_ascii_ext(name);
        const WinInfo own{fd.dwFileAttributes, size_of(fd.nFileSizeHigh, fd.nFileSizeLow), unix_us(fd.ftCreationTime),
                          unix_us(fd.ftLastWriteTime)};
        const auto d = describe(own, fd.dwReserved0, dir / wname, ext);
        Entry e;
        e.flags = d.flags;
        e.size = (d.flags & (kDir | kBroken)) ? 0 : d.info.size;
        e.mtime = d.info.written;
        e.ctime = d.info.created;
        if (!(e.flags & kDir)) {
            e.ext = interner.intern(ext);
        }
        out.add(name, e);
    } while (::FindNextFileW(h, &fd));
    const DWORD err = ::GetLastError();
    ::FindClose(h);
    out.flush();
    return err == ERROR_NO_MORE_FILES ? std::error_code{} : partial_listing_error(static_cast<int>(err));
}

std::expected<FileStat, std::error_code> stat_native(const fs::path& requested) {
    const fs::path p = win_path(requested);
    WIN32_FILE_ATTRIBUTE_DATA ad{};
    if (!::GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &ad)) {
        return std::unexpected(last_error());
    }
    DWORD tag = 0;
    if (ad.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        WIN32_FIND_DATAW fd{};
        if (const HANDLE h = ::FindFirstFileExW(p.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
            h != INVALID_HANDLE_VALUE) {
            tag = fd.dwReserved0;
            ::FindClose(h);
        }
    }
    const std::string ext = lower_ascii_ext(to_utf8(p.filename()));
    const WinInfo own{ad.dwFileAttributes, size_of(ad.nFileSizeHigh, ad.nFileSizeLow), unix_us(ad.ftCreationTime),
                      unix_us(ad.ftLastWriteTime)};
    const auto d = describe(own, tag, p, ext);
    FileStat s;
    s.flags = d.flags;
    s.size = (d.flags & (kDir | kBroken)) ? 0 : d.info.size;
    s.mtime = d.info.written;
    s.ctime = d.info.created;
    s.mode = (own.attrs & FILE_ATTRIBUTE_READONLY) ? 0555U : 0777U;  // what std::filesystem reports on Windows
    return s;
}

#else  // POSIX

std::error_code list_native(const fs::path& dir, StringInterner& interner, const BatchSink& sink,
                            const CancelToken& cancel, std::size_t batchSize, std::size_t firstBatch) {
    DIR* d = ::opendir(dir.c_str());
    if (!d) {
        return errno_error();
    }
    const int dfd = ::dirfd(d);
    BatchWriter out(sink, batchSize, firstBatch);
    int readError = 0;
    while (true) {
        if (cancel.cancelled()) {
            break;
        }
        errno = 0;
        const dirent* de = ::readdir(d);
        if (!de) {
            readError = errno;  // 0 at the end of the directory
            break;
        }
        const char* n = de->d_name;
        if (n[0] == '.' && (n[1] == '\0' || (n[1] == '.' && n[2] == '\0'))) {
            continue;
        }
        RawStat own;
        if (!stat_at(dfd, n, false, own)) {
            if (errno == ENOENT) {
                continue;  // deleted since readdir
            }
            own.mode = de->d_type == DT_DIR ? S_IFDIR | S_IRWXU
                       : de->d_type == DT_LNK ? S_IFLNK | S_IRWXU
                                              : S_IFREG | S_IRUSR | S_IWUSR;
        }
        const auto desc = describe(own, dfd, n, n[0] == '.');
        const std::string_view name(n);
        Entry e;
        e.flags = desc.flags;
        e.size = (desc.flags & (kDir | kBroken)) ? 0 : desc.st.size;
        e.mtime = desc.st.mtime;
        e.ctime = desc.st.btime;
        if (!(e.flags & kDir)) {
            e.ext = interner.intern(lower_ascii_ext(name));
        }
        out.add(name, e);
    }
    ::closedir(d);
    out.flush();
    return readError ? partial_listing_error(readError) : std::error_code{};
}

std::expected<FileStat, std::error_code> stat_native(const fs::path& p) {
    RawStat own;
    if (!stat_at(AT_FDCWD, p.c_str(), false, own)) {
        return std::unexpected(errno_error());
    }
    const auto fn = p.filename().native();
    const auto d = describe(own, AT_FDCWD, p.c_str(), !fn.empty() && fn[0] == '.' && fn != "." && fn != "..");
    FileStat s;
    s.flags = d.flags;
    s.size = (d.flags & (kDir | kBroken)) ? 0 : d.st.size;
    s.mtime = d.st.mtime;
    s.ctime = d.st.btime;
    s.mode = static_cast<std::uint32_t>(own.mode) & 07777U;
    s.id = own.ino;
    return s;
}

#endif

}  // namespace qc::detail
