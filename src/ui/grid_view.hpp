// List / icon / thumbnail views: a custom virtual grid that paints only the visible cells and
// shares the pane's PaneModel (selection, sort, filter) with the details view.
#pragma once
#include "alive.hpp"
#include <wx/scrolwin.h>

#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

#include "qc/pane_model.hpp"
#include "view_context.hpp"

namespace qc::ui {

enum class ViewMode { Details, List, Icons, Thumbnails };

// Decoded thumbnails, capped by bytes. UI-thread access only (the decode runs on the pool).
class ThumbCache {
public:
    explicit ThumbCache(std::size_t capBytes = 64u << 20) : cap_(capBytes) {}
    const wxBitmap* find(const std::string& key);
    void put(const std::string& key, wxBitmap bmp);

private:
    struct Item { std::string key; wxBitmap bmp; std::size_t bytes; };
    std::list<Item> lru_;
    std::unordered_map<std::string, std::list<Item>::iterator> index_;
    std::size_t cap_, used_ = 0;
};

class GridView : public wxScrolled<wxWindow>, public PaneObserver {
public:
    GridView(wxWindow* parent, std::shared_ptr<PaneModel> model, ViewContext& ctx, ViewMode mode);
    ~GridView() override;

    void set_mode(ViewMode m);
    void set_icon_size(int px);
    int icon_size() const noexcept { return iconPx_; }
    void begin_rename() {}  // grid views rename through the details view's editor or F2 dialog
    std::optional<std::size_t> focused_row() const;
    void focus_row(std::size_t row);
    void activate_focused();

    std::function<void()> onGotFocus;
    std::function<void(const std::filesystem::path&)> onOpenInNewTab;
    std::function<void(const std::filesystem::path&)> onOpenFile;
    std::function<void(wxPoint, bool)> onContextMenu;
    std::function<void(const std::vector<std::filesystem::path>&, const std::filesystem::path&, bool)>
        onDropFiles;
    std::function<void(int)> onZoom;

    void on_rows_reset() override;
    void on_rows_appended(std::size_t) override { relayout(); }
    void on_selection_changed() override { Refresh(false); }

private:
    Alive alive_;
    struct Geometry { int cellW, cellH, cols; };
    Geometry geometry() const;
    void relayout();
    void paint();
    long hit(wxPoint p) const;
    wxRect cell_rect(std::size_t row) const;
    bool thumbable(std::size_t row) const;
    std::string thumb_key(std::size_t row, int px) const;
    void request_thumb(std::size_t row, const std::string& key, int px);
    void begin_drag();
    void on_mouse(wxMouseEvent& e);
    void on_key(wxKeyEvent& e);
    wxBitmap icon_for(std::size_t row, int px);
    const wxBitmap& badge_for(const Entry& e, int px);

    std::shared_ptr<PaneModel> model_;
    ViewContext& ctx_;
    ViewMode mode_;
    int iconPx_ = 96;
    long focus_ = -1;
    long anchor_ = -1;
    long pressRow_ = -1;  // row under a plain left press, until release or drag
    wxPoint pressAt_;
    std::string typeAhead_;
    wxLongLong typeAheadAt_ = 0;
    ThumbCache thumbs_;
    std::unordered_map<int, wxBitmap> artCache_;  // folder/file icons and overlay badges by kind and size
    // Keys the paint pass still wants; workers skip anything not in here (cancel on scroll-away).
    struct Wanted { std::mutex mu; std::unordered_set<std::string> keys; };
    std::shared_ptr<Wanted> wanted_ = std::make_shared<Wanted>();
    std::unordered_set<std::string> requested_;
};

}  // namespace qc::ui
