// NOT COMPILED ON THIS HOST (macOS only): written against the Darwin C API, untested.
// Pure C/C++ parts of the macOS platform: mounts, free space and file copy (no Objective-C needed).
#include <copyfile.h>
#include <stdio.h>  // renamex_np, RENAME_EXCL
#include <fcntl.h>
#include <sys/clonefile.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>

#include "mac_internal.hpp"

namespace qc {
namespace fs = std::filesystem;

namespace mac {

std::expected<SpaceInfo, std::error_code> space_of(const fs::path& p) {
    struct statvfs sv {};
    if (statvfs(p.c_str(), &sv) != 0) return std::unexpected(std::error_code(errno, std::generic_category()));
    const auto unit = static_cast<std::uint64_t>(sv.f_frsize);
    return SpaceInfo{sv.f_blocks * unit, sv.f_bfree * unit, sv.f_bavail * unit};
}

std::vector<Volume> mounted_volumes(bool query_space) {
    struct statfs* mounts = nullptr;
    const int n = getmntinfo(&mounts, MNT_NOWAIT);  // MNT_NOWAIT: never block on a hung network mount
    std::vector<Volume> out;
    for (int i = 0; i < n; ++i) {
        const auto& m = mounts[i];
        // Skip system plumbing (devfs, autofs, the read-only system snapshot's firmlinked volumes).
        if (m.f_flags & MNT_DONTBROWSE) continue;
        Volume v;
        v.mount = m.f_mntonname;
        v.device = m.f_mntfromname;
        v.fs_type = m.f_fstypename;
        v.label = v.mount == "/" ? "Macintosh HD" : v.mount.filename().string();
        v.network = !(m.f_flags & MNT_LOCAL);
        v.removable = (m.f_flags & MNT_REMOVABLE) != 0 || v.mount.string().starts_with("/Volumes/");
        if (query_space) {
            v.total = static_cast<std::uint64_t>(m.f_blocks) * m.f_bsize;
            v.free = static_cast<std::uint64_t>(m.f_bfree) * m.f_bsize;
        }
        out.push_back(std::move(v));
    }
    return out;
}

}  // namespace mac

namespace {

struct CopyState {
    const CopyProgress* progress;
    const CancelToken* cancel;
    std::uint64_t reported = 0;
};

// copyfile() status callback: reports progress and aborts on cancel.
int copy_callback(int what, int stage, copyfile_state_t state, const char*, const char*, void* ctx) {
    auto& cs = *static_cast<CopyState*>(ctx);
    // Returning CONTINUE at an error stage would swallow the failure (a short copy reported as success).
    if (stage == COPYFILE_ERR || cs.cancel->cancelled()) return COPYFILE_QUIT;
    if (what == COPYFILE_COPY_DATA && stage == COPYFILE_PROGRESS) {
        off_t copied = 0;
        copyfile_state_get(state, COPYFILE_STATE_COPIED, &copied);
        const auto now = static_cast<std::uint64_t>(copied);
        if (*cs.progress && now > cs.reported) {
            (*cs.progress)(now - cs.reported);
            cs.reported = now;
        }
    }
    return COPYFILE_CONTINUE;
}

std::string temp_name() {
    static std::atomic<unsigned> counter{0};
    return ".qcpart-" + std::to_string(getpid()) + "-" + std::to_string(counter.fetch_add(1)) + ".tmp";
}

}  // namespace

std::error_code fast_copy_file(const fs::path& src, const fs::path& dst, const CopyProgress& progress,
                               const CancelToken& cancel, const CopyOptions& options) {
    if (cancel.cancelled()) return std::make_error_code(std::errc::operation_canceled);
    struct stat existing {};
    if (!options.overwrite && lstat(dst.c_str(), &existing) == 0) return std::make_error_code(std::errc::file_exists);

    // Everything is staged under a temporary name next to the destination and renamed at the end,
    // unless the caller stages already: then `dst` itself is written (cleared first: clonefile and
    // COPYFILE_EXCL refuse an existing target).
    const fs::path tmp = options.staged ? dst : dst.parent_path() / temp_name();
    if (options.staged) unlink(tmp.c_str());
    const auto fail = [&](int e) {
        unlink(tmp.c_str());
        return std::error_code(e, std::generic_category());
    };
    // clonefile() is an instant APFS copy-on-write clone; it fails (ENOTSUP/EXDEV) elsewhere.
    if (clonefile(src.c_str(), tmp.c_str(), 0) == 0) {
        if (progress) {
            struct stat st {};
            if (stat(src.c_str(), &st) == 0 && st.st_size > 0) progress(static_cast<std::uint64_t>(st.st_size));
        }
    } else {
        if (errno == ENOENT && access(src.c_str(), F_OK) != 0) return {errno, std::generic_category()};
        CopyState cs{&progress, &cancel};
        copyfile_state_t state = copyfile_state_alloc();
        copyfile_state_set(state, COPYFILE_STATE_STATUS_CB, reinterpret_cast<const void*>(&copy_callback));
        copyfile_state_set(state, COPYFILE_STATE_STATUS_CTX, &cs);
        const int rc = copyfile(src.c_str(), tmp.c_str(), state, COPYFILE_ALL | COPYFILE_EXCL);
        const int err = errno;
        copyfile_state_free(state);
        if (rc != 0) return fail(cancel.cancelled() ? ECANCELED : err);
    }
    if (cancel.cancelled()) return fail(ECANCELED);
    if (options.staged) return {};
    const int renamed = options.overwrite ? rename(tmp.c_str(), dst.c_str())
                                          : renamex_np(tmp.c_str(), dst.c_str(), RENAME_EXCL);  // no-replace rename
    return renamed == 0 ? std::error_code{} : fail(errno);
}

}  // namespace qc
