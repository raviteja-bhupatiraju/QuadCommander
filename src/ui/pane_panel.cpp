#include "defer.hpp"
#include "perf.hpp"
#include "pane_panel.hpp"
#include "wx_all.hpp"

#include <cctype>
#include <cstring>
#include <wx/artprov.h>
#include <wx/aui/auibook.h>
#include <wx/dcbuffer.h>
#include <wx/aui/tabart.h>
#include <wx/button.h>
#include <wx/choice.h>
#include <wx/dnd.h>
#include <wx/graphics.h>
#include <wx/menu.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <memory>
#include <utility>

#include "drop_util.hpp"
#include "format.hpp"
#include "sash_grab.hpp"
#include "tab_art.hpp"
#include "flat_splitter.hpp"
#include "terminal_panel.hpp"
#include "terminal_dock.hpp"
#include "theme.hpp"
#include "icons.hpp"
#include "qc/path_util.hpp"

namespace qc::ui {
namespace fs = std::filesystem;

// Observes a tab's model to keep the tab title and the pane chrome current.
class TabObserver : public PaneObserver {
public:
    TabObserver(PanePanel& pane, PanePanel::TabPage& page) : pane_(pane), page_(page) {}
    void on_path_changed() override;
    void on_loading_changed(bool) override;
    void on_rows_reset() override;
    void on_rows_appended(std::size_t) override;
    void on_selection_changed() override;
    void on_sizing_changed(bool) override;
    void on_error(const fs::path&, std::error_code, const std::string& notice) override;

private:
    bool is_current() const;
    PanePanel& pane_;
    PanePanel::TabPage& page_;
};

struct PanePanel::TabPage : public wxPanel {
    TabPage(wxWindow* parent) : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL | wxCLIP_CHILDREN) {}
    std::shared_ptr<PaneModel> model;
    FileListView* details = nullptr;
    GridView* grid = nullptr;
    ViewMode mode = ViewMode::Details;
    bool locked = false;
    int iconSize = 96;
    std::unique_ptr<TabObserver> observer;
    std::string filterText;
    FilterMode filterMode = FilterMode::Substring;
    wxBoxSizer* sizer = nullptr;
    wxString notice;
    wxString shownTitle;       // what the tab strip shows now: unchanged titles are not set again
    const char* shownIcon = nullptr;
    std::vector<ColumnSpec> savedColumns = default_columns();
    wxWindow* content() const { return details ? static_cast<wxWindow*>(details) : static_cast<wxWindow*>(grid); }
    ~TabPage() override {
        if (observer) {
            model->remove_observer(observer.get());
        }
    }
};

bool TabObserver::is_current() const { return pane_.current_page() == &page_; }
void TabObserver::on_path_changed() {
    pane_.update_title(&page_);
    if (is_current()) {
        pane_.sync_chrome();
        pane_.host_.pane_navigated(&pane_);
    }
    pane_.host_.pane_changed();
}
void TabObserver::on_loading_changed(bool) { if (is_current()) { pane_.update_status(); } }
void TabObserver::on_rows_reset() { if (is_current()) { pane_.update_status(); } }
void TabObserver::on_rows_appended(std::size_t) { if (is_current()) { pane_.update_status(); } }
void TabObserver::on_sizing_changed(bool) { if (is_current()) { pane_.update_status(); } }
void TabObserver::on_selection_changed() {
    if (is_current()) {
        pane_.update_status();
        pane_.host_.selection_changed(&pane_);
    }
}
void TabObserver::on_error(const fs::path&, std::error_code, const std::string& notice) {
    page_.notice = wx_from_utf8(notice);
    pane_.noticeTimer_.StartOnce(8000);  // a message is shown for a few seconds, not for the rest of the session
    if (is_current()) {
        pane_.update_status();
    }
}

namespace {
// Drops on a tab strip. The middle of a tab takes the items into that tab's folder (copy, Shift
// moves); the edges of a tab and the empty strip open every dropped folder as a new tab there.
// One target per strip: a pane's notebook grows more strips when tabs are docked side by side.
class TabDropTarget : public wxFileDropTarget {
public:
    TabDropTarget(wxAuiTabCtrl& strip, wxAuiNotebook& nb, PanePanel& pane) : strip_(strip), nb_(nb), pane_(pane) {}

    wxDragResult OnDragOver(wxCoord x, wxCoord y, wxDragResult def) override {
        const auto s = spot_at(x, y);
        show(s);
        return s.hint == FlatTabArt::DropHint::None ? wxDragNone : drop_effect(def);
    }
    void OnLeave() override { show({}); }
    bool OnDropFiles(wxCoord x, wxCoord y, const wxArrayString& names) override {
        const auto s = spot_at(x, y);
        show({});
        std::vector<fs::path> paths;
        for (const auto& n : names) {
            paths.push_back(qc::from_utf8(utf8_from_wx(n)));
        }
        if (s.hint == FlatTabArt::DropHint::Into) {
            pane_.select_tab(nb_.GetPageIndex(const_cast<wxWindow*>(s.page)));
            pane_.host().drop_files(&pane_, paths, pane_.path(), drop_is_move());
            return true;
        }
        if (s.hint == FlatTabArt::DropHint::None) {
            return false;
        }
        int at = s.page ? nb_.GetPageIndex(const_cast<wxWindow*>(s.page)) : -1;
        if (at >= 0 && s.hint == FlatTabArt::DropHint::After) {
            ++at;
        }
        // Which items are folders is asked off the UI thread (a network path can take long).
        const auto weak = pane_.alive_token();
        auto* pane = &pane_;
        pane_.context().pool->submit([paths = std::move(paths), at, weak, pane] {
            std::vector<fs::path> dirs;
            for (const auto& p : paths) {
                std::error_code ec;
                if (fs::is_directory(p, ec)) {
                    dirs.push_back(p);
                }
            }
            wxTheApp->CallAfter([dirs = std::move(dirs), at, weak, pane] {
                if (weak.expired()) {
                    return;
                }
                int pos = at;
                for (std::size_t i = 0; i < dirs.size(); ++i) {
                    const int idx = pane->open_tab(dirs[i], i + 1 == dirs.size(), pos);
                    pos = idx >= 0 ? idx + 1 : -1;
                }
            });
        });
        return true;
    }

private:
    struct Spot {
        const wxWindow* page = nullptr;  // null with Before/After: the end of the strip
        FlatTabArt::DropHint hint = FlatTabArt::DropHint::None;
    };

    Spot spot_at(wxCoord x, wxCoord y) {
        auto& pages = strip_.GetPages();
        for (std::size_t i = 0; i < pages.GetCount(); ++i) {
            const wxRect& r = pages[i].rect;
            if (r.Contains(x, y)) {
                const int edge = r.width / 4;
                if (x < r.x + edge) {
                    return {pages[i].window, FlatTabArt::DropHint::Before};
                }
                if (x > r.GetRight() - edge) {
                    return {pages[i].window, FlatTabArt::DropHint::After};
                }
                return {pages[i].window, FlatTabArt::DropHint::Into};
            }
        }
        if (!pages.IsEmpty()) {
            return {pages.Last().window, FlatTabArt::DropHint::After};  // empty strip: open at the end
        }
        return {nullptr, FlatTabArt::DropHint::After};
    }

    void show(const Spot& s) {
        if (s.page == shown_.page && s.hint == shown_.hint) {
            return;
        }
        shown_ = s;
        if (auto* art = dynamic_cast<FlatTabArt*>(strip_.GetArtProvider())) {
            art->set_drop_hint(s.page, s.hint);
            strip_.Refresh();
        }
    }

    wxAuiTabCtrl& strip_;
    wxAuiNotebook& nb_;
    PanePanel& pane_;
    Spot shown_;
};
}  // namespace

void PanePanel::attach_tab_strips() {
    for (auto* child : tabs_->GetChildren()) {
        auto* strip = dynamic_cast<wxAuiTabCtrl*>(child);
        if (!strip || strip->GetDropTarget()) {
            continue;  // not a strip, or wired already
        }
        strip->SetDropTarget(new TabDropTarget(*strip, *tabs_, *this));
        strip->Bind(wxEVT_LEFT_UP, [this](wxMouseEvent& e) {
            e.Skip();  // the strip still ends its own drag
            finish_tab_drag(wxGetMousePosition());
        });
        strip->Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            e.Skip();
            if (draggedPage_) {
                track_tab_drag(wxGetMousePosition());
            }
        });
        // Double-click on a tab duplicates it; on the empty strip, the current tab.
        strip->Bind(wxEVT_LEFT_DCLICK, [this, strip](wxMouseEvent& e) {
            wxAuiTabContainerButton* button = nullptr;
            if (strip->ButtonHitTest(e.GetX(), e.GetY(), &button)) {
                e.Skip();
                return;
            }
            wxWindow* hit = nullptr;
            duplicate_tab(strip->TabHitTest(e.GetX(), e.GetY(), &hit) && hit ? tabs_->GetPageIndex(hit) : active_tab());
        });
    }
}

// The tab being dragged was released at `screenPt`. Over another pane's tab bar it moves there:
// its page stays put (pages are wired to their pane), so the other pane opens the same tab at the
// drop position and this one closes its copy. Found from screen geometry, not with wx's own
// cross-notebook move (wxAUI_NB_TAB_EXTERNAL_MOVE): that finds the target with wxFindWindowAtPoint,
// which picks the wrong window on GTK, and it would reparent the page.
void PanePanel::finish_tab_drag(wxPoint screenPt) {
    if (auto* hinted = std::exchange(hintPane_, nullptr)) {
        hinted->show_insert_hint(std::nullopt);
    }
    wxWindow* page = std::exchange(draggedPage_, nullptr);
    if (!page) {
        return;
    }
    auto* target = host_.pane_at(screenPt);
    if (!target || target == this) {
        return;  // dropped in its own pane: wx reorders or docks it
    }
    const auto at = target->strip_insert_index(screenPt);
    const int idx = tabs_->GetPageIndex(page);
    auto ts = tab_state_at(idx);
    if (!at || !ts) {
        return;  // not over the other tab bar, or a search-results tab (those stay)
    }
    const wxWeakRef<wxWindow> pageRef(page);
    CallAfter([this, target, pageRef, ts = std::move(*ts), at = *at] {
        if (!pageRef) {
            return;
        }
        target->open_tab_state(ts, true, at);
        host_.pane_activated(target);
        close_tab(tabs_->GetPageIndex(pageRef.get()), true);
    });
}

std::optional<PanePanel::InsertSpot> PanePanel::insert_spot(wxPoint screenPt) const {
    for (auto* child : tabs_->GetChildren()) {
        auto* strip = dynamic_cast<wxAuiTabCtrl*>(child);
        if (!strip || !strip->IsShown() || !strip->GetScreenRect().Contains(screenPt)) {
            continue;
        }
        const wxPoint pt = strip->ScreenToClient(screenPt);
        auto& pages = strip->GetPages();
        for (std::size_t i = 0; i < pages.GetCount(); ++i) {
            if (pt.x < pages[i].rect.x + pages[i].rect.width / 2) {
                return InsertSpot{strip, tabs_->GetPageIndex(pages[i].window), pages[i].window, true};
            }
        }
        if (pages.IsEmpty()) {
            return InsertSpot{strip, -1, nullptr, false};
        }
        return InsertSpot{strip, tabs_->GetPageIndex(pages.Last().window) + 1, pages.Last().window, false};
    }
    return std::nullopt;
}

std::optional<int> PanePanel::strip_insert_index(wxPoint screenPt) const {
    const auto spot = insert_spot(screenPt);
    return spot ? std::optional<int>(spot->index) : std::nullopt;
}

void PanePanel::show_insert_hint(const std::optional<InsertSpot>& spot) {
    for (auto* child : tabs_->GetChildren()) {
        auto* strip = dynamic_cast<wxAuiTabCtrl*>(child);
        auto* art = strip ? dynamic_cast<FlatTabArt*>(strip->GetArtProvider()) : nullptr;
        if (!art) {
            continue;
        }
        const bool here = spot && spot->strip == strip && spot->page;
        art->set_drop_hint(here ? spot->page : nullptr,
                           !here ? FlatTabArt::DropHint::None
                                 : (spot->before ? FlatTabArt::DropHint::Before : FlatTabArt::DropHint::After));
        strip->Refresh();
    }
}

void PanePanel::track_tab_drag(wxPoint screenPt) {
    auto* target = host_.pane_at(screenPt);
    if (target == this) {
        target = nullptr;  // moving within this pane: wx shows that itself
    }
    if (hintPane_ && hintPane_ != target) {
        hintPane_->show_insert_hint(std::nullopt);
    }
    hintPane_ = target;
    if (target) {
        target->show_insert_hint(target->insert_spot(screenPt));
    }
}

PanePanel::PanePanel(wxWindow* parent, ViewContext& ctx, PaneHost& host, int index)
    : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL | wxCLIP_CHILDREN), ctx_(ctx), host_(host), index_(index) {
    const auto art = [&](const std::string& id) { return icon_bundle(id, icon_ink()); };
    const auto button = [&](const std::string& id, const wxString& tip) {
        // Flat, borderless 16px icon buttons: tight like a classic Win32 file manager.
        auto* b = new wxBitmapButton(this, wxID_ANY, art(id), wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxBU_EXACTFIT);
        b->SetBitmapMargins(0, 0);
        b->SetMinSize(wxSize(FromDIP(22), FromDIP(22)));
        b->SetToolTip(tip);
        return b;
    };
    back_ = button("back", _("Back (Alt+Left); right-click for history"));
    fwd_ = button("forward", _("Forward (Alt+Right)"));
    up_ = button("up", _("Up (Backspace)"));
    refresh_ = button("refresh", _("Refresh (Ctrl+R)"));
    volumes_ = button("chevron-down", _("Drives and volumes"));  // drawn: a font may lack the triangle glyph
    address_ = new AddressBar(this, ctx);
    // The folder tabs sit in a splitter whose other half, shown only when needed, holds this pane's
    // terminals.
    body_ = new FlatSplitter(this);
    body_->throttle_drag();
    body_->SetMinimumPaneSize(FromDIP(60));
    body_->SetSashGravity(1.0);  // resizing the pane resizes the folder view, not the terminal
    termHost_ = new wxPanel(body_, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL | wxCLIP_CHILDREN);
    termHost_->SetSizer(new wxBoxSizer(wxVERTICAL));
    termHost_->Hide();
    tabs_ = new wxAuiNotebook(body_, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                              wxAUI_NB_TOP | wxAUI_NB_TAB_MOVE | wxAUI_NB_TAB_SPLIT | wxAUI_NB_CLOSE_ON_ALL_TABS | wxAUI_NB_SCROLL_BUTTONS |
                                  wxAUI_NB_WINDOWLIST_BUTTON | wxAUI_NB_MIDDLE_CLICK_CLOSE);
    tabs_->SetArtProvider(new FlatTabArt([this] { return active_; }));
    // Quick filter: a compact field at the end of the navigation row, like a search box.
    filter_ = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxSize(FromDIP(150), -1), wxTE_PROCESS_ENTER);
    filterMode_ = new wxButton(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT | wxBORDER_NONE);
    filterMode_->SetMinSize(wxSize(FromDIP(30), FromDIP(22)));
    filterMode_->SetForegroundColour(theme::muted_text());
    set_filter_mode(FilterMode::Substring);
    status_ = new wxStaticText(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_END);
    status_->SetForegroundColour(theme::muted_text());

    auto* nav = new wxBoxSizer(wxHORIZONTAL);
    for (auto* b : {back_, fwd_, up_, refresh_, volumes_}) {
        nav->Add(b, 0, wxEXPAND);
    }
    nav->Add(address_, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(4));
    nav->Add(filter_, 0, wxALIGN_CENTER_VERTICAL);
    nav->Add(filterMode_, 0, wxEXPAND);
    auto* col = new wxBoxSizer(wxVERTICAL);
    col->Add(nav, 0, wxEXPAND | wxBOTTOM, FromDIP(3));
    body_->Initialize(tabs_);
    // Dragging the divider above the terminal sets the size used from now on, here and in the saved session.
    body_->Bind(wxEVT_SPLITTER_SASH_POS_CHANGED, [this](wxSplitterEvent& e) {
        e.Skip();
        if (!body_->IsSplit() || !terminalShown_) { return; }
        const wxSize client = body_->GetClientSize();
        const int along = ctx_.terminalOnRight ? client.x : client.y;
        terminalSizeDip_ = ToDIP(std::max(0, along - e.GetSashPosition() - body_->GetSashSize()));
        if (terminalSizeDip_ > 0) { host_.terminal_resized(terminalSizeDip_); }
    });
    col->Add(body_, 1, wxEXPAND);
    col->Add(status_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(3));
    auto* outer = new wxBoxSizer(wxVERTICAL);
    // Gutter: holds the active-pane frame and is the grab zone for the splitter.
    outer->Add(col, 1, wxEXPAND | wxALL, FromDIP(5));
    forward_sash_events(this);
    SetSizer(outer);

    back_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { model().back(); });
    back_->Bind(wxEVT_RIGHT_UP, [this](wxMouseEvent&) { show_history_menu(true); });
    fwd_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { model().forward(); });
    fwd_->Bind(wxEVT_RIGHT_UP, [this](wxMouseEvent&) { show_history_menu(false); });
    up_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { model().up(); });
    refresh_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { model().refresh(); });
    volumes_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { show_volume_menu(); });
    address_->onNavigate = [this](const fs::path& p) { navigate(p); };
    address_->onGotFocus = [this] { host_.pane_activated(this); };
    address_->onEditDone = [this] { CallAfter([this] { focus_content(); }); };
    filter_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { apply_filter_from_controls(); });
    filter_->Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { host_.pane_activated(this); e.Skip(); });
    filter_->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
        if (e.GetKeyCode() == WXK_ESCAPE) {
            filter_->Clear();
            focus_content();
        } else {
            e.Skip();
        }
    });
    filterMode_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { show_filter_mode_menu(); });
    tabs_->Bind(wxEVT_AUINOTEBOOK_PAGE_CHANGED, &PanePanel::on_page_changed, this);
    tabs_->Bind(wxEVT_AUINOTEBOOK_PAGE_CLOSE, [this](wxAuiNotebookEvent& e) {
        const int idx = e.GetSelection();
        if (tab_locked(idx)) {
            e.Veto();  // locked tabs stay
            return;
        }
        if (tab_count() <= 1) {
            e.Veto();  // the pane closes instead (a single pane keeps its last tab)
            CallAfter([this] { host_.close_pane(this); });
            return;
        }
        if (auto* p = page_at(idx)) {
            closed_.push_front(tab_state(p));
            if (closed_.size() > 20) {
                closed_.pop_back();
            }
        }
        drop_terminals(tabs_->GetPage(static_cast<std::size_t>(idx)));
        host_.pane_changed();
    });
    // A tab dropped on another pane's tab bar moves there (see finish_tab_drag). The drag start is
    // an event in every wx version; its end is not (3.3 no longer sends END_DRAG), so the drop is
    // taken from the mouse release on the strip, which holds the mouse capture while dragging.
    tabs_->Bind(wxEVT_AUINOTEBOOK_BEGIN_DRAG, [this](wxAuiNotebookEvent& e) {
        draggedPage_ = tabs_->GetCurrentPage();  // pressing a tab selects it before the drag starts
        e.Skip();
    });
    tabs_->Bind(wxEVT_AUINOTEBOOK_TAB_RIGHT_UP, [this](wxAuiNotebookEvent& e) {
        host_.tab_menu(this, e.GetSelection(), wxGetMousePosition());
    });
    tabs_->Bind(wxEVT_AUINOTEBOOK_DRAG_DONE, [this](wxAuiNotebookEvent&) {
        attach_tab_strips();  // dragging a tab to the edge creates a new strip
        host_.pane_changed();
    });
    noticeTimer_.SetOwner(this);
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
        for (int i = 0; i < tab_count(); ++i) {
            if (auto* p = page_at(i)) { p->notice.clear(); }
        }
        update_status();
    }, noticeTimer_.GetId());
    Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) { host_.pane_activated(this); e.Skip(); });
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
        e.Skip();
        if (!pendingDock_.empty()) { CallAfter([this] { apply_pending_dock(); }); }  // the pane just got (more of) its size
    });
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
        perf::Scope perfScope("pane.paint");
        // Children cover everything but the margin: paint straight to the window, no full-size buffer.
        wxPaintDC dc(this);
        dc.SetBackground(wxBrush(theme::face()));
        dc.Clear();
        if (!active_) {
            return;
        }
        // The active pane is framed in the accent colour (its selected tab's bar matches).
        std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::CreateFromUnknownDC(dc));
        if (gc) {
            const double w = FromDIP(2);
            const auto sz = GetClientSize();
            gc->SetPen(wxPen(theme::accent(), static_cast<int>(w)));
            gc->SetBrush(*wxTRANSPARENT_BRUSH);
            gc->DrawRoundedRectangle(w / 2 + 1, w / 2 + 1, sz.x - w - 2, sz.y - w - 2, FromDIP(5));
        }
    });
}

PanePanel::~PanePanel() = default;

// ---- tab pages ----------------------------------------------------------------------------

PanePanel::TabPage* PanePanel::page_at(int index) const {
    return index >= 0 && index < static_cast<int>(tabs_->GetPageCount())
               ? dynamic_cast<TabPage*>(tabs_->GetPage(static_cast<std::size_t>(index))) : nullptr;
}

PanePanel::TabPage* PanePanel::current_page() const {
    const int sel = tabs_->GetSelection();
    return sel >= 0 ? page_at(sel) : nullptr;
}

PanePanel::TabPage* PanePanel::make_page(const TabState& ts) {
    auto* page = new TabPage(tabs_);
    page->model = PaneModel::create({ctx_.fs, ctx_.pool, ctx_.post, ctx_.caseSensitive});
    page->mode = ts.mode;
    page->locked = ts.locked;
    page->iconSize = ts.iconSize;
    page->filterText = ts.filterText;
    page->filterMode = ts.filterMode;
    auto sort = ts.sort;
    sort.caseSensitive = ctx_.caseSensitive;
    page->model->set_sort(sort);
    page->observer = std::make_unique<TabObserver>(*this, *page);
    page->model->add_observer(page->observer.get());
    page->sizer = new wxBoxSizer(wxVERTICAL);
    page->SetSizer(page->sizer);
    // Create the view for the mode; details always exists lazily for column state.
    page->details = new FileListView(page, page->model, ctx_);
    page->details->set_columns(ts.columns);
    page->sizer->Add(page->details, 1, wxEXPAND);
    wire_page(page);
    if (ts.mode != ViewMode::Details) {
        page->mode = ViewMode::Details;
        // switch through set_view_mode on the page once it is attached
    }
    return page;
}

void PanePanel::wire_page(TabPage* page) {
    const auto got = [this, page] {
        host_.pane_activated(this);
        // With tabs docked side by side, clicking into a folder must also make its tab the active one.
        const int idx = tabs_->GetPageIndex(page);
        if (idx >= 0 && idx != tabs_->GetSelection()) { tabs_->SetSelection(static_cast<std::size_t>(idx)); }
    };
    const auto newTab = [this](const fs::path& p) { open_tab(p, false); };
    const auto ctxMenu = [this](wxPoint pos, bool onItem) { host_.show_context_menu(this, pos, onItem); };
    const auto drop = [this](const std::vector<fs::path>& paths, const fs::path& dest, bool move) {
        host_.drop_files(this, paths, dest, move);
    };
    const auto zoom = [this](int d) { host_.pane_zoomed(this, d); };
    if (page->details) {
        auto* v = page->details;
        v->onGotFocus = got;
        v->onOpenInNewTab = newTab;
        v->onOpenFile = [this](const fs::path& p) { host_.open_file(p); };
        v->onContextMenu = ctxMenu;
        v->onRenamed = [this](const std::string& o, const wxString& n) { host_.rename_item(this, o, n); };
        v->onDropFiles = drop;
        v->onColumnsChanged = [this] { host_.pane_changed(); };
        v->onZoom = zoom;
    }
    if (page->grid) {
        auto* v = page->grid;
        v->onGotFocus = got;
        v->onOpenInNewTab = newTab;
        v->onOpenFile = [this](const fs::path& p) { host_.open_file(p); };
        v->onContextMenu = ctxMenu;
        v->onDropFiles = drop;
        v->onZoom = zoom;
    }
}

void PanePanel::update_title(TabPage* page) {
    const int idx = tabs_->GetPageIndex(page);
    if (idx < 0) {
        return;
    }
    const auto& p = page->model->path();
    auto name = qc::to_utf8(p.filename());
    if (name.empty()) {
        name = qc::to_utf8(p);
    }
    const wxString title = wx_from_utf8(name);
    // Locked tabs show a lock; tabs with terminals running a terminal; the others a folder.
    const char* icon = page->locked ? "lock" : terminals_.contains(page) || pending_.contains(page) ? "terminal" : "folder";
    if (title != page->shownTitle) {  // every set repaints the strip, and the bitmap is a freshly rasterized SVG
        tabs_->SetPageText(static_cast<std::size_t>(idx), title);
        page->shownTitle = title;
    }
    if (icon != page->shownIcon) {
        tabs_->SetPageBitmap(static_cast<std::size_t>(idx), icon_bundle(icon, icon_ink()));
        page->shownIcon = icon;
    }
}

int PanePanel::open_tab(const fs::path& p, bool select, int at) {
    TabState ts;
    if (auto* cur = current_page()) {
        ts = tab_state(cur);
        ts.locked = false;
    }
    ts.path = p;
    return open_tab_state(std::move(ts), select, at);
}

void PanePanel::release_tabs() {
    for (std::size_t i = 0; i < tabs_->GetPageCount(); ++i) {
        drop_terminals(tabs_->GetPage(i));
    }
}

// ---- integrated terminal ----------------------------------------------------------------------

TerminalDock* PanePanel::dock_for(const void* tabId) const {
    const auto it = terminals_.find(tabId);
    return it == terminals_.end() ? nullptr : it->second;
}

int PanePanel::terminal_count() const {
    const auto* d = dock_for(current_page());
    return d ? d->count() : 0;
}

void PanePanel::show_terminals(bool show, bool evenIfEmpty) {
    const void* page = current_page();
    auto* dock = dock_for(page);
    show = show && dock && (evenIfEmpty || dock->count() > 0);
    for (auto& [id, d] : terminals_) { d->Show(show && id == page); }
    if (show && !body_->IsSplit()) {
        termHost_->Show();
        // The size it had last in this pane; the first time the configured size, but never more
        // than about half the pane, so the folder view stays usable in a small pane.
        const int along = ctx_.terminalOnRight ? body_->GetClientSize().x : body_->GetClientSize().y;
        const int wanted = terminalSizeDip_ > 0 ? FromDIP(terminalSizeDip_) : std::min(FromDIP(ctx_.terminalSizeDip), along * 45 / 100);
        const int size = -std::max(wanted, FromDIP(60));
        if (ctx_.terminalOnRight) { body_->SplitVertically(tabs_, termHost_, size); }
        else { body_->SplitHorizontally(tabs_, termHost_, size); }
    } else if (!show && body_->IsSplit()) {
        const wxSize sz = termHost_->GetSize();
        terminalSizeDip_ = ToDIP(ctx_.terminalOnRight ? sz.x : sz.y);  // kept for next time
        host_.terminal_resized(terminalSizeDip_);
        body_->Unsplit(termHost_);
    }
    terminalShown_ = show;
    termHost_->Layout();
    if (show) { dock->focus_current(); }
}

void PanePanel::sync_terminals() {
    if (const auto it = pending_.find(current_page()); it != pending_.end() && it->second.shown) {
        start_pending(current_page());  // a restored tab with terminals that were open
    }
    show_terminals(terminalWanted_.contains(current_page()));
}

// Starts the terminals a restored tab had, in its folder; they start only when the tab is first
// shown, so a workspace with many tabs does not launch every shell at once.
bool PanePanel::start_pending(const void* tabId) {
    const auto it = pending_.find(tabId);
    if (it == pending_.end() || tabId != current_page() || !TerminalPanel::supported()) { return false; }
    const auto job = std::move(it->second);
    pending_.erase(it);
    for (const auto& t : job.specs) { new_terminal(t.shell, wx_from_utf8(t.label)); }
    if (!job.shown) {
        terminalWanted_.erase(tabId);
        show_terminals(false);
    }
    return true;
}

void PanePanel::drop_terminals(const void* tabId) {
    pending_.erase(tabId);
    terminalWanted_.erase(tabId);
    const auto it = terminals_.find(tabId);
    if (it == terminals_.end()) { return; }
    auto* dock = it->second;
    terminals_.erase(it);
    destroy_later(dock);  // ends every shell of that folder tab; later, because this may run inside the dock's own callback
    if (tabId == current_page() && terminalShown_) { show_terminals(false); }
    // Back to the folder icon (if the tab is staying: a closing tab is no longer among the pages).
    const int idx = tabs_->GetPageIndex(static_cast<wxWindow*>(const_cast<void*>(tabId)));
    if (auto* page = page_at(idx)) { update_title(page); }
}

bool PanePanel::new_terminal(const std::string& shell, const wxString& label) {
    auto* page = current_page();
    if (!page || !TerminalPanel::supported()) { return false; }
    auto* dock = dock_for(page);
    if (!dock) {
        dock = new TerminalDock(termHost_);
        termHost_->GetSizer()->Add(dock, 1, wxEXPAND);
        dock->onNewTab = [this] { new_terminal(); };
        dock->onShellMenu = [this](wxPoint p) { show_shell_menu(p); };
        dock->onHide = [this] { toggle_terminal(); };
        dock->onToggleKey = [this] { toggle_terminal(); };
        dock->onEmpty = [this, page] {
            drop_terminals(page);
            focus_content();
        };
        terminals_[page] = dock;
    }
    // Show the (possibly still empty) terminal area first: a console started inside a hidden,
    // zero-sized window does not take input properly once it is shown.
    show_terminals(true, true);
    if (!dock->add_terminal(path(), shell.empty() ? ctx_.terminalShell : shell, label, ctx_.terminalFont)) {
        if (dock->count() == 0) { drop_terminals(page); }
        wxMessageBox(_("The terminal could not be started."), _("Terminal"), wxOK | wxICON_WARNING, this);
        return false;
    }
    terminalWanted_.insert(page);
    update_title(page);  // the tab now shows a terminal icon
    show_terminals(true);
    return true;
}

bool PanePanel::toggle_terminal() {
    auto* page = current_page();
    if (!page || !TerminalPanel::supported()) { return false; }
    if (terminalShown_) {
        terminalWanted_.erase(page);
        show_terminals(false);
        focus_content();
        return true;
    }
    if (const auto it = pending_.find(page); it != pending_.end()) {  // restored terminals, not started yet
        it->second.shown = true;
        return start_pending(page);
    }
    if (terminal_count() == 0) { return new_terminal(); }
    terminalWanted_.insert(page);
    show_terminals(true);
    return true;
}

void PanePanel::show_shell_menu(wxPoint screen) {
    const auto shells = TerminalPanel::available_shells();
    wxMenu menu;
    for (std::size_t i = 0; i < shells.size(); ++i) {
        menu.Append(static_cast<int>(i) + 1, wx_from_utf8(shells[i].name), wx_from_utf8(shells[i].command));
    }
    if (shells.empty()) { menu.Append(wxID_ANY, _("(no shells found)"))->Enable(false); }
    const int pick = GetPopupMenuSelectionFromUser(menu, ScreenToClient(screen));
    if (pick >= 1 && static_cast<std::size_t>(pick) <= shells.size()) {
        const auto& s = shells[static_cast<std::size_t>(pick) - 1];
        new_terminal(s.command, wx_from_utf8(s.name));
    }
}

std::optional<TabState> PanePanel::tab_state_at(int index) const {
    if (const auto* p = page_at(index)) {
        return tab_state(p);
    }
    return std::nullopt;
}

int PanePanel::open_tab_state(TabState ts, bool select, int at) {
    const fs::path p = ts.path;
    auto* page = make_page(ts);
    if (at >= 0 && at < static_cast<int>(tabs_->GetPageCount())) {
        tabs_->InsertPage(static_cast<std::size_t>(at), page, wx_from_utf8(qc::to_utf8(p.filename())), select);
    } else {
        tabs_->AddPage(page, wx_from_utf8(qc::to_utf8(p.filename())), select);
    }
    update_title(page);
    attach_tab_strips();
    if (ts.mode != ViewMode::Details) {
        page->mode = ViewMode::Details;
        const auto saved = ts.mode;
        const int idx = tabs_->GetPageIndex(page);
        const int before = tabs_->GetSelection();
        tabs_->SetSelection(static_cast<std::size_t>(idx));
        set_view_mode(saved);
        if (!select && before >= 0) {
            tabs_->SetSelection(static_cast<std::size_t>(before));
        }
    }
    page->model->navigate(p);
    if (!page->filterText.empty()) {
        const auto m = page->filterMode;
        page->model->set_filter(Filter(m, page->filterText));
    }
    host_.pane_changed();
    return tabs_->GetPageIndex(page);
}

namespace {
// "c2,r1" -> {{'c',2},{'r',1}}: the strips of a pane. Empty unless the text is valid and its tab
// counts add up to `pages` (so a stale or edited file just gives one strip).
std::vector<std::pair<char, int>> parse_dock(const std::string& dock, int pages) {
    std::vector<std::pair<char, int>> out;
    int total = 0;
    for (std::size_t i = 0; i < dock.size();) {
        const char dir = dock[i++];
        if (!std::strchr("clrtb", dir) || i >= dock.size() || !std::isdigit(static_cast<unsigned char>(dock[i]))) { return {}; }
        int n = 0;
        while (i < dock.size() && std::isdigit(static_cast<unsigned char>(dock[i]))) { n = n * 10 + (dock[i++] - '0'); if (n > 10000) { return {}; } }
        if (n == 0) { return {}; }
        out.emplace_back(dir, n);
        total += n;
        if (i < dock.size() && dock[i] == ',') { ++i; }
    }
    return out.size() > 1 && total == pages ? out : std::vector<std::pair<char, int>>{};
}

int wx_direction(char dir) { return dir == 'l' ? wxLEFT : dir == 'r' ? wxRIGHT : dir == 't' ? wxTOP : wxBOTTOM; }

char dock_letter(int auiDirection) {
    switch (auiDirection) {
    case wxAUI_DOCK_LEFT: return 'l';
    case wxAUI_DOCK_RIGHT: return 'r';
    case wxAUI_DOCK_TOP: return 't';
    case wxAUI_DOCK_BOTTOM: return 'b';
    default: return 'c';
    }
}
}  // namespace

void PanePanel::restore(const PaneState& s, std::function<std::string(const fs::path&)>) {
    restoring_ = true;
    pendingDock_.clear();
    while (tabs_->GetPageCount() > 0) {
        drop_terminals(tabs_->GetPage(0));
        tabs_->DeletePage(0);
    }
    std::vector<TabState> tabsToOpen = s.tabs;
    if (tabsToOpen.empty()) {
        tabsToOpen.emplace_back();
    }
    for (const auto& ts : tabsToOpen) {
        auto* page = make_page(ts);
        tabs_->AddPage(page, wx_from_utf8(qc::to_utf8(ts.path.filename())), false);
        const int idx = tabs_->GetPageIndex(page);
        if (ts.mode != ViewMode::Details) {
            tabs_->SetSelection(static_cast<std::size_t>(idx));
            set_view_mode(ts.mode);
        }
        page->model->navigate(ts.path.empty() ? fs::path("/") : ts.path);
        if (!ts.filterText.empty()) {
            page->model->set_filter(Filter(ts.filterMode, ts.filterText));
        }
        if (!ts.terminals.empty()) { pending_[page] = {ts.terminals, ts.terminalShown}; }
        update_title(page);
    }
    attach_tab_strips();
    if (!parse_dock(s.dock, tab_count()).empty()) { pendingDock_ = s.dock; }  // tabs are in strip order already
    restoring_ = false;
    tabs_->SetSelection(static_cast<std::size_t>(std::clamp(s.activeTab, 0, tab_count() - 1)));
    sync_chrome();
    CallAfter([this] {  // once the pane has its size: a terminal needs it to start, and so do the strips
        apply_pending_dock();
        sync_terminals();
    });
}

void PanePanel::apply_pending_dock() {
    if (pendingDock_.empty()) { return; }
    const wxSize size = tabs_->GetClientSize();
    if (size.x < 120 || size.y < 80 || !tabs_->IsShownOnScreen()) { return; }  // not laid out yet: the size event retries
    const auto strips = parse_dock(pendingDock_, tab_count());
    pendingDock_.clear();
    if (strips.empty()) { return; }
    // Everything sits in one strip, in saved order. The pages of the later strips are taken out and put
    // back one strip at a time: a new page joins the active strip, so each further strip is made by
    // splitting its first page off and selecting it.
    wxWindow* const current = tabs_->GetCurrentPage();
    std::vector<wxWindow*> later;
    for (std::size_t i = static_cast<std::size_t>(strips[0].second); i < tabs_->GetPageCount(); ++i) { later.push_back(tabs_->GetPage(i)); }
    restoring_ = true;
    for (auto* page : later) { tabs_->RemovePage(static_cast<std::size_t>(tabs_->GetPageIndex(page))); }
    std::size_t strip = 1, inStrip = 0;
    for (auto* page : later) {
        tabs_->AddPage(page, "", false);
        if (inStrip == 0) {
            tabs_->Split(static_cast<std::size_t>(tabs_->GetPageIndex(page)), wx_direction(strips[strip].first));
            tabs_->SetSelection(static_cast<std::size_t>(tabs_->GetPageIndex(page)));
        }
        if (auto* p = dynamic_cast<TabPage*>(page)) { update_title(p); }
        if (++inStrip == static_cast<std::size_t>(strips[strip].second)) { ++strip; inStrip = 0; }
    }
    if (current) { tabs_->SetSelection(static_cast<std::size_t>(tabs_->GetPageIndex(current))); }
    restoring_ = false;
    attach_tab_strips();
    tabs_->Layout();
}

TabState PanePanel::tab_state(const TabPage* page) const {
    TabState ts;
    ts.path = page->model->path();
    ts.locked = page->locked;
    ts.mode = page->mode;
    ts.sort = page->model->options().sort;
    ts.filterText = page->filterText;
    ts.filterMode = page->filterMode;
    ts.iconSize = page->iconSize;
    if (const auto it = terminals_.find(page); it != terminals_.end()) {
        ts.terminals = it->second->specs();
        ts.terminalShown = terminalWanted_.contains(page);
    } else if (const auto p = pending_.find(page); p != pending_.end()) {
        ts.terminals = p->second.specs;  // a tab not visited since the restart keeps its terminals
        ts.terminalShown = p->second.shown;
    }
    if (page->details) {
        ts.columns = page->details->columns();
    }
    return ts;
}

PaneState PanePanel::state() const {
    PaneState s;
    if (!pendingDock_.empty()) {  // not rebuilt yet: the tabs are already in the saved strip order
        for (int i = 0; i < tab_count(); ++i) {
            if (const auto* p = page_at(i)) {
                s.tabs.push_back(tab_state(p));
                if (p == current_page()) { s.activeTab = static_cast<int>(s.tabs.size()) - 1; }
            }
        }
        s.dock = pendingDock_;
        return s;
    }
    // Tabs are listed strip by strip, so a pane whose tabs are docked side by side can be rebuilt.
    struct Strip {
        wxAuiTabCtrl* ctrl;
        std::vector<std::pair<int, const TabPage*>> pages;  // (position in the strip, page)
    };
    std::vector<Strip> strips;
    for (int i = 0; i < tab_count(); ++i) {
        const auto* p = page_at(i);
        wxAuiTabCtrl* ctrl = nullptr;
        int at = 0;
        if (!p || !tabs_->FindTab(const_cast<TabPage*>(p), &ctrl, &at)) { continue; }
        auto it = std::ranges::find(strips, ctrl, &Strip::ctrl);
        if (it == strips.end()) { strips.push_back({ctrl, {}}); it = std::prev(strips.end()); }
        it->pages.emplace_back(at, p);
    }
    // Each strip sits in a pane of the notebook's manager (GetAuiManager() is const-only, but this only
    // reads): the pane whose rectangle holds the strip's tab control says where the strip is docked.
    const auto docked = [this](const wxAuiTabCtrl* ctrl) {
        auto& all = const_cast<wxAuiManager&>(tabs_->GetAuiManager()).GetAllPanes();
        int direction = wxAUI_DOCK_CENTER;
        long best = -1;
        const wxPoint at = ctrl->GetPosition() + wxPoint(1, 1);
        for (std::size_t k = 0; k < all.GetCount(); ++k) {
            const wxAuiPaneInfo& pane = all.Item(k);
            const long area = static_cast<long>(pane.rect.width) * pane.rect.height;
            if (pane.name != "dummy" && pane.rect.Contains(at) && (best < 0 || area < best)) {  // the innermost pane
                best = area;
                direction = pane.dock_direction;
            }
        }
        return direction;
    };
    std::string dock;
    for (auto& strip : strips) {
        std::ranges::sort(strip.pages, {}, &std::pair<int, const TabPage*>::first);
        const auto direction = docked(strip.ctrl);
        dock += (dock.empty() ? "" : ",") + std::string(1, dock_letter(direction)) + std::to_string(strip.pages.size());
        for (const auto& [at, p] : strip.pages) {
            s.tabs.push_back(tab_state(p));
            if (p == current_page()) { s.activeTab = static_cast<int>(s.tabs.size()) - 1; }
        }
    }
    if (strips.size() > 1) { s.dock = dock; }
    return s;
}

// ---- accessors ----------------------------------------------------------------------------

// The folder tab being shown. On a search-results tab (or in a pane without tabs) there is none:
// callers still get a model - the nearest folder tab's, else an empty one - so nothing dereferences null.
// Commands that act on the selection check current_search_page() first (see MainFrame::register_commands).
std::shared_ptr<PaneModel> PanePanel::model_ptr() {
    if (auto* p = current_page()) { return p->model; }
    for (int i = 0; i < tab_count(); ++i) {
        if (auto* p = page_at(i)) { return p->model; }
    }
    if (!fallback_) { fallback_ = PaneModel::create({ctx_.fs, ctx_.pool, ctx_.post, ctx_.caseSensitive}); }
    return fallback_;
}
PaneModel& PanePanel::model() { return *model_ptr(); }

void PanePanel::set_show_hidden_everywhere(bool hidden, bool system) {
    for (int i = 0; i < tab_count(); ++i) {
        if (auto* p = page_at(i)) { p->model->set_show_hidden(hidden, system); }
    }
}
int PanePanel::tab_count() const { return static_cast<int>(tabs_->GetPageCount()); }
int PanePanel::active_tab() const { return tabs_->GetSelection(); }
const void* PanePanel::active_tab_id() const {
    const int sel = tabs_->GetSelection();
    return sel >= 0 ? static_cast<const void*>(tabs_->GetPage(static_cast<std::size_t>(sel))) : static_cast<const void*>(this);
}
void PanePanel::select_tab(int i) { if (i >= 0 && i < tab_count()) { tabs_->SetSelection(static_cast<std::size_t>(i)); } }
bool PanePanel::tab_locked(int i) const { auto* p = page_at(i); return p && p->locked; }
void PanePanel::navigate(const fs::path& p) {
    auto* page = current_page();
    if (page && page->locked) {
        open_tab(p, true);  // a locked tab keeps its folder; navigation opens a new tab
    } else if (page) {
        page->model->navigate(p);
    }
}

ViewMode PanePanel::view_mode() const { auto* p = current_page(); return p ? p->mode : ViewMode::Details; }

void PanePanel::set_view_mode(ViewMode m) {
    auto* page = current_page();
    if (!page || page->mode == m) {
        return;
    }
    page->mode = m;
    if (m == ViewMode::Details) {
        if (page->grid) {
            page->sizer->Detach(page->grid);
            destroy_later(page->grid);
            page->grid = nullptr;
        }
        if (!page->details) {
            page->details = new FileListView(page, page->model, ctx_);
            page->sizer->Add(page->details, 1, wxEXPAND);
            wire_page(page);
        }
    } else {
        if (page->details) {
            const auto cols = page->details->columns();
            page->sizer->Detach(page->details);
            destroy_later(page->details);
            page->details = nullptr;
            page->savedColumns = cols;
        }
        if (!page->grid) {
            page->grid = new GridView(page, page->model, ctx_, m);
            page->grid->set_icon_size(page->iconSize);
            page->sizer->Add(page->grid, 1, wxEXPAND);
            wire_page(page);
        }
        page->grid->set_mode(m);
    }
    page->Layout();
    host_.pane_changed();
}

void PanePanel::zoom_icons(int direction) {
    auto* page = current_page();
    if (page && page->grid) {
        page->iconSize = std::clamp(page->iconSize + direction * 16, 32, 256);
        page->grid->set_icon_size(page->iconSize);
        host_.pane_changed();
    }
}

void PanePanel::focus_content() { if (auto* p = current_page()) { p->content()->SetFocus(); } }
void PanePanel::begin_rename() { if (auto* p = current_page(); p && p->details) { p->details->begin_rename(); } }
void PanePanel::edit_address() { address_->begin_edit(); }
bool PanePanel::address_editing() const { return address_->editing(); }
void PanePanel::focus_filter() { filter_->SetFocus(); filter_->SelectAll(); }

std::optional<std::size_t> PanePanel::focused_row() {
    auto* p = current_page();
    if (!p) { return std::nullopt; }
    return p->details ? p->details->focused_row() : p->grid->focused_row();
}

void PanePanel::apply_columns(const std::vector<ColumnSpec>& cols) {
    for (int i = 0; i < tab_count(); ++i) {
        if (auto* p = page_at(i); p && p->details) {
            p->details->set_columns(cols);
        } else if (p) {
            p->savedColumns = cols;
        }
    }
}

std::vector<ColumnSpec> PanePanel::columns() const {
    auto* p = current_page();
    return p && p->details ? p->details->columns() : (p ? p->savedColumns : default_columns());
}

void PanePanel::refresh_all_visuals() {
    for (int i = 0; i < tab_count(); ++i) {
        if (auto* p = page_at(i)) {
            if (p->details) { p->details->refresh_visuals(); }
            if (p->grid) { p->grid->Refresh(); }
        }
    }
}

void PanePanel::rebuild_all_models_refresh() {
    for (int i = 0; i < tab_count(); ++i) {
        if (auto* p = page_at(i)) { p->model->refresh(); }
    }
}

// ---- tab operations -----------------------------------------------------------------------

void PanePanel::close_tab(int index, bool moving) {
    if (index < 0 || index >= tab_count() || (!moving && tab_locked(index))) {
        return;
    }
    if (tab_count() <= 1) {
        CallAfter([this] { host_.close_pane(this); });  // the layout decides; a single pane stays
        return;
    }
    if (auto* p = page_at(index); p && !moving) {
        closed_.push_front(tab_state(p));
        if (closed_.size() > 20) { closed_.pop_back(); }
    }
    drop_terminals(tabs_->GetPage(static_cast<std::size_t>(index)));
    tabs_->DeletePage(static_cast<std::size_t>(index));
    host_.pane_changed();
}

void PanePanel::dock_tab(int index, int direction) {
    if (index >= 0 && index < tab_count() && tab_count() > 1) {
        tabs_->Split(static_cast<std::size_t>(index), direction);
        attach_tab_strips();
        host_.pane_changed();
    }
}

void PanePanel::duplicate_tab(int index) {
    if (const auto* p = page_at(index)) {  // beside the original, with its view mode and filter
        auto ts = tab_state(p);
        ts.locked = false;
        open_tab_state(std::move(ts), true, index + 1);
    }
}

void PanePanel::toggle_lock(int index) {
    if (auto* p = page_at(index)) {
        p->locked = !p->locked;
        update_title(p);
        host_.pane_changed();
    }
}

void PanePanel::reopen_closed_tab() {
    if (closed_.empty()) {
        return;
    }
    auto ts = std::move(closed_.front());
    closed_.pop_front();
    open_tab_state(std::move(ts));
}

void PanePanel::next_tab(int delta) {
    const int n = tab_count();
    if (n > 1) {
        select_tab(((active_tab() + delta) % n + n) % n);
    }
}

int PanePanel::add_search_tab(const wxString& title, wxWindow* page) {
    page->Reparent(tabs_);
    tabs_->AddPage(page, title, true, icon_bundle("find", icon_ink()));
    return tabs_->GetPageIndex(page);
}

wxWindow* PanePanel::current_search_page() const {
    const int sel = tabs_->GetSelection();
    if (sel < 0) { return nullptr; }
    auto* w = tabs_->GetPage(static_cast<std::size_t>(sel));
    return dynamic_cast<TabPage*>(w) ? nullptr : w;
}

void PanePanel::on_page_changed(wxAuiNotebookEvent& e) {
    perf::Scope perfScope("page_changed.total");
    { perf::Scope sc("page_changed.sync_terminals"); sync_terminals(); }  // each folder tab shows its own terminals, or none
    { perf::Scope sc("page_changed.attach_tab_strips"); attach_tab_strips(); }
    e.Skip();
    if (restoring_) {
        return;
    }
    { perf::Scope sc("page_changed.sync_chrome"); sync_chrome(); }
    if (auto* p = current_page()) {
        { perf::Scope sc("page_changed.host_navigated"); host_.pane_navigated(this, true); }
        p->content()->SetFocus();
    }
    { perf::Scope sc("page_changed.host_changed"); host_.pane_changed(); }
}

// ---- chrome -------------------------------------------------------------------------------

void PanePanel::sync_chrome() {
    auto* page = current_page();
    const bool isFiles = page != nullptr;
    for (auto* b : {back_, fwd_, up_, refresh_}) {
        b->Enable(isFiles);
    }
    if (!page) {
        status_->SetLabel("");
        return;
    }
    auto& m = *page->model;
    address_->set_path(m.path());
    back_->Enable(m.history().can_back());
    fwd_->Enable(m.history().can_forward());
    up_->Enable(m.can_up());
    const bool sameFilter = filter_->GetValue() == wx_from_utf8(page->filterText);
    if (!sameFilter) {
        filter_->ChangeValue(wx_from_utf8(page->filterText));
    }
    set_filter_mode(page->filterMode);
    // Free space: queried off the UI thread (network mounts can hang), cached per folder.
    if (spacePath_ != m.path()) {
        spacePath_ = m.path();
        space_.reset();
        const auto where = m.path();
        const auto weak = alive_.token();
        host_.query_free_space(where, [this, weak, where](std::optional<SpaceInfo> s) {
            if (!weak.expired() && spacePath_ == where) {
                space_ = s;
                update_status();
            }
        });
    }
    update_status();
}

void PanePanel::update_status() {
    perf::Scope perfScope("pane.update_status");
    auto* page = current_page();
    if (!page) {
        return;
    }
    auto& m = *page->model;
    wxString s;
    if (m.loading()) {
        s = wxString::Format(wxGetTranslation("Loading... %zu item", "Loading... %zu items", static_cast<unsigned>(m.row_count())), m.row_count());
    } else if (m.filter().active()) {
        s = wxString::Format(_("%zu of %zu items"), m.row_count(), m.total_items());
    } else {
        s = wxString::Format(wxGetTranslation("%zu item", "%zu items", static_cast<unsigned>(m.row_count())), m.row_count());
    }
    if (!m.loading() && m.row_count() > 0) { s += " (" + human_size(m.shown_bytes()) + ")"; }
    if (m.selected_count() > 0) {
        s += wxString::Format(_("  |  %zu selected (%s)"), m.selected_count(), human_size(m.selected_bytes()));
    }
    if (!m.filter().error().empty()) {
        s += _("  |  invalid regular expression");
    } else if (m.filter().active()) {
        s += _("  |  filtered");
    }
    if (m.calculating_sizes()) {
        s += _("  |  Measuring folders...");
    }
    if (!page->notice.empty()) {
        s = page->notice + "  |  " + s;  // first: the label is cut at the end when the pane is narrow
    }
    if (status_->GetLabel() != s) { status_->SetLabel(s); }  // runs for every batch of a loading folder
    // The volume's free space is a property of the drive, not of this folder: a tooltip, not the line.
    const wxString tip = space_ ? wxString::Format(_("%s free on this drive"), human_size(static_cast<std::int64_t>(space_->available))) : wxString();
    if (status_->GetToolTipText() != tip) { status_->SetToolTip(tip); }
}

void PanePanel::apply_filter_from_controls() {
    auto* page = current_page();
    if (!page) {
        return;
    }
    page->filterText = utf8_from_wx(filter_->GetValue());
    page->filterMode = filterModeValue_;
    Filter f(page->filterMode, page->filterText);
    page->model->set_filter(std::move(f));
    update_status();
    host_.pane_changed();
}

void PanePanel::set_filter(FilterMode mode, const std::string& text) {
    set_filter_mode(mode);
    filter_->SetValue(wx_from_utf8(text));
}

void PanePanel::set_filter_mode(FilterMode mode) {
    filterModeValue_ = mode;
    switch (mode) {
    case FilterMode::Substring:
        filterMode_->SetLabel("abc");
        filter_->SetHint(_("Filter"));
        break;
    case FilterMode::Wildcard:
        filterMode_->SetLabel("*.*");
        filter_->SetHint(_("Filter: *.cpp;*.h"));
        break;
    case FilterMode::Regex:
        filterMode_->SetLabel(".*");
        filter_->SetHint(_("Filter: regular expression"));
        break;
    }
    filterMode_->SetToolTip(_("Filter mode: text, wildcards or regular expression (click to change)"));
}

void PanePanel::show_filter_mode_menu() {
    wxMenu menu;
    const std::pair<FilterMode, wxString> modes[] = {
        {FilterMode::Substring, _("&Text (name contains)")},
        {FilterMode::Wildcard, _("&Wildcards (*.cpp;*.h)")},
        {FilterMode::Regex, _("&Regular expression")}};
    for (const auto& [mode, label] : modes) {
        auto* item = menu.AppendRadioItem(wxID_ANY, label);
        item->Check(mode == filterModeValue_);
        menu.Bind(wxEVT_MENU, [this, mode](wxCommandEvent&) {
            set_filter_mode(mode);
            apply_filter_from_controls();
        }, item->GetId());
    }
    PopupMenu(&menu, filterMode_->GetPosition() + wxPoint(0, filterMode_->GetSize().y));
}

void PanePanel::set_active(bool active) {
    active_ = active;
    Refresh();
}

void PanePanel::show_history_menu(bool back) {
    auto* page = current_page();
    if (!page) { return; }
    const auto& h = page->model->history();
    wxMenu menu;
    std::vector<std::pair<int, std::size_t>> map;
    for (std::size_t i = 0; i < h.items().size(); ++i) {
        const bool older = i < h.position();
        if (older == back && i != h.position()) {
            const int id = static_cast<int>(map.size()) + 1;
            menu.Append(id, wx_from_utf8(qc::to_utf8(h.items()[i])));
            map.emplace_back(id, i);
        }
    }
    if (map.empty()) { return; }
    const int pick = GetPopupMenuSelectionFromUser(menu);
    for (const auto& [id, idx] : map) {
        if (id == pick) {
            page->model->navigate(page->model->history().go(idx), false);
        }
    }
}

void PanePanel::show_volume_menu() {
    const auto vols = host_.volumes();
    wxMenu menu;
    for (std::size_t i = 0; i < vols.size(); ++i) {
        const auto& v = vols[i];
        wxString label = wx_from_utf8(v.label.empty() ? qc::to_utf8(v.mount) : v.label) + "  (" +
                         wx_from_utf8(qc::to_utf8(v.mount)) + ")";
        if (v.total > 0) {
            label += wxString::Format(_("  -  %s free of %s"), human_size(static_cast<std::int64_t>(v.free)),
                                      human_size(static_cast<std::int64_t>(v.total)));
        }
        menu.Append(static_cast<int>(i) + 1, label);
    }
    if (vols.empty()) {
        menu.Append(wxID_ANY, _("(no volumes found)"))->Enable(false);
    }
    const int pick = GetPopupMenuSelectionFromUser(menu);
    if (pick >= 1 && static_cast<std::size_t>(pick) <= vols.size()) {
        navigate(vols[static_cast<std::size_t>(pick) - 1].mount);
    }
}

}  // namespace qc::ui
