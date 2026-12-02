// Recursive search by name, size, date and (optionally) content. Streams hits in batches;
// cancellable. Symlinked directories are never followed, so cycles cannot occur.
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "qc/cancel.hpp"
#include "qc/filesystem.hpp"
#include "qc/filter.hpp"

namespace qc {

struct SearchSpec {
    std::filesystem::path root;
    Filter name;                       // empty = any name
    std::optional<std::int64_t> minSize, maxSize;          // bytes
    std::optional<std::int64_t> modifiedAfter, modifiedBefore;  // µs since epoch
    std::string content;               // empty = do not search content
    bool contentCaseSensitive = false;
    bool includeHidden = true;
    bool includeDirs = true;
    std::size_t maxResults = 100000;
};

struct SearchHit {
    std::filesystem::path path;
    std::int64_t size = 0;
    std::int64_t mtime = 0;
    bool isDir = false;
};

struct SearchSummary {
    std::size_t visited = 0;
    std::size_t hits = 0;
    std::size_t errors = 0;  // directories that could not be read
    bool truncated = false;
    bool cancelled = false;
};

using HitSink = std::function<void(std::vector<SearchHit>&&)>;

// Synchronous; run it on a pool thread. `sink` receives batches of ~256 hits.
SearchSummary run_search(IFileSystem& fs, const SearchSpec& spec, const CancelToken& cancel,
                         const HitSink& sink);

// True if the file contains `needle` (binary-safe, chunked; stops early when cancelled).
bool file_contains(const std::filesystem::path& file, const std::string& needle,
                   bool caseSensitive, const CancelToken& cancel);

}  // namespace qc
