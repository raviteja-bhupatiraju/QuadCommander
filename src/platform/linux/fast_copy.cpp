#include <fcntl.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/sendfile.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <vector>
#include <utility>

#include "qc/platform/platform.hpp"

namespace qc {
namespace fs = std::filesystem;
namespace {

constexpr std::size_t kChunk = 4u << 20;  // cancel/progress granularity

std::error_code errno_code(int e = errno) { return {e, std::generic_category()}; }

// RAII file descriptor.
class Fd {
public:
    explicit Fd(int fd = -1) : fd_(fd) {}
    Fd(Fd&& o) noexcept : fd_(std::exchange(o.fd_, -1)) {}
    Fd& operator=(Fd&& o) noexcept {
        if (this != &o) {
            reset();
            fd_ = std::exchange(o.fd_, -1);
        }
        return *this;
    }
    ~Fd() { reset(); }
    int get() const noexcept { return fd_; }
    explicit operator bool() const noexcept { return fd_ >= 0; }
    // Returns the close() result so write errors that surface at close are not lost.
    int close_now() noexcept { return fd_ >= 0 ? ::close(std::exchange(fd_, -1)) : 0; }

private:
    void reset() noexcept { close_now(); }
    int fd_;
};

// Removes the temporary file unless committed.
class TempFile {
public:
    explicit TempFile(fs::path p) : path_(std::move(p)) {}
    TempFile(const TempFile&) = delete;
    TempFile& operator=(const TempFile&) = delete;
    ~TempFile() {
        if (armed_) unlink(path_.c_str());
    }
    const fs::path& path() const { return path_; }
    void commit() { armed_ = false; }

private:
    fs::path path_;
    bool armed_ = true;
};

// Methods tried in order of speed; a method that the file systems refuse is dropped for the rest of the copy.
enum class Method { CopyFileRange, Sendfile, ReadWrite };

bool unsupported(int e) {
    return e == EXDEV || e == ENOSYS || e == EINVAL || e == EOPNOTSUPP || e == ENOTSUP || e == EBADF || e == EPERM ||
           e == ETXTBSY || e == EIO || e == ENOTTY;
}

std::expected<std::size_t, std::error_code> read_write_chunk(int in, int out, std::size_t n) {
    static thread_local std::vector<char> buf(256 * 1024);
    const auto got = read(in, buf.data(), std::min(n, buf.size()));
    if (got < 0) return std::unexpected(errno_code());
    for (ssize_t done = 0; done < got;) {
        const auto w = write(out, buf.data() + done, static_cast<std::size_t>(got - done));
        if (w < 0) {
            if (errno == EINTR) continue;
            return std::unexpected(errno_code());
        }
        done += w;
    }
    return static_cast<std::size_t>(got);
}

// One step of up to n bytes. 0 = end of input. Downgrades `method` and retries when it is unsupported.
std::expected<std::size_t, std::error_code> copy_step(Method& method, int in, int out, std::size_t n) {
    for (;;) {
        ssize_t r = 0;
        switch (method) {
            case Method::CopyFileRange:
                r = copy_file_range(in, nullptr, out, nullptr, n, 0);
                break;
            case Method::Sendfile:
                r = sendfile(out, in, nullptr, n);
                break;
            case Method::ReadWrite:
                return read_write_chunk(in, out, n);
        }
        if (r >= 0) return static_cast<std::size_t>(r);
        if (errno == EINTR) continue;
        if (!unsupported(errno) || method == Method::ReadWrite) return std::unexpected(errno_code());
        // Only downgrade before any byte moved: a partially advanced offset would otherwise be unknown.
        // (Both syscalls above use the descriptors' own offsets, so progress is never lost anyway.)
        method = method == Method::CopyFileRange ? Method::Sendfile : Method::ReadWrite;
    }
}

std::string temp_name() {
    static std::atomic<unsigned> counter{0};
    return ".qcpart-" + std::to_string(getpid()) + "-" + std::to_string(counter.fetch_add(1)) + ".tmp";
}

// Publishes the finished temp file. renameat2(RENAME_NOREPLACE) closes the check-then-rename race when
// overwriting is not allowed; file systems without it fall back to a plain existence check.
std::error_code publish(const fs::path& tmp, const fs::path& dst, bool overwrite) {
    if (overwrite) return rename(tmp.c_str(), dst.c_str()) == 0 ? std::error_code{} : errno_code();
    if (renameat2(AT_FDCWD, tmp.c_str(), AT_FDCWD, dst.c_str(), RENAME_NOREPLACE) == 0) return {};
    if (errno != EINVAL && errno != ENOSYS && errno != ENOTSUP) return errno_code();
    struct stat st {};
    if (lstat(dst.c_str(), &st) == 0) return std::make_error_code(std::errc::file_exists);
    return rename(tmp.c_str(), dst.c_str()) == 0 ? std::error_code{} : errno_code();
}

std::error_code copy_contents(int in, int out, const CopyProgress& progress, const CancelToken& cancel) {
    // Reflink (copy-on-write clone) is instant on btrfs/xfs/bcachefs; it only works for a whole file.
    if (ioctl(out, FICLONE, in) == 0) {
        struct stat st {};
        if (progress && fstat(in, &st) == 0 && st.st_size > 0) progress(static_cast<std::uint64_t>(st.st_size));
        return {};
    }
    Method method = Method::CopyFileRange;
    for (;;) {
        if (cancel.cancelled()) return std::make_error_code(std::errc::operation_canceled);
        const auto step = copy_step(method, in, out, kChunk);
        if (!step) return step.error();
        if (*step == 0) return {};
        if (progress) progress(*step);
    }
}

}  // namespace

std::error_code fast_copy_file(const fs::path& src, const fs::path& dst, const CopyProgress& progress,
                               const CancelToken& cancel, const CopyOptions& options) {
    if (cancel.cancelled()) return std::make_error_code(std::errc::operation_canceled);
    // O_NONBLOCK: opening a FIFO must not hang; it has no effect on regular files.
    Fd in(open(src.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK));
    if (!in) return errno_code();
    struct stat st {};
    if (fstat(in.get(), &st) != 0) return errno_code();
    if (S_ISDIR(st.st_mode)) return std::make_error_code(std::errc::is_a_directory);
    // Devices, sockets and pipes have no end: copying one would never finish.
    if (!S_ISREG(st.st_mode)) return std::make_error_code(std::errc::operation_not_supported);

    if (!options.overwrite) {
        struct stat existing {};
        if (lstat(dst.c_str(), &existing) == 0) return std::make_error_code(std::errc::file_exists);
    }
    // The temporary lives next to the destination so the final rename stays on one file system.
    // A staged caller already provides one: write the destination itself.
    TempFile tmp(options.staged ? dst : dst.parent_path() / temp_name());
    Fd out(open(tmp.path().c_str(), O_WRONLY | O_CREAT | (options.staged ? O_TRUNC : O_EXCL) | O_CLOEXEC, 0600));
    if (!out) return errno_code();

    if (const auto ec = copy_contents(in.get(), out.get(), progress, cancel)) return ec;
    // Failures here are ignored on purpose where the destination file system lacks the feature (vfat, 9p).
    fchmod(out.get(), st.st_mode & 07777);
    const timespec times[2] = {st.st_atim, st.st_mtim};
    futimens(out.get(), times);
    if (out.close_now() != 0) return errno_code();  // delayed write errors (NFS, quota) show up here
    if (!options.staged) {
        if (const auto ec = publish(tmp.path(), dst, options.overwrite)) return ec;
    }
    tmp.commit();
    return {};
}

}  // namespace qc
