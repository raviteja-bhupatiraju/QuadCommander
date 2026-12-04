#include "perf.hpp"
#include <algorithm>
#include "file_list_view.hpp"
#include "wx_all.hpp"
#ifdef __WXMSW__
#include <wx/msw/wrapcctl.h>
#endif

#include <wx/dnd.h>
#include <wx/menu.h>
#include <wx/textctrl.h>
#include <wx/utils.h>

#include "drop_util.hpp"
#include "format.hpp"
#include "qc/path_util.hpp"

namespace qc::ui {

std::vector<ColumnSpec> default_columns() {
    return {{ColumnId::Name, 280, true},      {ColumnId::Size, 90, true},
            {ColumnId::Type, 110, true},      {ColumnId::Modified, 140, true},
            {ColumnId::Created, 140, false},  {ColumnId::Attributes, 70, false},
            {ColumnId::Extension, 70, false}};
}

wxString column_title(ColumnId id) {
    switch (id) {
    case ColumnId::Name: return _("Name");
    case ColumnId::Size: return _("Size");
    case ColumnId::Type: return _("Type");
    case ColumnId::Modified: return _("Modified");
    case ColumnId::Created: return _("Created");
    case ColumnId::Attributes: return _("Attributes");
    case ColumnId::Extension: return _("Extension");
    }
    return {};
}

namespace {
SortKey sort_key_of(ColumnId id, bool& ok) {
    ok = true;
    switch (id) {
    case ColumnId::Name: return SortKey::Name;
    case ColumnId::Size: return SortKey::Size;
    case ColumnId::Type: return SortKey::Type;
    case ColumnId::Modified: return SortKey::Modified;
    case ColumnId::Created: return SortKey::Created;
    case ColumnId::Extension: return SortKey::Extension;
    case ColumnId::Attributes: break;
    }
    ok = false;
    return SortKey::Name;
}

// Receives OS drops over the list; the hovered folder row (or this folder) is the target.
class ListDropTarget : public wxFileDropTarget {
public:
    explicit ListDropTarget(FileListView& v) : v_(v) {}
    bool OnDropFiles(wxCoord x, wxCoord y, const wxArrayString& names) override {
        std::vector<std::filesystem::path> paths;
        for (const auto& n : names) {
            paths.push_back(qc::from_utf8(utf8_from_wx(n)));
        }
        auto target = v_.model().path();
        int flags = 0;
        const long row = v_.HitTest(wxPoint(x, y), flags);
        if (row >= 0 && static_cast<std::size_t>(row) < v_.model().row_count() &&
            v_.model().entry(static_cast<std::size_t>(row)).is_dir()) {
            target = v_.model().path_of(static_cast<std::size_t>(row));
        }
        clear_hilite();
        if (v_.onDropFiles) {
            v_.onDropFiles(paths, target, drop_is_move());
        }
        return true;
    }
    wxDragResult OnDragOver(wxCoord x, wxCoord y, wxDragResult def) override {
        int flags = 0;
        const long row = v_.HitTest(wxPoint(x, y), flags);
        const bool folder = row >= 0 && static_cast<std::size_t>(row) < v_.model().row_count() &&
                            v_.model().entry(static_cast<std::size_t>(row)).is_dir();
        const long newRow = folder ? row : -1;
        if (newRow != hilite_) {
            clear_hilite();
            hilite_ = newRow;
            if (hilite_ >= 0) {
                v_.SetItemState(hilite_, wxLIST_STATE_DROPHILITED, wxLIST_STATE_DROPHILITED);
            }
        }
        return drop_effect(def);
    }
    void OnLeave() override { clear_hilite(); }

private:
    void clear_hilite() {
        if (hilite_ >= 0 && hilite_ < v_.GetItemCount()) {
            v_.SetItemState(hilite_, 0, wxLIST_STATE_DROPHILITED);
        }
        hilite_ = -1;
    }
    FileListView& v_;
    long hilite_ = -1;
};
}  // namespace

FileListView::FileListView(wxWindow* parent, std::shared_ptr<PaneModel> model, ViewContext& ctx)
    : wxListView(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                 wxLC_REPORT | wxLC_VIRTUAL | wxLC_EDIT_LABELS | wxBORDER_NONE),
      model_(std::move(model)), ctx_(ctx), columns_(default_columns()) {
    SetImageList(ctx_.icons->list(), wxIMAGE_LIST_SMALL);
#ifdef __WXMSW__
    // The system's own buffered painting: no flicker, and far cheaper than a composited window.
    ListView_SetExtendedListViewStyleEx(GetHWND(), LVS_EX_DOUBLEBUFFER, LVS_EX_DOUBLEBUFFER);
#endif
    model_->add_observer(this);
    rebuild_columns();

    Bind(wxEVT_LIST_ITEM_ACTIVATED, &FileListView::on_item_activated, this);
    Bind(wxEVT_LIST_COL_CLICK, &FileListView::on_col_click, this);
    Bind(wxEVT_LIST_COL_RIGHT_CLICK, &FileListView::on_col_right, this);
    Bind(wxEVT_LIST_COL_END_DRAG, [this](wxListEvent& e) {
        const auto c = static_cast<std::size_t>(e.GetColumn());
        if (c < shown_.size()) {
            for (auto& spec : columns_) {
                if (spec.id == shown_[c]) {
                    spec.width = ToDIP(GetColumnWidth(static_cast<int>(c)));
                }
            }
            if (onColumnsChanged) {
                onColumnsChanged();
            }
        }
        e.Skip();
    });
    Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent& e) { sync_model_from_ctrl(); e.Skip(); });
    Bind(wxEVT_LIST_ITEM_DESELECTED, [this](wxListEvent& e) { sync_model_from_ctrl(); e.Skip(); });
    Bind(wxEVT_LIST_ITEM_FOCUSED, [this](wxListEvent& e) {
        const auto r = e.GetIndex();
        if (r >= 0 && static_cast<std::size_t>(r) < model_->row_count()) {
            model_->set_focus_name(std::string(model_->name(static_cast<std::size_t>(r))));
        }
        e.Skip();
    });
    Bind(wxEVT_LIST_BEGIN_DRAG, &FileListView::on_begin_drag, this);
    Bind(wxEVT_LIST_BEGIN_LABEL_EDIT, [](wxListEvent& e) { e.Skip(); });
    Bind(wxEVT_LIST_END_LABEL_EDIT, [this](wxListEvent& e) {
        e.Veto();  // virtual list: the model, not the control, owns the text
        if (e.IsEditCancelled()) {
            return;
        }
        const auto r = e.GetIndex();
        if (r >= 0 && static_cast<std::size_t>(r) < model_->row_count() && onRenamed) {
            const std::string old(model_->name(static_cast<std::size_t>(r)));
            const auto text = e.GetLabel();
            CallAfter([this, old, text] { onRenamed(old, text); });
        }
    });
    Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) {
        if (onGotFocus) {
            onGotFocus();
        }
        e.Skip();
    });
    Bind(wxEVT_CHAR_HOOK, &FileListView::on_key, this);
    Bind(wxEVT_IDLE, &FileListView::on_idle, this);
    // The generic list (GTK) draws in child windows that swallow mouse events; the native Windows list
    // delivers them to the control itself. Bind both, so middle click works everywhere.
    Bind(wxEVT_MIDDLE_DOWN, &FileListView::on_mouse, this);
    Bind(wxEVT_MOUSEWHEEL, &FileListView::on_mouse, this);
    Bind(wxEVT_AUX1_DOWN, &FileListView::on_mouse, this);
    Bind(wxEVT_AUX2_DOWN, &FileListView::on_mouse, this);
    for (auto* child : GetChildren()) {
        child->Bind(wxEVT_MIDDLE_DOWN, &FileListView::on_mouse, this);
        child->Bind(wxEVT_MOUSEWHEEL, &FileListView::on_mouse, this);
        child->Bind(wxEVT_AUX1_DOWN, &FileListView::on_mouse, this);  // mouse back button
        child->Bind(wxEVT_AUX2_DOWN, &FileListView::on_mouse, this);  // mouse forward button
    }
    Bind(wxEVT_CONTEXT_MENU, [this](wxContextMenuEvent& e) {
        auto pos = e.GetPosition();
        if (pos == wxDefaultPosition) {  // keyboard: at the focused row
            wxRect r;
            const auto f = focused_row();
            pos = ClientToScreen(f && GetItemRect(static_cast<long>(*f), r) ? wxPoint(r.x + 20, r.y + r.height / 2) : wxPoint(20, 20));
        }
        int flags = 0;
        const long row = HitTest(ScreenToClient(pos), flags);
        if (row >= 0 && !model_->is_selected(static_cast<std::size_t>(row))) {
            model_->select_only(static_cast<std::size_t>(row));
        }
        if (onContextMenu) {
            onContextMenu(pos, row >= 0);
        }
    });
    SetDropTarget(new ListDropTarget(*this));  // wx takes ownership
    on_rows_reset();  // show the model's current rows, selection and focus: no re-list needed
}

FileListView::~FileListView() { model_->remove_observer(this); }

ColumnId FileListView::column_id(long col) const {
    return col >= 0 && static_cast<std::size_t>(col) < shown_.size() ? shown_[static_cast<std::size_t>(col)]
                                                                      : ColumnId::Name;
}

void FileListView::set_columns(std::vector<ColumnSpec> cols) {
    if (cols == columns_) { return; }  // called on every navigation and tab switch: rebuilding the header flickers
    columns_ = std::move(cols);
    rebuild_columns();
}

void FileListView::rebuild_columns() {
    DeleteAllColumns();
    shown_.clear();
    long i = 0;
    for (const auto& c : columns_) {
        if (!c.visible) {
            continue;
        }
        const bool right = c.id == ColumnId::Size;
        InsertColumn(i++, column_title(c.id), right ? wxLIST_FORMAT_RIGHT : wxLIST_FORMAT_LEFT,
                     FromDIP(c.width));
        shown_.push_back(c.id);
    }
    if (shown_.empty()) {  // never leave the list without a Name column
        columns_.front().visible = true;
        rebuild_columns();
        return;
    }
    update_sort_indicator();
    cache_.clear();
    Refresh();
}

void FileListView::update_sort_indicator() {
    const auto& sort = model_->options().sort;
    for (std::size_t k = 0; k < shown_.size(); ++k) {
        bool ok = false;
        if (sort_key_of(shown_[k], ok) == sort.key && ok) {
            ShowSortIndicator(static_cast<int>(k), sort.ascending);
        }
    }
}

// ---- virtual item callbacks --------------------------------------------------------------

wxString FileListView::OnGetItemText(long item, long column) const {
    const auto row = static_cast<std::size_t>(item);
    if (item < 0 || row >= model_->row_count()) {
        return {};
    }
    const auto key = (static_cast<std::uint64_t>(row) << 8) | static_cast<std::uint64_t>(column);
    if (const auto it = cache_.find(key); it != cache_.end()) {
        return it->second;
    }
    const Entry& e = model_->entry(row);
    wxString text;
    switch (column_id(column)) {
    case ColumnId::Name: text = wx_from_utf8(model_->name(row)); break;
    case ColumnId::Size: text = e.is_dir() && !(e.flags & kSizeKnown) ? wxString() : human_size(e.size); break;
    case ColumnId::Type:
        if (e.is_dir()) {
            text = _("Folder");
        } else if (e.flags & kBroken) {
            text = _("Broken link");
        } else {
            const auto ext = model_->ext(row);
            const auto desc = ctx_.typeDescription ? ctx_.typeDescription(ext) : std::string();
            text = !desc.empty() ? wx_from_utf8(desc)
                   : ext.empty() ? _("File")
                                 : wx_from_utf8(std::string(ext)).Upper() + " " + _("File");
        }
        break;
    case ColumnId::Modified: text = format_time(e.mtime); break;
    case ColumnId::Created: text = format_time(e.ctime); break;
    case ColumnId::Attributes: text = attribute_text(e.flags); break;
    case ColumnId::Extension: text = wx_from_utf8(model_->ext(row)); break;
    }
    if (cache_.size() > 4096) {
        cache_.clear();  // small bounded cache: only visible rows matter
    }
    cache_.emplace(key, text);
    return text;
}

int FileListView::OnGetItemImage(long item) const {
    const auto row = static_cast<std::size_t>(item);
    if (item < 0 || row >= model_->row_count()) {
        return -1;
    }
    const Entry& e = model_->entry(row);
    if (e.is_dir()) {
        return IconCache::Folder;
    }
    if (e.flags & kSymlink) {
        return IconCache::Link;
    }
    if (e.flags & kExecutable) {
        return IconCache::Executable;
    }
    return ctx_.icons->index_for_ext(model_->ext(row));
}

wxItemAttr* FileListView::OnGetItemAttr(long item) const {
    const auto row = static_cast<std::size_t>(item);
    if (!ctx_.colorFor || item < 0 || row >= model_->row_count()) {
        return nullptr;
    }
    const auto c = ctx_.colorFor(model_->entry(row), model_->name(row), model_->ext(row));
    if (!c) {
        return nullptr;
    }
    attr_ = wxItemAttr();
    if (c->fg.IsOk()) {
        attr_.SetTextColour(c->fg);
    }
    if (c->bg.IsOk()) {
        attr_.SetBackgroundColour(c->bg);
    }
    return &attr_;
}

// ---- model observer -----------------------------------------------------------------------

void FileListView::on_rows_reset() {
    perf::Scope perfScope("list.rows_reset");
    const bool sameFolder = shownPath_ == model_->path();
    const std::string top = sameFolder ? topName_ : std::string();  // first visible row before the reset (kept by on_idle)
    shownPath_ = model_->path();
    update_sort_indicator();  // the sort can change without a header click (new folder, default order)
    cache_.clear();
    const long prevFocus = GetFocusedItem();  // before the count changes
    Freeze();  // one repaint for the whole reset
    SetItemCount(static_cast<long>(model_->row_count()));
    sync_ctrl_from_model(true);
    if (model_->row_count() > 0) {
        const auto& want = model_->focus_name();
        const auto focusRow = want.empty() ? std::nullopt : model_->row_of(want);
        if (focusRow) {
            Focus(static_cast<long>(*focusRow));
        } else if (!sameFolder || prevFocus < 0) {  // a new folder starts at its first row, not at the old row number
            Focus(0);
        } else {  // the focused name is gone: stay near the old position
            Focus(std::min<long>(prevFocus, static_cast<long>(model_->row_count()) - 1));
        }
        // Scroll position survives re-sorts: ensure the bottom first, then the old top row,
        // which leaves that row at the top of the viewport.
        if (const auto topRow = top.empty() ? std::nullopt : model_->row_of(top)) {
            if (GetTopItem() != static_cast<long>(*topRow)) {  // already there on a plain refresh: no jump
                EnsureVisible(static_cast<long>(model_->row_count()) - 1);
                EnsureVisible(static_cast<long>(*topRow));
            }
        } else if (focusRow || !sameFolder) {
            EnsureVisible(static_cast<long>(focusRow.value_or(0)));
        }
    }
    Thaw();
    topIndex_ = -1;  // on_idle takes the top row of what is shown now
    refresh_visible();
}

void FileListView::refresh_visible() {
    if (GetItemCount() <= 0) { return; }  // an empty list has no range to refresh
    const long top = GetTopItem();
    RefreshItems(top, std::min<long>(GetItemCount() - 1, top + GetCountPerPage() + 1));
}

void FileListView::on_rows_appended(std::size_t) {
    SetItemCount(static_cast<long>(model_->row_count()));
}

void FileListView::on_selection_changed() {
    if (!syncing_) {
        sync_ctrl_from_model();
    }
}

// Brings the control's selection in line with the model by changing only the rows that differ:
// every SetItemState is a message to the native list (and a repaint), so a click in a big folder
// must not rewrite thousands of rows.
void FileListView::sync_ctrl_from_model(bool full) {
    perf::Scope perfScope("list.sync_ctrl_from_model");
    syncing_ = true;
    const auto n = model_->row_count();
    const auto wanted = model_->selected_count();
    const auto select = [&](long row, bool on) { SetItemState(row, on ? wxLIST_STATE_SELECTED : 0, wxLIST_STATE_SELECTED); };
    if (full || applied_.size() != n) {
        select(-1, false);
        applied_.assign(n, 0);
    }
    if (wanted == 0) {
        if (std::ranges::find(applied_, 1) != applied_.end()) { select(-1, false); }
        std::ranges::fill(applied_, 0);
    } else if (wanted >= n) {
        if (std::ranges::find(applied_, 0) != applied_.end()) { select(-1, true); }
        std::ranges::fill(applied_, 1);
    } else {
        std::vector<std::size_t> changes;
        for (std::size_t r = 0; r < n; ++r) {
            if (model_->is_selected(r) != (applied_[r] != 0)) { changes.push_back(r); }
        }
        if (changes.size() > 256) {  // a big change: clear and set once is cheaper than row by row
            select(-1, false);
            std::ranges::fill(applied_, 0);
            for (std::size_t r = 0; r < n; ++r) {
                if (model_->is_selected(r)) { select(static_cast<long>(r), true); applied_[r] = 1; }
            }
        } else {
            for (const auto r : changes) {
                const bool on = !applied_[r];
                select(static_cast<long>(r), on);
                applied_[r] = on;
            }
        }
    }
    syncing_ = false;
}

void FileListView::sync_model_from_ctrl() {
    if (syncing_ || syncPending_) {
        return;
    }
    syncPending_ = true;  // coalesce bursts (select-all fires one event per row on some backends)
    CallAfter([this] {
        syncPending_ = false;
        perf::Scope perfScope("list.sync_model_from_ctrl");
        std::vector<std::string> names;
        for (long i = GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED); i != -1;
             i = GetNextItem(i, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED)) {
            if (static_cast<std::size_t>(i) < model_->row_count()) {
                names.emplace_back(model_->name(static_cast<std::size_t>(i)));
            }
        }
        applied_.assign(model_->row_count(), 0);  // the control is the truth after a user gesture
        for (long i = GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED); i != -1;
             i = GetNextItem(i, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED)) {
            if (static_cast<std::size_t>(i) < applied_.size()) { applied_[static_cast<std::size_t>(i)] = 1; }
        }
        syncing_ = true;
        model_->select_names(names);
        syncing_ = false;
    });
}

std::optional<std::size_t> FileListView::focused_row() const {
    const auto f = GetFocusedItem();
    if (f >= 0 && static_cast<std::size_t>(f) < model_->row_count()) {
        return static_cast<std::size_t>(f);
    }
    return std::nullopt;
}

void FileListView::focus_row(std::size_t row) {
    if (row < model_->row_count()) {
        Focus(static_cast<long>(row));
        EnsureVisible(static_cast<long>(row));
    }
}

void FileListView::refresh_visuals() {
    cache_.clear();
    refresh_visible();
}

// ---- interaction --------------------------------------------------------------------------

void FileListView::activate_focused() {
    if (const auto r = focused_row()) {
        const Entry& e = model_->entry(*r);
        const auto p = model_->path_of(*r);
        if (e.is_dir()) {
            model_->navigate(p);
        } else if (onOpenFile) {
            onOpenFile(p);
        }
    }
}

void FileListView::on_item_activated(wxListEvent& e) {
    const auto r = static_cast<std::size_t>(e.GetIndex());
    if (r >= model_->row_count()) {
        return;
    }
    const Entry& entry = model_->entry(r);
    if (entry.is_dir()) {
        model_->navigate(model_->path_of(r));
    } else if (onOpenFile) {
        onOpenFile(model_->path_of(r));
    }
}

void FileListView::on_col_click(wxListEvent& e) {
    bool ok = false;
    const auto key = sort_key_of(column_id(e.GetColumn()), ok);
    if (ok) {
        model_->toggle_sort(key);
        rebuild_columns();  // refreshes the sort indicator
        if (onColumnsChanged) {
            onColumnsChanged();
        }
    }
}

void FileListView::on_col_right(wxListEvent&) {
    wxMenu menu;
    for (std::size_t i = 0; i < columns_.size(); ++i) {
        auto* item = menu.AppendCheckItem(static_cast<int>(i) + 1, column_title(columns_[i].id));
        item->Check(columns_[i].visible);
        if (columns_[i].id == ColumnId::Name) {
            item->Enable(false);
        }
    }
    const int pick = GetPopupMenuSelectionFromUser(menu);
    if (pick >= 1) {
        auto& c = columns_[static_cast<std::size_t>(pick) - 1];
        c.visible = !c.visible;
        rebuild_columns();
        if (onColumnsChanged) {
            onColumnsChanged();
        }
    }
}

void FileListView::on_key(wxKeyEvent& e) {
    // Plain navigation keys are handled here; Ctrl/Alt shortcuts go through the registry.
    const int code = e.GetKeyCode();
    if (e.CmdDown() || e.AltDown()) {
        e.Skip();
        return;
    }
    if (code == WXK_RETURN || code == WXK_NUMPAD_ENTER) {
        activate_focused();
        return;
    }
    if (code == WXK_BACK) {
        model_->up();
        return;
    }
    const int uni = e.GetUnicodeKey();
    const bool prefixActive = !typeAhead_.empty() && wxGetLocalTimeMillis() - typeAheadAt_ <= 1000;
    if ((code == WXK_INSERT || (uni == ' ' && !prefixActive)) && focused_row()) {
        // Insert marks the row and moves down (like Total Commander); Space marks it where it is.
        const auto row = *focused_row();
        model_->toggle(row);
        if (code == WXK_INSERT && row + 1 < model_->row_count()) { focus_row(row + 1); }
        return;
    }
    if (uni != WXK_NONE && uni >= 32 && uni != WXK_DELETE && !e.MetaDown()) {  // Shift is fine: capitals and symbols
        // Type-ahead find: a pause of more than a second starts a new prefix.
        const auto now = wxGetLocalTimeMillis();
        if (now - typeAheadAt_ > 1000) {
            typeAhead_.clear();
        }
        typeAheadAt_ = now;
        typeAhead_ += utf8_from_wx(wxString(static_cast<wxChar>(uni)));
        const auto from = focused_row().value_or(0);
        if (const auto hit = model_->find_prefix(typeAhead_, typeAhead_.size() > 1 ? from : from + 1)) {
            model_->select_only(*hit);
            focus_row(*hit);
        }
        return;
    }
    e.Skip();
}

void FileListView::on_mouse(wxMouseEvent& e) {
    if (e.GetEventType() == wxEVT_AUX1_DOWN) { model_->back(); return; }
    if (e.GetEventType() == wxEVT_AUX2_DOWN) { model_->forward(); return; }
    if (e.GetEventType() == wxEVT_MOUSEWHEEL && e.CmdDown()) {
        if (onZoom) {
            onZoom(e.GetWheelRotation() > 0 ? 1 : -1);
        }
        return;
    }
    if (e.GetEventType() == wxEVT_MIDDLE_DOWN) {
        int flags = 0;
        auto* src = dynamic_cast<wxWindow*>(e.GetEventObject());
        const wxPoint pt = src ? ScreenToClient(src->ClientToScreen(e.GetPosition())) : e.GetPosition();
        const long row = HitTest(pt, flags);
        if (row >= 0 && static_cast<std::size_t>(row) < model_->row_count() &&
            model_->entry(static_cast<std::size_t>(row)).is_dir() && onOpenInNewTab) {
            onOpenInNewTab(model_->path_of(static_cast<std::size_t>(row)));
            return;
        }
    }
    e.Skip();
}

void FileListView::begin_rename() {
    const auto r = focused_row();
    if (!r) {
        return;
    }
    EditLabel(static_cast<long>(*r));
    if (auto* text = GetEditControl()) {
        // Select the base name only, so typing replaces "report" in "report.pdf".
        const wxString full = text->GetValue();
        const auto dot = full.rfind('.');
        const bool isDir = model_->entry(*r).is_dir();
        if (!isDir && dot != wxString::npos && dot > 0) {
            text->SetSelection(0, static_cast<long>(dot));
        } else {
            text->SelectAll();
        }
    }
}

void FileListView::on_begin_drag(wxListEvent&) {
    const auto paths = model_->selected_paths();
    if (paths.empty()) {
        return;
    }
    wxFileDataObject data;
    for (const auto& p : paths) {
        data.AddFile(wx_from_utf8(qc::to_utf8(p)));
    }
    wxDropSource source(data, this);
    source.DoDragDrop(wxDrag_AllowMove);
    // The drop target (inside or outside the app) performs the copy or move itself.
}

void FileListView::on_idle(wxIdleEvent& e) {
    perf::Scope perfScope("list.idle");
    if (!IsShownOnScreen()) { e.Skip(); return; }  // hidden tabs and workspaces have nothing to do
    if (const auto t = GetTopItem(); t >= 0 && t != topIndex_ && static_cast<std::size_t>(t) < model_->row_count()) {
        topIndex_ = t;  // the name is copied only when the list has scrolled
        topName_ = std::string(model_->name(static_cast<std::size_t>(t)));
    }
    if (ctx_.icons->has_pending()) {
        if (ctx_.icons->process_pending(6) && GetItemCount() > 0) {  // an empty list has no range to refresh
            // Repaint only the visible rows (with background): a bare Refresh(false) on the native list
            // can leave parts of old rows drawn under the new ones.
            refresh_visible();
        }
        e.RequestMore(ctx_.icons->has_pending());
    }
    e.Skip();
}

}  // namespace qc::ui
