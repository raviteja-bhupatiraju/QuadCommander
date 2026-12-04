// Asynchronous directory listing with generation tokens so stale results are dropped.
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <system_error>

#include "qc/cancel.hpp"
#include "qc/entry.hpp"
#include "qc/filesystem.hpp"
#include "qc/thread_pool.hpp"

namespace qc {

// IFileSystem::list reports a read error after rows were already delivered as an error in this
// category (value = the OS error): the rows are kept, the listing is just incomplete.
const std::error_category& partial_listing_category() noexcept;
inline std::error_code partial_listing_error(int osError) {
    return {osError, partial_listing_category()};
}
inline bool is_partial_listing(std::error_code ec) noexcept { return ec.category() == partial_listing_category(); }

struct ListRequest {
    std::filesystem::path dir;
    std::uint64_t generation = 0;
    CancelToken cancel;
    std::size_t batchSize = 2000;
};

// Callbacks run on a pool thread; the UI adapter marshals them and compares `generation`
// with the pane's current one before applying.
struct ListCallbacks {
    std::function<void(std::uint64_t generation, EntryBatch&&)> onBatch;
    std::function<void(std::uint64_t generation, std::error_code)> onDone;
};

void list_async(ThreadPool& pool, std::shared_ptr<IFileSystem> fs,
                std::shared_ptr<StringInterner> interner, ListRequest req, ListCallbacks cb);

}  // namespace qc
