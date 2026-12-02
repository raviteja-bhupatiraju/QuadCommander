#include "qc/tree_size.hpp"

#include "qc/path_util.hpp"

namespace qc {
namespace fs = std::filesystem;

namespace {
bool descend(std::uint32_t flags) { return (flags & kDir) && !(flags & kSymlink); }
}  // namespace

void measure_tree(IFileSystem& fsys, const std::vector<fs::path>& roots, TreeTotals& totals,
                  const CancelToken& cancel) {
    std::vector<fs::path> stack;
    for (const auto& p : roots) {
        const auto st = fsys.stat(p);
        if (!st) {
            continue;
        }
        if (descend(st->flags)) {
            stack.push_back(p);
            ++totals.dirs;
        } else {
            totals.bytes += st->is_symlink() ? 0 : static_cast<std::uint64_t>(st->size);
            ++totals.files;
        }
    }
    StringInterner interner;
    while (!stack.empty() && !cancel.cancelled()) {
        const auto dir = std::move(stack.back());
        stack.pop_back();
        (void)fsys.list(dir, interner, [&](EntryBatch&& b) {
            for (const auto& e : b.entries) {
                if (descend(e.flags)) {
                    ++totals.dirs;
                    stack.push_back(dir / from_utf8(std::string_view(b.names).substr(e.nameOff, e.nameLen)));
                } else {
                    totals.bytes += (e.flags & kSymlink) ? 0 : static_cast<std::uint64_t>(e.size);
                    ++totals.files;
                }
            }
        }, cancel, 4096);
    }
    totals.done = true;
}

std::uint64_t folder_size(IFileSystem& fsys, const fs::path& dir, const CancelToken& cancel) {
    TreeTotals t;
    measure_tree(fsys, {dir}, t, cancel);
    return t.bytes;
}

}  // namespace qc
