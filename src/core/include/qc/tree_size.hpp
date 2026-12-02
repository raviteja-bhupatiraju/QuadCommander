// Recursive size of files and folders. Symbolic links (and Windows junctions) count as items of
// size 0 and are never followed, so cycles and double counting cannot happen.
#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <vector>

#include "qc/cancel.hpp"
#include "qc/filesystem.hpp"

namespace qc {

// Running totals, readable from another thread while a measurement is in progress.
struct TreeTotals {
    std::atomic<std::uint64_t> bytes{0};
    std::atomic<std::uint64_t> files{0};
    std::atomic<std::uint64_t> dirs{0};  // folders below and including the measured roots
    std::atomic<bool> done{false};
};

// Adds every item under `roots` (the roots included) to `totals`; sets `done` at the end, also
// when cancelled. Unreadable folders are skipped.
void measure_tree(IFileSystem& fs, const std::vector<std::filesystem::path>& roots, TreeTotals& totals,
                  const CancelToken& cancel = {});

// Bytes of all files below `dir`.
std::uint64_t folder_size(IFileSystem& fs, const std::filesystem::path& dir, const CancelToken& cancel = {});

}  // namespace qc
