#include "qc/file_io.hpp"

#include <atomic>
#include <cerrno>
#include <fstream>
#include <chrono>
#include <iterator>
#include <thread>
#ifdef _WIN32
#include <process.h>
#define QC_GETPID _getpid
#else
#include <fcntl.h>
#include <unistd.h>
#define QC_GETPID getpid
#endif

namespace qc {
namespace fs = std::filesystem;

namespace {
std::error_code last_stream_error() {
    // The streams do not expose a reason; libstdc++/MSVC leave the OS error in errno.
    return errno != 0 ? std::error_code(errno, std::generic_category()) : std::make_error_code(std::errc::io_error);
}
std::atomic<unsigned> g_tempCounter{0};
}  // namespace

std::expected<std::string, std::error_code> read_text_file(const fs::path& p) {
    errno = 0;
    std::ifstream in(p, std::ios::binary);
    if (!in) {
        return std::unexpected(last_stream_error());
    }
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad()) {
        return std::unexpected(last_stream_error());
    }
    return text;
}

std::error_code write_file_atomic(const fs::path& target, std::string_view text) {
    // A symlinked file (settings kept in a dotfiles repository) is updated in place of its target,
    // not replaced by a regular file.
    std::error_code ignored;
    fs::path path = fs::is_symlink(target, ignored) ? fs::weakly_canonical(target, ignored) : target;
    if (path.empty()) { path = target; }
    // Process id and counter: two running instances never share a temporary name. The name is built
    // from the path (not through .string(), which is lossy for non-ASCII names on Windows).
    fs::path tmpName = ".";
    tmpName += path.filename();
    tmpName += ".tmp" + std::to_string(QC_GETPID()) + "-" + std::to_string(++g_tempCounter);
    const auto tmp = path.parent_path() / tmpName;
    {
        errno = 0;
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            return last_stream_error();
        }
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.flush();
        if (!out) {
            const auto ec = last_stream_error();
            out.close();
            std::error_code ignore;
            fs::remove(tmp, ignore);
            return ec;
        }
    }
#ifndef _WIN32
    if (const int fd = ::open(tmp.c_str(), O_RDONLY); fd >= 0) {  // data on disk before the rename: a crash must not leave an empty file
        ::fsync(fd);
        ::close(fd);
    }
#endif
    std::error_code ec;
    // Atomic replace on POSIX; MoveFileEx(REPLACE_EXISTING) on Windows, where a virus scanner or the
    // indexer can briefly hold the target open: a few retries ride that out.
    for (int attempt = 0; attempt < 4; ++attempt) {
        fs::rename(tmp, path, ec);
        if (!ec) { break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(40 * (attempt + 1)));
    }
    if (ec) {
        std::error_code ignore;
        fs::remove(tmp, ignore);
    }
    return ec;
}

std::filesystem::path quarantine_file(const fs::path& path) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec) || fs::file_size(path, ec) == 0) { return {}; }
    const auto stamp = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    fs::path moved = path;
    moved += ".bad-" + std::to_string(stamp);
    fs::rename(path, moved, ec);
    return ec ? fs::path{} : moved;
}

}  // namespace qc
