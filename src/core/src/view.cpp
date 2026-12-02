#include "qc/view.hpp"

#include <algorithm>

#include "qc/natural.hpp"

namespace qc {
namespace {

template <class T>
int three_way(const T& a, const T& b) {
    return a < b ? -1 : (b < a ? 1 : 0);
}

int compare_by_key(const DirListing& l, const Entry& a, const Entry& b, const SortSpec& s) {
    switch (s.key) {
    case SortKey::Name:
        return natural_compare(l.name(a), l.name(b), s.caseSensitive);
    case SortKey::Size:
        return three_way(a.size, b.size);
    case SortKey::Modified:
        return three_way(a.mtime, b.mtime);
    case SortKey::Created:
        return three_way(a.ctime, b.ctime);
    case SortKey::Type:
    case SortKey::Extension:
        return natural_compare(l.ext(a), l.ext(b), false);
    }
    return 0;
}

}  // namespace

void sort_view(const DirListing& list, View& view, const SortSpec& spec) {
    std::stable_sort(view.begin(), view.end(), [&](std::uint32_t ia, std::uint32_t ib) {
        const Entry& a = list[ia];
        const Entry& b = list[ib];
        if (spec.foldersFirst && a.is_dir() != b.is_dir()) {
            return a.is_dir();  // folders stay on top regardless of direction
        }
        int c = compare_by_key(list, a, b, spec);
        if (!spec.ascending) {
            c = -c;
        }
        if (c == 0 && spec.key != SortKey::Name) {
            return natural_compare(list.name(a), list.name(b), spec.caseSensitive) < 0;
        }
        return c < 0;
    });
}

View build_view(const DirListing& list, const ViewOptions& opts, const Filter& filter,
                const CancelToken& cancel) {
    View view;
    view.reserve(list.size());
    for (std::size_t i = 0; i < list.size(); ++i) {
        if ((i & 0x3FFF) == 0 && cancel.cancelled()) {
            return {};
        }
        const Entry& e = list[i];
        if (!opts.showHidden && (e.flags & kHidden)) {
            continue;
        }
        if (!opts.showSystem && (e.flags & kSystem)) {
            continue;
        }
        if (filter.active() && !filter.matches(list.name(e))) {
            continue;
        }
        view.push_back(static_cast<std::uint32_t>(i));
    }
    if (cancel.cancelled()) {
        return {};
    }
    sort_view(list, view, opts.sort);
    return view;
}

}  // namespace qc
