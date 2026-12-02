// Abstract filesystem so listing, planning and file operations can run against an in-memory fake.
// Every operation reports failure through std::error_code and never throws.
#pragma once
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include "qc/cancel.hpp"
#include "qc/entry.hpp"

namespace qc {

struct FileStat {
    std::uint32_t flags = 0;
    std::int64_t size = 0;
    std::int64_t mtime = 0;
    std::int64_t ctime = 0;
    std::uint32_t mode = 0;  // POSIX-style permission bits (07777); 0 when unknown
    std::uint64_t id = 0;    // inode / file id of the item itself (symlinks: of the link); 0 = unknown
    bool is_dir() const noexcept { return flags & kDir; }
    bool is_symlink() const noexcept { return flags & kSymlink; }
};

using BatchSink = std::function<void(EntryBatch&&)>;
// Receives the number of bytes copied since the previous call.
using ByteProgress = std::function<void(std::uint64_t bytes)>;

inline constexpr std::size_t kCopyChunkBytes = 1U << 20;  // ~1 MiB per read/write round

class IFileSystem {
public:
    virtual ~IFileSystem() = default;

    // Streams the directory in batches of about `batchSize` (the first batch is flushed after
    // at most 200 entries so rows appear quickly). Stops early when cancelled.
    // Per-entry errors are skipped; a failure to open the directory is returned.
    virtual std::error_code list(const std::filesystem::path& dir, StringInterner& interner,
                                 const BatchSink& sink, const CancelToken& cancel,
                                 std::size_t batchSize) = 0;
    // Does not follow a final symlink for identity (flags describe the target as well).
    virtual std::expected<FileStat, std::error_code> stat(const std::filesystem::path& p) = 0;

    // Creates one directory; the parent must exist. Fails if `p` exists.
    virtual std::error_code make_dir(const std::filesystem::path& p) = 0;
    // Renames within one volume; replaces an existing file, never a non-empty directory.
    virtual std::error_code rename(const std::filesystem::path& from, const std::filesystem::path& to) = 0;
    // Removes one file, symlink (never its target) or empty directory.
    virtual std::error_code remove(const std::filesystem::path& p) = 0;
    virtual std::error_code create_symlink(const std::filesystem::path& target,
                                           const std::filesystem::path& link) = 0;
    virtual std::error_code create_hardlink(const std::filesystem::path& existing,
                                            const std::filesystem::path& link) = 0;
    virtual std::expected<std::filesystem::path, std::error_code> read_symlink(
        const std::filesystem::path& link) = 0;
    // Copies the bytes of `src` into a new/truncated `dst` in ~1 MiB chunks, calling `progress`
    // after each chunk and checking `cancel` between chunks (-> operation_canceled). Preserves
    // nothing else; a failed or cancelled copy may leave a partial `dst` for the caller to remove.
    // Decorators (e.g. OS-accelerated copy) override this.
    virtual std::error_code copy_file_data(const std::filesystem::path& src,
                                           const std::filesystem::path& dst,
                                           const ByteProgress& progress, const CancelToken& cancel) = 0;
    // mtime in microseconds since the Unix epoch.
    virtual std::error_code set_times(const std::filesystem::path& p, std::int64_t mtime) = 0;
    virtual std::error_code set_permissions(const std::filesystem::path& p, std::uint32_t mode) = 0;
    virtual std::expected<std::uint64_t, std::error_code> free_space(const std::filesystem::path& p) = 0;
    // True if both paths name the same underlying file (follows symlinks, like fs::equivalent).
    virtual std::expected<bool, std::error_code> same_file(const std::filesystem::path& a,
                                                           const std::filesystem::path& b) = 0;
    // Identifies the volume holding `p` (or, if it does not exist yet, its nearest existing ancestor).
    virtual std::expected<std::uint64_t, std::error_code> volume_id(const std::filesystem::path& p) = 0;
    // Moves to the OS trash. RealFs reports function_not_supported; the platform layer decorates it.
    virtual std::error_code trash(const std::filesystem::path& p) = 0;

    // Names (full paths, sorted) of the direct children of `dir`.
    std::expected<std::vector<std::filesystem::path>, std::error_code> list_children(
        const std::filesystem::path& dir);
};

// Follows a symlink chain (at most 16 hops) to the first non-symlink path. A non-symlink input is
// returned unchanged. Fails with too_many_symbolic_link_levels on loops and with the stat error
// when the chain is broken.
std::expected<std::filesystem::path, std::error_code> resolve_link(IFileSystem& fs,
                                                                   const std::filesystem::path& p);

// std::filesystem-backed implementation.
class RealFs : public IFileSystem {
public:
    std::error_code list(const std::filesystem::path& dir, StringInterner& interner,
                         const BatchSink& sink, const CancelToken& cancel,
                         std::size_t batchSize) override;
    std::expected<FileStat, std::error_code> stat(const std::filesystem::path& p) override;
    std::error_code make_dir(const std::filesystem::path& p) override;
    std::error_code rename(const std::filesystem::path& from, const std::filesystem::path& to) override;
    std::error_code remove(const std::filesystem::path& p) override;
    std::error_code create_symlink(const std::filesystem::path& target,
                                   const std::filesystem::path& link) override;
    std::error_code create_hardlink(const std::filesystem::path& existing,
                                    const std::filesystem::path& link) override;
    std::expected<std::filesystem::path, std::error_code> read_symlink(
        const std::filesystem::path& link) override;
    std::error_code copy_file_data(const std::filesystem::path& src, const std::filesystem::path& dst,
                                   const ByteProgress& progress, const CancelToken& cancel) override;
    std::error_code set_times(const std::filesystem::path& p, std::int64_t mtime) override;
    std::error_code set_permissions(const std::filesystem::path& p, std::uint32_t mode) override;
    std::expected<std::uint64_t, std::error_code> free_space(const std::filesystem::path& p) override;
    std::expected<bool, std::error_code> same_file(const std::filesystem::path& a,
                                                   const std::filesystem::path& b) override;
    std::expected<std::uint64_t, std::error_code> volume_id(const std::filesystem::path& p) override;
    std::error_code trash(const std::filesystem::path& p) override;
};

// Base for decorators: forwards everything to `inner`; override only what you replace.
class ForwardingFs : public IFileSystem {
public:
    explicit ForwardingFs(std::shared_ptr<IFileSystem> inner) : inner_(std::move(inner)) {}

    std::error_code list(const std::filesystem::path& dir, StringInterner& interner,
                         const BatchSink& sink, const CancelToken& cancel,
                         std::size_t batchSize) override {
        return inner_->list(dir, interner, sink, cancel, batchSize);
    }
    std::expected<FileStat, std::error_code> stat(const std::filesystem::path& p) override {
        return inner_->stat(p);
    }
    std::error_code make_dir(const std::filesystem::path& p) override { return inner_->make_dir(p); }
    std::error_code rename(const std::filesystem::path& from, const std::filesystem::path& to) override {
        return inner_->rename(from, to);
    }
    std::error_code remove(const std::filesystem::path& p) override { return inner_->remove(p); }
    std::error_code create_symlink(const std::filesystem::path& target,
                                   const std::filesystem::path& link) override {
        return inner_->create_symlink(target, link);
    }
    std::error_code create_hardlink(const std::filesystem::path& existing,
                                    const std::filesystem::path& link) override {
        return inner_->create_hardlink(existing, link);
    }
    std::expected<std::filesystem::path, std::error_code> read_symlink(
        const std::filesystem::path& link) override {
        return inner_->read_symlink(link);
    }
    std::error_code copy_file_data(const std::filesystem::path& src, const std::filesystem::path& dst,
                                   const ByteProgress& progress, const CancelToken& cancel) override {
        return inner_->copy_file_data(src, dst, progress, cancel);
    }
    std::error_code set_times(const std::filesystem::path& p, std::int64_t mtime) override {
        return inner_->set_times(p, mtime);
    }
    std::error_code set_permissions(const std::filesystem::path& p, std::uint32_t mode) override {
        return inner_->set_permissions(p, mode);
    }
    std::expected<std::uint64_t, std::error_code> free_space(const std::filesystem::path& p) override {
        return inner_->free_space(p);
    }
    std::expected<bool, std::error_code> same_file(const std::filesystem::path& a,
                                                   const std::filesystem::path& b) override {
        return inner_->same_file(a, b);
    }
    std::expected<std::uint64_t, std::error_code> volume_id(const std::filesystem::path& p) override {
        return inner_->volume_id(p);
    }
    std::error_code trash(const std::filesystem::path& p) override { return inner_->trash(p); }

protected:
    IFileSystem& inner() { return *inner_; }

private:
    std::shared_ptr<IFileSystem> inner_;
};

// Operations a MemFs failure can be injected into (bit mask).
enum class FsOp : std::uint32_t {
    MakeDir = 1, Rename = 2, Remove = 4, Symlink = 8, ReadData = 16, WriteData = 32,
    Attributes = 64, Trash = 128, All = 0xFFFF
};
constexpr FsOp operator|(FsOp a, FsOp b) {
    return static_cast<FsOp>(static_cast<std::uint32_t>(a) | static_cast<std::uint32_t>(b));
}

// Deterministic in-memory tree for tests. Paths are generic ('/'-separated), rooted at "/".
// File contents are not stored: a file is its size, mtime, permissions and id. Thread-safe.
class MemFs final : public IFileSystem {
public:
    MemFs();
    void add_dir(const std::filesystem::path& p);
    void add_file(const std::filesystem::path& p, std::int64_t size, std::int64_t mtime = 0);
    void add_symlink(const std::filesystem::path& p, std::string target);
    // Fault injection: listing this directory fails with `ec`.
    void fail_listing(const std::filesystem::path& p, std::error_code ec);
    // Fault injection: `ops` touching exactly this path fail with `ec`. For WriteData/ReadData,
    // `afterBytes` lets that many bytes through first (a mid-copy failure).
    void inject_failure(const std::filesystem::path& p, std::error_code ec, FsOp ops = FsOp::All,
                        std::uint64_t afterBytes = 0);
    void clear_failures();
    // Declares a volume: every path below `mountPoint` (longest prefix wins) gets `volumeId`
    // and shares `freeBytes`. The root starts as volume 1 with a practically unlimited size.
    void add_volume(const std::filesystem::path& mountPoint, std::uint64_t volumeId,
                    std::uint64_t freeBytes);
    void set_free_space(const std::filesystem::path& anyPathOnVolume, std::uint64_t freeBytes);
    // Original paths of everything moved to the in-memory trash, oldest first.
    std::vector<std::filesystem::path> trashed() const;
    bool exists(const std::filesystem::path& p) const;

    std::error_code list(const std::filesystem::path& dir, StringInterner& interner,
                         const BatchSink& sink, const CancelToken& cancel,
                         std::size_t batchSize) override;
    std::expected<FileStat, std::error_code> stat(const std::filesystem::path& p) override;
    std::error_code make_dir(const std::filesystem::path& p) override;
    std::error_code rename(const std::filesystem::path& from, const std::filesystem::path& to) override;
    std::error_code remove(const std::filesystem::path& p) override;
    std::error_code create_symlink(const std::filesystem::path& target,
                                   const std::filesystem::path& link) override;
    std::error_code create_hardlink(const std::filesystem::path& existing,
                                    const std::filesystem::path& link) override;
    std::expected<std::filesystem::path, std::error_code> read_symlink(
        const std::filesystem::path& link) override;
    std::error_code copy_file_data(const std::filesystem::path& src, const std::filesystem::path& dst,
                                   const ByteProgress& progress, const CancelToken& cancel) override;
    std::error_code set_times(const std::filesystem::path& p, std::int64_t mtime) override;
    std::error_code set_permissions(const std::filesystem::path& p, std::uint32_t mode) override;
    std::expected<std::uint64_t, std::error_code> free_space(const std::filesystem::path& p) override;
    std::expected<bool, std::error_code> same_file(const std::filesystem::path& a,
                                                   const std::filesystem::path& b) override;
    std::expected<std::uint64_t, std::error_code> volume_id(const std::filesystem::path& p) override;
    std::error_code trash(const std::filesystem::path& p) override;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

}  // namespace qc
