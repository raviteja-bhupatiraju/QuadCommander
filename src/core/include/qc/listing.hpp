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
