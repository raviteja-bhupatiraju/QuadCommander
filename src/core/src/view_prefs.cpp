#include "qc/view_prefs.hpp"

#include <algorithm>
#include <array>

#include "qc/text_codec.hpp"

namespace qc {
namespace {
constexpr std::string_view kSpecial = ";=,:";

template <class E, std::size_t N>
std::optional<E> parse_enum(const std::array<std::string_view, N>& names, std::string_view s) {
    const auto it = std::ranges::find(names, to_lower_ascii(trim(s)));
    return it == names.end() ? std::nullopt : std::optional<E>(static_cast<E>(it - names.begin()));
}

constexpr std::array<std::string_view, 5> kViewModes{"details", "list", "icons", "tiles", "thumbnails"};
constexpr std::array<std::string_view, 6> kSortKeys{"name", "size", "type", "modified", "created", "extension"};
constexpr std::array<std::string_view, 3> kFilterModes{"substring", "wildcard", "regex"};
}  // namespace

std::string_view to_string(ViewMode m) { return kViewModes[static_cast<std::size_t>(m)]; }
std::string_view to_string(SortKey k) { return kSortKeys[static_cast<std::size_t>(k)]; }
std::string_view to_string(FilterMode m) { return kFilterModes[static_cast<std::size_t>(m)]; }
std::optional<ViewMode> parse_view_mode(std::string_view s) { return parse_enum<ViewMode>(kViewModes, s); }
std::optional<SortKey> parse_sort_key(std::string_view s) { return parse_enum<SortKey>(kSortKeys, s); }
std::optional<FilterMode> parse_filter_mode(std::string_view s) { return parse_enum<FilterMode>(kFilterModes, s); }

std::vector<ColumnSpec> default_columns() {
    return {{"name", 260, true}, {"size", 90, true}, {"type", 110, true}, {"modified", 150, true}, {"created", 150, false}};
}

bool ViewPrefs::operator==(const ViewPrefs& o) const {
    return mode == o.mode && sort.key == o.sort.key && sort.ascending == o.sort.ascending &&
           sort.foldersFirst == o.sort.foldersFirst && sort.caseSensitive == o.sort.caseSensitive &&
           showHidden == o.showHidden && columns == o.columns;
}

std::string encode_view_prefs(const ViewPrefs& p) {
    std::string cols;
    for (const auto& c : p.columns) {
        cols += (cols.empty() ? "" : ",") + escape_field(c.id, kSpecial) + ":" + std::to_string(c.width) + ":" +
                (c.visible ? "1" : "0");
    }
    return "mode=" + std::string(to_string(p.mode)) + ";sort=" + std::string(to_string(p.sort.key)) +
           ";asc=" + (p.sort.ascending ? "1" : "0") + ";folders=" + (p.sort.foldersFirst ? "1" : "0") +
           ";case=" + (p.sort.caseSensitive ? "1" : "0") + ";hidden=" + (p.showHidden ? "1" : "0") + ";cols=" + cols;
}

ViewPrefs decode_view_prefs(std::string_view text, bool* ok) {
    ViewPrefs p;
    bool good = true;
    const auto assign = [&](auto parsed, auto& dst) {
        if (parsed) {
            dst = *parsed;
        } else {
            good = false;
        }
    };
    const auto flag = [&](std::string_view v, bool& dst) { assign(parse_bool(v), dst); };
    for (const auto field : split_escaped(text, ';')) {
        const auto eq = field.find('=');
        if (eq == std::string_view::npos) {
            good = good && trim(field).empty();
            continue;
        }
        const auto key = trim(field.substr(0, eq));
        const auto value = field.substr(eq + 1);
        if (key == "mode") {
            assign(parse_view_mode(value), p.mode);
        } else if (key == "sort") {
            assign(parse_sort_key(value), p.sort.key);
        } else if (key == "asc") {
            flag(value, p.sort.ascending);
        } else if (key == "folders") {
            flag(value, p.sort.foldersFirst);
        } else if (key == "case") {
            flag(value, p.sort.caseSensitive);
        } else if (key == "hidden") {
            flag(value, p.showHidden);
        } else if (key == "cols") {
            std::vector<ColumnSpec> cols;
            for (const auto col : split_escaped(value, ',')) {
                const auto parts = split_escaped(col, ':');
                const auto width = parts.size() == 3 ? parse_int(parts[1]) : std::nullopt;
                const auto vis = parts.size() == 3 ? parse_bool(parts[2]) : std::nullopt;
                if (!width || !vis || *width < 0 || *width > 10000 || unescape_field(parts[0]).empty()) {
                    good = false;
                    continue;
                }
                cols.push_back({unescape_field(parts[0]), static_cast<int>(*width), *vis});
            }
            if (!cols.empty()) {
                p.columns = std::move(cols);
            }
        }
    }
    if (ok) {
        *ok = good;
    }
    return p;
}

void FolderViewMemory::put(const std::string& folder, const ViewPrefs& prefs) {
    erase(folder);
    items_.emplace_front(folder, prefs);
    index_[folder] = items_.begin();
    trim();
}

std::optional<ViewPrefs> FolderViewMemory::get(const std::string& folder) {
    const auto it = index_.find(folder);
    if (it == index_.end()) {
        return std::nullopt;
    }
    items_.splice(items_.begin(), items_, it->second);
    return it->second->second;
}

bool FolderViewMemory::erase(const std::string& folder) {
    const auto it = index_.find(folder);
    if (it == index_.end()) {
        return false;
    }
    items_.erase(it->second);
    index_.erase(it);
    return true;
}

void FolderViewMemory::set_capacity(std::size_t n) {
    capacity_ = n;
    trim();
}

void FolderViewMemory::reindex() {
    index_.clear();
    for (auto it = items_.begin(); it != items_.end(); ++it) {
        index_[it->first] = it;
    }
}

void FolderViewMemory::trim() {
    while (items_.size() > capacity_) {
        index_.erase(items_.back().first);
        items_.pop_back();
    }
}

std::vector<std::pair<std::string, ViewPrefs>> FolderViewMemory::entries() const {
    return {items_.rbegin(), items_.rend()};
}

bool FolderViewMemory::operator==(const FolderViewMemory& o) const {
    return capacity_ == o.capacity_ && std::ranges::equal(items_, o.items_);
}

}  // namespace qc
