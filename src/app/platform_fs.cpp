#include "platform_fs.hpp"
#include "wx_all.hpp"

namespace qc::app {

std::error_code PlatformFs::copy_file_data(const std::filesystem::path& src, const std::filesystem::path& dst,
                                           const ByteProgress& progress, const CancelToken& cancel) {
    CopyOptions opts;
    opts.overwrite = true;  // the job already resolved conflicts; the target may be a stale partial
    opts.staged = true;     // the job copies into a temporary name and renames it into place
    const auto ec = platform_->fast_copy_file(src, dst, progress, cancel, opts);
    if (ec == std::errc::function_not_supported) {
        return inner().copy_file_data(src, dst, progress, cancel);  // portable fallback
    }
    return ec;
}

}  // namespace qc::app
