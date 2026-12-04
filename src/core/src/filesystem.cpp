#include "qc/filesystem.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <fstream>
#include <memory>
#include <functional>
#include <vector>

#ifndef _WIN32
// POSIX only: st_dev / st_ino identify volumes and files exactly (std::filesystem cannot).
#include <sys/stat.h>
#endif

#include "native_dir.hpp"
#include "qc/entry.hpp"
#include "qc/path_util.hpp"

namespace qc {
namespace fs = std::filesystem;

namespace {
constexpr std::size_t kFirstBatch = 200;

fs::file_time_type from_unix_us(std::int64_t us) {
    using namespace std::chrono;
    return clock_cast<fs::file_time_type::clock>(system_clock::time_point(microseconds(us)));
}

std::error_code errc_of(std::errc e) { return std::make_error_code(e); }

// Error of a failed stream operation: libstdc++/MSVC leave the OS error in errno.
std::error_code stream_error() {
    return errno != 0 ? std::error_code(errno, std::generic_category()) : errc_of(std::errc::io_error);
}

// `p` itself if it exists, otherwise its nearest existing ancestor (empty if none).
fs::path nearest_existing(fs::path p) {
    std::error_code ec;
    p = fs::absolute(p, ec);
    while (!p.empty() && !fs::exists(fs::symlink_status(p, ec))) {
        const auto parent = p.parent_path();
        if (parent == p) {
            break;
        }
        p = parent;
    }
    return p;
}

}  // namespace

std::error_code RealFs::list(const fs::path& dir, StringInterner& interner, const BatchSink& sink,
                             const CancelToken& cancel, std::size_t batchSize) {
    return detail::list_native(dir, interner, sink, cancel, batchSize, kFirstBatch);
}

std::expected<FileStat, std::error_code> RealFs::stat(const fs::path& p) { return detail::stat_native(p); }

std::error_code RealFs::make_dir(const fs::path& p) {
    std::error_code ec;
    const bool created = fs::create_directory(p, ec);
    return ec ? ec : (created ? ec : errc_of(std::errc::file_exists));
}

std::error_code RealFs::rename(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    fs::rename(from, to, ec);
    return ec;
}

std::error_code RealFs::remove(const fs::path& p) {
    std::error_code ec;
    const bool removed = fs::remove(p, ec);  // removes a symlink itself, never its target
    return ec ? ec : (removed ? ec : errc_of(std::errc::no_such_file_or_directory));
}

std::error_code RealFs::create_symlink(const fs::path& target, const fs::path& link) {
    std::error_code ec;
    // Windows distinguishes directory and file links; elsewhere both calls are identical.
    const bool dirTarget = fs::is_directory(link.parent_path() / target, ec);
    ec.clear();
    if (dirTarget) {
        fs::create_directory_symlink(target, link, ec);
    } else {
        fs::create_symlink(target, link, ec);
    }
    return ec;
}

std::error_code RealFs::create_hardlink(const fs::path& existing, const fs::path& link) {
    std::error_code ec;
    fs::create_hard_link(existing, link, ec);
    return ec;
}

std::expected<fs::path, std::error_code> RealFs::read_symlink(const fs::path& link) {
    std::error_code ec;
    auto target = fs::read_symlink(link, ec);
    if (ec) {
        return std::unexpected(ec);
    }
    return target;
}

std::error_code RealFs::copy_file_data(const fs::path& src, const fs::path& dst,
                                       const ByteProgress& progress, const CancelToken& cancel) {
    // Portable chunked fallback. Truncating a file onto itself would destroy it, so refuse.
    std::error_code same;
    if (fs::exists(dst, same) && fs::equivalent(src, dst, same)) {
        return errc_of(std::errc::device_or_resource_busy);
    }
    errno = 0;
    std::ifstream in(src, std::ios::binary);
    if (!in) {
        return stream_error();
    }
    errno = 0;
    std::ofstream out(dst, std::ios::binary | std::ios::trunc);
    if (!out) {
        return stream_error();
    }
    // One buffer per thread, allocated once and not zero-filled: a fresh zeroed 1 MiB per file made
    // copying many small files spend most of its time in the allocator.
    thread_local const std::unique_ptr<char[]> bufStorage(new char[kCopyChunkBytes]);
    struct { char* p; std::size_t n; char* data() const { return p; } std::size_t size() const { return n; } } buf{bufStorage.get(), kCopyChunkBytes};
    while (in) {
        if (cancel.cancelled()) {
            return errc_of(std::errc::operation_canceled);
        }
        errno = 0;
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        const auto got = in.gcount();
        if (in.bad() || (in.fail() && !in.eof())) {
            return stream_error();
        }
        if (got > 0) {
            errno = 0;
            out.write(buf.data(), got);
            if (!out) {
                return stream_error();
            }
            progress(static_cast<std::uint64_t>(got));
        }
    }
    errno = 0;
    out.close();  // flush errors (e.g. ENOSPC) surface here
    return out.fail() ? stream_error() : std::error_code{};
}

std::error_code RealFs::set_times(const fs::path& p, std::int64_t mtime) {
    std::error_code ec;
    fs::last_write_time(p, from_unix_us(mtime), ec);
    return ec;
}

std::error_code RealFs::set_permissions(const fs::path& p, std::uint32_t mode) {
    std::error_code ec;
    fs::permissions(p, static_cast<fs::perms>(mode & 07777U), fs::perm_options::replace, ec);
    return ec;
}

std::expected<std::uint64_t, std::error_code> RealFs::free_space(const fs::path& p) {
    std::error_code ec;
    const auto info = fs::space(nearest_existing(p), ec);
    if (ec) {
        return std::unexpected(ec);
    }
    return static_cast<std::uint64_t>(info.available);
}

std::expected<bool, std::error_code> RealFs::same_file(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    const bool same = fs::equivalent(a, b, ec);
    if (ec) {
        return std::unexpected(ec);
    }
    return same;
}

std::expected<std::uint64_t, std::error_code> RealFs::volume_id(const fs::path& p) {
    const auto existing = nearest_existing(p);
#ifndef _WIN32
    struct stat sb {};
    if (::stat(existing.c_str(), &sb) != 0) {
        return std::unexpected(std::error_code(errno, std::generic_category()));
    }
    return static_cast<std::uint64_t>(sb.st_dev);
#else
    // Without device numbers, the drive/UNC root is the best portable volume identity. It is compared
    // case-insensitively and without the \\?\ prefix, or "c:\x" and "C:\y" would look like two volumes
    // (and a same-drive move would run as copy + delete).
    auto root = to_utf8(existing.root_name());
    if (root.starts_with("\\\\?\\")) { root.erase(0, 4); }
    std::ranges::transform(root, root.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return std::hash<std::string>{}(root);
#endif
}

std::error_code RealFs::trash(const fs::path&) { return errc_of(std::errc::function_not_supported); }

std::expected<std::vector<fs::path>, std::error_code> IFileSystem::list_children(const fs::path& dir) {
    StringInterner interner;
    std::vector<fs::path> out;
    const auto ec = list(
        dir, interner,
        [&](EntryBatch&& b) {
            for (const auto& e : b.entries) {
                out.push_back(dir / from_utf8(std::string_view(b.names).substr(e.nameOff, e.nameLen)));
            }
        },
        {}, 4096);
    if (ec) {
        return std::unexpected(ec);
    }
    std::ranges::sort(out);
    return out;
}

std::expected<fs::path, std::error_code> resolve_link(IFileSystem& fs, const fs::path& p) {
    constexpr int kMaxHops = 16;
    auto cur = p;
    for (int hop = 0; hop < kMaxHops; ++hop) {
        const auto st = fs.stat(cur);
        if (!st) {
            return std::unexpected(st.error());
        }
        if (!st->is_symlink()) {
            return cur;
        }
        const auto target = fs.read_symlink(cur);
        if (!target) {
            return std::unexpected(target.error());
        }
        cur = (target->is_absolute() ? *target : cur.parent_path() / *target).lexically_normal();
    }
    return std::unexpected(errc_of(std::errc::too_many_symbolic_link_levels));
}

}  // namespace qc
