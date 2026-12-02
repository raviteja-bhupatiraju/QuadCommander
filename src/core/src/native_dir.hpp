// OS-native directory enumeration and stat for RealFs. One system call per entry on POSIX
// (statx/fstatat relative to the open directory), none on Windows (FindFirstFileExW carries
// attributes, size and times). Fills creation time and Windows hidden/system attributes,
// which std::filesystem cannot provide.
#pragma once
#include <cstddef>
#include <expected>
#include <filesystem>
#include <system_error>

#include "qc/cancel.hpp"
#include "qc/entry.hpp"
#include "qc/filesystem.hpp"

namespace qc::detail {

// Streams the entries of `dir` (never "." or ".."). The first batch is flushed after at most
// `firstBatch` entries, later ones after `batchSize`. Fails only if the directory cannot be opened.
std::error_code list_native(const std::filesystem::path& dir, StringInterner& interner,
                            const BatchSink& sink, const CancelToken& cancel, std::size_t batchSize,
                            std::size_t firstBatch);

// FileStat of `p` itself (a symlink is reported as a symlink; size/times/type flags describe its
// target unless the link is broken).
std::expected<FileStat, std::error_code> stat_native(const std::filesystem::path& p);

}  // namespace qc::detail
