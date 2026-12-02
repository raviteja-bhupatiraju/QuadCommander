// How one folder view looks (mode, sort, columns) and its single-line text encoding, shared by
// settings (per-folder memory) and the session (per-tab view).
#pragma once
#include <list>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "qc/filter.hpp"
#include "qc/view.hpp"

namespace qc {

enum class ViewMode { Details, List, Icons, Tiles, Thumbnails };

std::string_view to_string(ViewMode m);
std::string_view to_string(SortKey k);
std::string_view to_string(FilterMode m);
std::optional<ViewMode> parse_view_mode(std::string_view s);
std::optional<SortKey> parse_sort_key(std::string_view s);
std::optional<FilterMode> parse_filter_mode(std::string_view s);

struct ColumnSpec {
    std::string id;  // "name", "size", "modified", ...
    int width = 100;
    bool visible = true;
    bool operator==(const ColumnSpec&) const = default;
};

std::vector<ColumnSpec> default_columns();

struct ViewPrefs {
    ViewMode mode = ViewMode::Details;
    SortSpec sort;
    bool showHidden = false;
    std::vector<ColumnSpec> columns = default_columns();
    bool operator==(const ViewPrefs&) const;
};

// "mode=details;sort=name;asc=1;folders=1;case=0;hidden=0;cols=name:240:1,size:80:1"
std::string encode_view_prefs(const ViewPrefs& p);
// Lenient: unknown/bad parts keep their defaults; `ok` (if given) is false when something was bad.
ViewPrefs decode_view_prefs(std::string_view text, bool* ok = nullptr);

// Size-capped LRU map folder path (UTF-8, generic form) -> ViewPrefs.
class FolderViewMemory {
public:
    FolderViewMemory() = default;
    explicit FolderViewMemory(std::size_t capacity) : capacity_(capacity) {}
    // The index holds iterators into `items_`, so copies must rebuild it.
    FolderViewMemory(const FolderViewMemory& o) : capacity_(o.capacity_), items_(o.items_) { reindex(); }
    FolderViewMemory& operator=(const FolderViewMemory& o) {
        if (this != &o) {
            capacity_ = o.capacity_;
            items_ = o.items_;
            reindex();
        }
        return *this;
    }
    FolderViewMemory(FolderViewMemory&&) noexcept = default;
    FolderViewMemory& operator=(FolderViewMemory&&) noexcept = default;

    void put(const std::string& folder, const ViewPrefs& prefs);   // becomes most recent
    std::optional<ViewPrefs> get(const std::string& folder);       // marks it most recent
    bool erase(const std::string& folder);
    std::size_t size() const noexcept { return items_.size(); }
    std::size_t capacity() const noexcept { return capacity_; }
    void set_capacity(std::size_t n);
    // Least recent first, so re-inserting in this order restores the recency order.
    std::vector<std::pair<std::string, ViewPrefs>> entries() const;
    bool operator==(const FolderViewMemory& o) const;

private:
    using Item = std::pair<std::string, ViewPrefs>;
    void trim();
    void reindex();

    std::size_t capacity_ = 500;
    std::list<Item> items_;  // front = most recent
    std::unordered_map<std::string, std::list<Item>::iterator> index_;
};

}  // namespace qc
