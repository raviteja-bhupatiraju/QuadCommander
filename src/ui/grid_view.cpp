#include "perf.hpp"
#include "grid_view.hpp"
#include "wx_all.hpp"

#include <wx/artprov.h>
#include <wx/dcbuffer.h>
#include <wx/dnd.h>
#include <wx/image.h>
#include <wx/utils.h>

#include <algorithm>
#include <cstdlib>

#include "drop_util.hpp"
#include "format.hpp"
#include "icons.hpp"
#include "qc/path_util.hpp"

namespace qc::ui {
namespace fs = std::filesystem;

const wxBitmap* ThumbCache::find(const std::string& key) {
    const auto it = index_.find(key);
    if (it == index_.end()) {
        return nullptr;
    }
    lru_.splice(lru_.begin(), lru_, it->second);
    return &lru_.front().bmp;
}

void ThumbCache::put(const std::string& key, wxBitmap bmp) {
    const std::size_t bytes = static_cast<std::size_t>(bmp.GetWidth()) * static_cast<std::size_t>(bmp.GetHeight()) * 4;
    lru_.push_front({key, std::move(bmp), bytes});
    index_[key] = lru_.begin();
    used_ += bytes;
    while (used_ > cap_ && lru_.size() > 1) {  // evict least recently used until under the cap
        used_ -= lru_.back().bytes;
        index_.erase(lru_.back().key);
        lru_.pop_back();
    }
}

namespace {
bool is_image_ext(std::string_view e) {
    static const char* exts[] = {"png", "jpg", "jpeg", "gif", "bmp", "tif", "tiff", "ico", "xpm", "tga", "pcx"};
    return std::ranges::any_of(exts, [&](const char* x) { return e == x; });
}
}  // namespace

GridView::GridView(wxWindow* parent, std::shared_ptr<PaneModel> model, ViewContext& ctx, ViewMode mode)
    : wxScrolled<wxWindow>(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                           wxVSCROLL | wxWANTS_CHARS | wxBORDER_NONE),
      model_(std::move(model)), ctx_(ctx), mode_(mode) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetScrollRate(0, 10);
    model_->add_observer(this);
    Bind(wxEVT_PAINT, [this](wxPaintEvent&) { paint(); });
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { relayout(); e.Skip(); });
    for (auto ev : {wxEVT_LEFT_DOWN, wxEVT_LEFT_DCLICK, wxEVT_MIDDLE_DOWN, wxEVT_MOUSEWHEEL,
                    wxEVT_RIGHT_DOWN, wxEVT_AUX1_DOWN, wxEVT_AUX2_DOWN, wxEVT_LEFT_UP, wxEVT_MOTION}) {
        Bind(ev, &GridView::on_mouse, this);
    }
    Bind(wxEVT_CHAR_HOOK, &GridView::on_key, this);
    Bind(wxEVT_SYS_COLOUR_CHANGED, [this](wxSysColourChangedEvent& e) {
        artCache_.clear();  // icon ink and badge colours follow the theme
        Refresh(false);
        e.Skip();
    });
    Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) {
        if (onGotFocus) {
            onGotFocus();
        }
        Refresh(false);
        e.Skip();
    });
    Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(false); e.Skip(); });
    Bind(wxEVT_CONTEXT_MENU, [this](wxContextMenuEvent& e) {
        auto pos = e.GetPosition();
        if (pos == wxDefaultPosition) {  // keyboard: at the focused item
            const auto f = focused_row();
            pos = ClientToScreen(f ? CalcScrolledPosition(cell_rect(*f).GetTopLeft()) + wxPoint(20, 20) : wxPoint(20, 20));
        }
        if (onContextMenu) {
            onContextMenu(pos, hit(CalcUnscrolledPosition(ScreenToClient(pos))) >= 0);
        }
    });
    class Drop : public wxFileDropTarget {
    public:
        explicit Drop(GridView& v) : v_(v) {}
        bool OnDropFiles(wxCoord x, wxCoord y, const wxArrayString& names) override {
            std::vector<fs::path> paths;
            for (const auto& n : names) {
                paths.push_back(qc::from_utf8(utf8_from_wx(n)));
            }
            auto target = v_.model_->path();
            const long row = v_.hit(v_.CalcUnscrolledPosition(wxPoint(x, y)));
            if (row >= 0 && v_.model_->entry(static_cast<std::size_t>(row)).is_dir()) {
                target = v_.model_->path_of(static_cast<std::size_t>(row));
            }
            if (v_.onDropFiles) {
                v_.onDropFiles(paths, target, drop_is_move());
            }
            return true;
        }
        wxDragResult OnDragOver(wxCoord, wxCoord, wxDragResult def) override { return drop_effect(def); }
    private:
        GridView& v_;
    };
    SetDropTarget(new Drop(*this));
    on_rows_reset();  // start from the model's current rows and focus
}

GridView::~GridView() { model_->remove_observer(this); }

void GridView::set_mode(ViewMode m) {
    mode_ = m;
    relayout();
}

void GridView::set_icon_size(int px) {
    iconPx_ = std::clamp(px, 32, 256);
    artCache_.clear();
    relayout();
}

GridView::Geometry GridView::geometry() const {
    const int w = std::max(GetClientSize().x, 50);
    int cw, ch;
    switch (mode_) {
    case ViewMode::List: cw = FromDIP(230); ch = FromDIP(22); break;
    case ViewMode::Icons: cw = FromDIP(iconPx_ + 40); ch = FromDIP(iconPx_ + 44); break;
    default: cw = FromDIP(iconPx_ + 24); ch = FromDIP(iconPx_ + 40); break;
    }
    return {cw, ch, std::max(1, w / cw)};
}

void GridView::relayout() {
    const auto g = geometry();
    const int rows = static_cast<int>((model_->row_count() + static_cast<std::size_t>(g.cols) - 1) /
                                      static_cast<std::size_t>(g.cols));
    SetVirtualSize(g.cellW * g.cols, rows * g.cellH);
    Refresh(false);
}

wxRect GridView::cell_rect(std::size_t row) const {
    const auto g = geometry();
    const int r = static_cast<int>(row) / g.cols, c = static_cast<int>(row) % g.cols;
    return {c * g.cellW, r * g.cellH, g.cellW, g.cellH};
}

long GridView::hit(wxPoint p) const {  // p in unscrolled coordinates
    const auto g = geometry();
    if (p.x < 0 || p.y < 0 || p.x >= g.cellW * g.cols) {
        return -1;
    }
    const long idx = static_cast<long>(p.y / g.cellH) * g.cols + p.x / g.cellW;
    return idx >= 0 && static_cast<std::size_t>(idx) < model_->row_count() ? idx : -1;
}

void GridView::on_rows_reset() {
    focus_ = std::min<long>(focus_, static_cast<long>(model_->row_count()) - 1);
    if (const auto& want = model_->focus_name(); !want.empty()) {
        if (const auto r = model_->row_of(want)) {
            focus_ = static_cast<long>(*r);
        }
    }
    relayout();
}

std::optional<std::size_t> GridView::focused_row() const {
    return focus_ >= 0 && static_cast<std::size_t>(focus_) < model_->row_count()
               ? std::optional<std::size_t>(static_cast<std::size_t>(focus_)) : std::nullopt;
}

void GridView::focus_row(std::size_t row) {
    if (row >= model_->row_count()) {
        return;
    }
    focus_ = static_cast<long>(row);
    model_->set_focus_name(std::string(model_->name(row)));
    const auto r = cell_rect(row);
    int x, y;
    GetViewStart(&x, &y);
    int ppx, ppy;
    GetScrollPixelsPerUnit(&ppx, &ppy);
    const int top = y * ppy;
    if (r.y < top) {
        Scroll(-1, r.y / ppy);
    } else if (r.GetBottom() > top + GetClientSize().y) {
        Scroll(-1, (r.GetBottom() - GetClientSize().y) / ppy + 1);
    }
    Refresh(false);
}

void GridView::activate_focused() {
    if (const auto r = focused_row()) {
        if (model_->entry(*r).is_dir()) {
            model_->navigate(model_->path_of(*r));
        } else if (onOpenFile) {
            onOpenFile(model_->path_of(*r));
        }
    }
}

wxBitmap GridView::icon_for(std::size_t row, int px) {
    const Entry& e = model_->entry(row);
    const int key = (e.is_dir() ? 1 : 0) * 1000 + px;
    if (const auto it = artCache_.find(key); it != artCache_.end()) {
        return it->second;
    }
    const auto bmp = icon_bitmap(e.is_dir() ? "folder" : "file", px);
    artCache_[key] = bmp;
    return bmp;
}

// Link or executable marker for the cell's icon (links win, as in the other views); null bitmap when neither applies.
const wxBitmap& GridView::badge_for(const Entry& e, int px) {
    static const wxBitmap none;
    const int kind = e.flags & kSymlink ? 1 : e.flags & kExecutable && !e.is_dir() ? 2 : 0;
    if (kind == 0) {
        return none;
    }
    const int size = std::max(12, px * 2 / 5);
    const int key = kind * 4096 + size;
    if (const auto it = artCache_.find(key); it != artCache_.end()) {
        return it->second;
    }
    return artCache_[key] = icon_bitmap(kind == 1 ? "badge-link" : "badge-exec", size);
}

bool GridView::thumbable(std::size_t row) const { return !model_->entry(row).is_dir() && is_image_ext(model_->ext(row)); }

std::string GridView::thumb_key(std::size_t row, int px) const {
    return qc::to_utf8(model_->path_of(row)) + '|' + std::to_string(model_->entry(row).mtime) + '|' + std::to_string(px);
}

// `requested_` holds the keys being decoded and those that failed (not retried); a decoded thumbnail lives in
// the cache, so one evicted from it, or skipped by a worker after scrolling away, is requested again when seen.
void GridView::request_thumb(std::size_t row, const std::string& key, int px) {
    {
        std::lock_guard lock(wanted_->mu);
        wanted_->keys.insert(key);
    }
    if (!requested_.insert(key).second) {
        return;
    }
    const auto path = qc::to_utf8(model_->path_of(row));
    const auto wanted = wanted_;
    const auto post = ctx_.post;
    const auto weak = alive_.token();
    ctx_.pool->submit([=, this] {
        {
            std::lock_guard lock(wanted->mu);
            if (!wanted->keys.contains(key)) {  // scrolled out of view before a worker got to it
                post([=, this] { if (!weak.expired()) { requested_.erase(key); } });
                return;
            }
        }
        wxImage img;
        {
            wxLogNull quiet;  // corrupt images must not pop up dialogs
            if (!img.LoadFile(wx_from_utf8(path)) || !img.IsOk()) {
                return;
            }
        }
        const double s = std::min(1.0, static_cast<double>(px) / std::max(img.GetWidth(), img.GetHeight()));
        img.Rescale(std::max(1, static_cast<int>(img.GetWidth() * s)),
                    std::max(1, static_cast<int>(img.GetHeight() * s)), wxIMAGE_QUALITY_BILINEAR);
        // The image crosses threads as plain bytes: a wxImage's reference count is not atomic.
        post([=, this, raw = std::make_shared<RawImage>(RawImage::from(img))] {
            if (weak.expired() || !raw->ok()) {
                return;
            }
            requested_.erase(key);
            thumbs_.put(key, wxBitmap(raw->to_image()));
            Refresh(false);
        });
    });
}

void GridView::paint() {
    perf::Scope perfScope("grid.paint");
    wxAutoBufferedPaintDC dc(this);
    DoPrepareDC(dc);
    dc.SetBackground(wxBrush(wxSystemSettings::GetColour(wxSYS_COLOUR_LISTBOX)));
    dc.Clear();
    const auto g = geometry();
    int vx, vy;
    GetViewStart(&vx, &vy);
    int ppx, ppy;
    GetScrollPixelsPerUnit(&ppx, &ppy);
    const int top = vy * ppy;
    const int firstRow = std::max(0, top / g.cellH);
    const int lastRow = (top + GetClientSize().y) / g.cellH + 1;
    const std::size_t first = static_cast<std::size_t>(firstRow * g.cols);
    const std::size_t last = std::min(model_->row_count(), static_cast<std::size_t>((lastRow + 1) * g.cols));
    std::unordered_set<std::string> missing;  // thumbnails the cells on screen still wait for
    const bool focused = HasFocus();
    const auto fg = wxSystemSettings::GetColour(wxSYS_COLOUR_LISTBOXTEXT);
    const auto selBg = wxSystemSettings::GetColour(focused ? wxSYS_COLOUR_HIGHLIGHT : wxSYS_COLOUR_BTNSHADOW);
    const auto selFg = wxSystemSettings::GetColour(wxSYS_COLOUR_HIGHLIGHTTEXT);
    dc.SetFont(GetFont());
    for (auto row = first; row < last; ++row) {
        const wxRect r = cell_rect(row);
        const bool sel = model_->is_selected(row);
        wxColour textColour = fg;
        if (const auto c = ctx_.colorFor ? ctx_.colorFor(model_->entry(row), model_->name(row), model_->ext(row))
                                         : std::nullopt) {
            if (c->bg.IsOk() && !sel) {
                dc.SetBrush(wxBrush(c->bg));
                dc.SetPen(*wxTRANSPARENT_PEN);
                dc.DrawRectangle(r);
            }
            if (c->fg.IsOk()) {
                textColour = c->fg;
            }
        }
        if (sel) {
            dc.SetBrush(wxBrush(selBg));
            dc.SetPen(*wxTRANSPARENT_PEN);
            {
                wxRect inner = r;
                inner.Deflate(1);
                dc.DrawRoundedRectangle(inner, 3);
            }
            textColour = selFg;
        }
        dc.SetTextForeground(textColour);
        const wxString name = wx_from_utf8(model_->name(row));
        if (mode_ == ViewMode::List) {
            const int sz = ctx_.icons->size_px();
            const Entry& entry = model_->entry(row);
            const int idx = entry.is_dir()                  ? IconCache::Folder
                            : entry.flags & kSymlink        ? IconCache::Link
                            : entry.flags & kExecutable     ? IconCache::Executable
                                                            : ctx_.icons->index_for_ext(model_->ext(row));
            ctx_.icons->list()->Draw(idx, dc, r.x + 4, r.y + (r.height - sz) / 2, wxIMAGELIST_DRAW_TRANSPARENT);
            dc.SetClippingRegion(r.x + sz + 8, r.y, r.width - sz - 10, r.height);
            dc.DrawText(name, r.x + sz + 8, r.y + (r.height - dc.GetCharHeight()) / 2);
            dc.DestroyClippingRegion();
        } else {
            const int px = FromDIP(iconPx_);
            wxBitmap bmp;
            if (mode_ == ViewMode::Thumbnails && thumbable(row)) {
                auto key = thumb_key(row, px);
                if (const auto* t = thumbs_.find(key)) {
                    bmp = *t;
                } else {
                    request_thumb(row, key, px);
                    missing.insert(std::move(key));
                }
            }
            if (!bmp.IsOk()) {
                bmp = icon_for(row, px);
            }
            if (bmp.IsOk()) {
                const int x = r.x + (r.width - bmp.GetWidth()) / 2, y = r.y + 4 + (px - bmp.GetHeight()) / 2;
                dc.DrawBitmap(bmp, x, y, true);
                if (const auto& badge = badge_for(model_->entry(row), px); badge.IsOk()) {
                    dc.DrawBitmap(badge, x, y + bmp.GetHeight() - badge.GetHeight(), true);
                }
            }
            const wxRect textRect(r.x + 2, r.y + px + 8, r.width - 4, r.height - px - 10);
            dc.SetClippingRegion(textRect);
            wxCoord w, h;
            dc.GetTextExtent(name, &w, &h);
            // Only names that do not fit are cut (by the platform's own ellipsizer: a few measurements, not one per character).
            const wxString shown = w > textRect.width ? wxControl::Ellipsize(name, dc, wxELLIPSIZE_END, textRect.width) : name;
            if (shown != name) { dc.GetTextExtent(shown, &w, &h); }
            dc.DrawText(shown, textRect.x + std::max(0, (textRect.width - w) / 2), textRect.y);
            dc.DestroyClippingRegion();
        }
        if (focused && static_cast<long>(row) == focus_) {
            {
                wxRect inner = r;
                inner.Deflate(1);
                wxRendererNative::Get().DrawFocusRect(this, dc, inner);
            }
        }
    }
    if (mode_ == ViewMode::Thumbnails) {
        std::lock_guard lock(wanted_->mu);
        wanted_->keys = std::move(missing);  // workers skip anything that scrolled out of view
    }
}

void GridView::on_mouse(wxMouseEvent& e) {
    const auto type = e.GetEventType();
    if (type == wxEVT_AUX1_DOWN) { model_->back(); return; }
    if (type == wxEVT_AUX2_DOWN) { model_->forward(); return; }
    if (type == wxEVT_MOUSEWHEEL && e.CmdDown()) {
        if (onZoom) {
            onZoom(e.GetWheelRotation() > 0 ? 1 : -1);
        }
        return;
    }
    if (type == wxEVT_MOUSEWHEEL) {
        e.Skip();
        return;
    }
    if (type == wxEVT_MOTION) {
        const wxPoint d = e.GetPosition() - pressAt_;
        if (pressRow_ >= 0 && e.LeftIsDown() && std::max(std::abs(d.x), std::abs(d.y)) > FromDIP(5)) {
            pressRow_ = -1;
            begin_drag();
        } else {
            e.Skip();
        }
        return;
    }
    if (type == wxEVT_LEFT_UP) {  // a plain click on one of several selected items narrows the selection to it
        if (pressRow_ >= 0 && model_->selected_count() > 1) {
            model_->select_only(static_cast<std::size_t>(pressRow_));
        }
        pressRow_ = -1;
        e.Skip();
        return;
    }
    SetFocus();
    pressRow_ = -1;  // a release outside the window never arrived
    const long row = hit(CalcUnscrolledPosition(e.GetPosition()));
    if (type == wxEVT_MIDDLE_DOWN) {
        if (row >= 0 && model_->entry(static_cast<std::size_t>(row)).is_dir() && onOpenInNewTab) {
            onOpenInNewTab(model_->path_of(static_cast<std::size_t>(row)));
        }
        return;
    }
    if (type == wxEVT_LEFT_DCLICK) {
        if (row >= 0) {
            focus_row(static_cast<std::size_t>(row));
            activate_focused();
        }
        return;
    }
    if (type == wxEVT_RIGHT_DOWN) {
        if (row >= 0 && !model_->is_selected(static_cast<std::size_t>(row))) {
            model_->select_only(static_cast<std::size_t>(row));
        }
        e.Skip();  // lets the context-menu event fire
        return;
    }
    if (row < 0) {
        if (!e.CmdDown() && !e.ShiftDown()) {
            model_->select_none();
        }
        return;
    }
    const auto r = static_cast<std::size_t>(row);
    if (e.ShiftDown() && anchor_ >= 0) {
        model_->select_range(static_cast<std::size_t>(anchor_), r, e.CmdDown());
    } else if (e.CmdDown()) {
        model_->toggle(r);
        anchor_ = row;
    } else {
        if (!model_->is_selected(r)) {
            model_->select_only(r);
        }
        anchor_ = row;
        pressRow_ = row;  // may become a drag of the selection, or a click that narrows it
        pressAt_ = e.GetPosition();
    }
    focus_row(r);
}

void GridView::begin_drag() {
    const auto paths = model_->selected_paths();
    if (paths.empty()) {
        return;
    }
    wxFileDataObject data;
    for (const auto& p : paths) {
        data.AddFile(wx_from_utf8(qc::to_utf8(p)));
    }
    wxDropSource source(data, this);
    source.DoDragDrop(wxDrag_AllowMove);  // the drop target performs the copy or move itself
}

void GridView::on_key(wxKeyEvent& e) {
    const auto n = static_cast<long>(model_->row_count());
    if (n == 0 || e.CmdDown() || e.AltDown()) {
        e.Skip();
        return;
    }
    const auto g = geometry();
    long next = focus_ < 0 ? 0 : focus_;
    switch (e.GetKeyCode()) {
    case WXK_LEFT: --next; break;
    case WXK_RIGHT: ++next; break;
    case WXK_UP: next -= g.cols; break;
    case WXK_DOWN: next += g.cols; break;
    case WXK_HOME: next = 0; break;
    case WXK_END: next = n - 1; break;
    case WXK_PAGEUP: next -= g.cols * std::max(1, GetClientSize().y / g.cellH); break;
    case WXK_PAGEDOWN: next += g.cols * std::max(1, GetClientSize().y / g.cellH); break;
    case WXK_RETURN: case WXK_NUMPAD_ENTER: activate_focused(); return;
    case WXK_BACK: model_->up(); return;
    case WXK_INSERT:  // marks the item and moves on, like in the list
        if (focus_ >= 0) {
            model_->toggle(static_cast<std::size_t>(focus_));
            if (focus_ + 1 < n) { focus_row(static_cast<std::size_t>(focus_ + 1)); }
        }
        return;
    default: {
        const int uni = e.GetUnicodeKey();
        const bool prefixActive = !typeAhead_.empty() && wxGetLocalTimeMillis() - typeAheadAt_ <= 1000;
        if (uni == ' ' && !prefixActive && focus_ >= 0) {
            model_->toggle(static_cast<std::size_t>(focus_));
            return;
        }
        if (uni >= 32 && uni != WXK_DELETE && !e.MetaDown()) {  // Shift is fine: capitals and symbols
            const auto now = wxGetLocalTimeMillis();
            if (now - typeAheadAt_ > 1000) {
                typeAhead_.clear();
            }
            typeAheadAt_ = now;
            typeAhead_ += utf8_from_wx(wxString(static_cast<wxChar>(uni)));
            const auto from = static_cast<std::size_t>(std::max(0L, focus_));
            if (const auto hit = model_->find_prefix(typeAhead_, typeAhead_.size() > 1 ? from : from + 1)) {  // as in the list
                model_->select_only(*hit);
                focus_row(*hit);
            }
            return;
        }
        e.Skip();
        return;
    }
    }
    next = std::clamp(next, 0L, n - 1);
    if (e.ShiftDown() && anchor_ >= 0) {
        model_->select_range(static_cast<std::size_t>(anchor_), static_cast<std::size_t>(next), false);
    } else {
        model_->select_only(static_cast<std::size_t>(next));
        anchor_ = next;
    }
    focus_row(static_cast<std::size_t>(next));
}

}  // namespace qc::ui
