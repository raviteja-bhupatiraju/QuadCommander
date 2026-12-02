// Sorted + filtered row order over a DirListing. Pure; safe to run on a worker if the
// listing is not mutated meanwhile (the pane model hands workers an immutable snapshot).
#pragma once
#include <cstdint>
#include <vector>

#include "qc/cancel.hpp"
#include "qc/entry.hpp"
#include "qc/filter.hpp"

namespace qc {

enum class SortKey { Name, Size, Type, Modified, Created, Extension };

struct SortSpec {
    SortKey key = SortKey::Name;
    bool ascending = true;
    bool foldersFirst = true;
    bool caseSensitive = false;  // platform default: true on Linux, false on Windows/macOS
};

using View = std::vector<std::uint32_t>;  // indices into the DirListing, in display order

struct ViewOptions {
    SortSpec sort;
    bool showHidden = false;
    bool showSystem = false;
};

// Returns an empty view if cancelled.
View build_view(const DirListing& list, const ViewOptions& opts, const Filter& filter,
                const CancelToken& cancel = {});

// Re-sorts an existing view in place.
void sort_view(const DirListing& list, View& view, const SortSpec& spec);

}  // namespace qc
