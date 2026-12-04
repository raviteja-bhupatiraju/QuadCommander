#include "qc/listing.hpp"

namespace qc {
namespace {
struct PartialListingCategory final : std::error_category {
    const char* name() const noexcept override { return "partial listing"; }
    std::string message(int osError) const override {
        return std::generic_category().message(osError);
    }
};
}  // namespace

const std::error_category& partial_listing_category() noexcept {
    static const PartialListingCategory c;
    return c;
}

void list_async(ThreadPool& pool, std::shared_ptr<IFileSystem> fs,
                std::shared_ptr<StringInterner> interner, ListRequest req, ListCallbacks cb) {
    pool.submit([fs = std::move(fs), interner = std::move(interner), req = std::move(req),
                 cb = std::move(cb)] {
        const auto sink = [&](EntryBatch&& b) {
            if (!req.cancel.cancelled() && cb.onBatch) {
                cb.onBatch(req.generation, std::move(b));
            }
        };
        std::error_code ec = fs->list(req.dir, *interner, sink, req.cancel, req.batchSize);
        if (cb.onDone) {
            cb.onDone(req.generation, req.cancel.cancelled()
                                          ? std::make_error_code(std::errc::operation_canceled)
                                          : ec);
        }
    });
}

}  // namespace qc
