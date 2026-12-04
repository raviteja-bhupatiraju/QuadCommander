// Shared icon index for all list views. A generic icon is shown immediately; the real
// per-extension icon is resolved later in small idle slices and the views repaint.
// Compromise (see docs/DECISIONS.md): wxMimeTypesManager is not thread-safe, so extension
// lookups run on the UI thread, a couple per idle round, capped in total.
#pragma once
#include <wx/imaglist.h>
#include <wx/window.h>

#include <deque>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace qc::ui {

class IconCache {
public:
    enum Generic { Folder = 0, File = 1, Link = 2, Executable = 3, Up = 4 };

    explicit IconCache(wxWindow* anyWindow);  // used for DIP scaling
    wxImageList* list() { return &list_; }
    int size_px() const noexcept { return sizePx_; }

    // Index for an extension now (generic until resolved); schedules a lookup if unknown.
    int index_for_ext(std::string_view ext);
    // Resolves up to `budget` pending extensions. Returns true if any icon was added.
    bool process_pending(int budget);
    bool has_pending() const { return !pending_.empty(); }
    void set_enabled(bool on) { enabled_ = on; }

private:
    int add_bitmap(const wxBitmap& bmp);
    wxImageList list_;
    int sizePx_;
    bool enabled_ = true;
    struct ExtHash {
        using is_transparent = void;
        std::size_t operator()(std::string_view s) const noexcept { return std::hash<std::string_view>{}(s); }
    };
    std::unordered_map<std::string, int, ExtHash, std::equal_to<>> byExt_;  // looked up by view: no per-row string
    std::deque<std::string> pending_;
    static constexpr std::size_t kMaxExtIcons = 400;
};

}  // namespace qc::ui
