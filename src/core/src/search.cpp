#include "qc/search.hpp"

#include <algorithm>
#include <fstream>

#include "qc/listing.hpp"
#include "qc/path_util.hpp"

namespace qc {
namespace fs = std::filesystem;

namespace {
char fold(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool matches_attrs(const SearchSpec& s, const Entry& e) {
    if (!e.is_dir()) {
        if (s.minSize && e.size < *s.minSize) { return false; }
        if (s.maxSize && e.size > *s.maxSize) { return false; }
    }
    if (s.modifiedAfter && e.mtime < *s.modifiedAfter) { return false; }
    if (s.modifiedBefore && e.mtime > *s.modifiedBefore) { return false; }
    return true;
}
}  // namespace

bool file_contains(const fs::path& file, const std::string& needle, bool caseSensitive,
                   const CancelToken& cancel) {
    if (needle.empty()) {
        return true;
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return false;
    }
    const std::string pat = [&] {
        std::string p = needle;
        if (!caseSensitive) {
            std::ranges::transform(p, p.begin(), fold);
        }
        return p;
    }();
    constexpr std::size_t kChunk = 1 << 16;
    std::string buf;
    std::string carry;  // tail of the previous chunk so matches across chunk borders are found
    std::vector<char> raw(kChunk);
    while (in && !cancel.cancelled()) {
        in.read(raw.data(), static_cast<std::streamsize>(kChunk));
        const auto got = static_cast<std::size_t>(in.gcount());
        if (got == 0) {
            break;
        }
        buf = carry;
        buf.append(raw.data(), got);
        if (!caseSensitive) {
            std::ranges::transform(buf, buf.begin(), fold);
        }
        if (buf.find(pat) != std::string::npos) {
            return true;
        }
        carry = buf.size() >= pat.size() ? buf.substr(buf.size() - (pat.size() - 1)) : buf;
    }
    return false;
}

SearchSummary run_search(IFileSystem& fsys, const SearchSpec& spec, const CancelToken& cancel,
                         const HitSink& sink) {
    SearchSummary sum;
    std::vector<SearchHit> batch;
    const auto flush = [&] {
        if (!batch.empty()) {
            sink(std::move(batch));
            batch = {};
        }
    };
    std::vector<fs::path> pending{spec.root};
    StringInterner interner;
    while (!pending.empty() && !cancel.cancelled() && !sum.truncated) {
        const auto dir = pending.back();
        pending.pop_back();
        DirListing listing(std::make_shared<StringInterner>());
        const auto ec = fsys.list(dir, interner, [&](EntryBatch&& b) { listing.append(std::move(b)); },
                                  cancel, 4096);
        if (ec && !cancel.cancelled()) {
            ++sum.errors;
            if (!is_partial_listing(ec)) continue;
        }
        for (std::size_t i = 0; i < listing.size() && !cancel.cancelled(); ++i) {
            const Entry& e = listing[i];
            ++sum.visited;
            if (!spec.includeHidden && (e.flags & kHidden)) {
                continue;
            }
            const auto name = listing.name(i);
            const auto path = dir / from_utf8(name);
            if (e.is_dir() && !(e.flags & kSymlink)) {
                pending.push_back(path);  // symlinks to directories are reported but not entered
            }
            if (e.is_dir() && !spec.includeDirs) {
                continue;
            }
            if (!spec.name.matches(name) || !matches_attrs(spec, e)) {
                continue;
            }
            if (!spec.content.empty() &&
                (e.is_dir() || !file_contains(path, spec.content, spec.contentCaseSensitive, cancel))) {
                continue;
            }
            batch.push_back({path, e.size, e.mtime, e.is_dir()});
            if (++sum.hits >= spec.maxResults) {
                sum.truncated = true;
                break;
            }
            if (batch.size() >= 256) {
                flush();
            }
        }
    }
    flush();
    sum.cancelled = cancel.cancelled();
    return sum;
}

}  // namespace qc
