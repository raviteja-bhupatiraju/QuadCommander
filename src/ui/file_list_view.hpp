// Details view: a virtual wxListCtrl bound to a PaneModel. Chosen over wxDataViewCtrl because the
// generic report list handles 100k virtual rows cheaply on all three backends (docs/DECISIONS.md).
#pragma once
#include <wx/listctrl.h>
#include <wx/timer.h>

#include <functional>
#include <unordered_map>

#include "qc/pane_model.hpp"
#include "view_context.hpp"

namespace qc::ui {

class FileListView : public wxListView, public PaneObserver {
public:
    FileListView(wxWindow* parent, std::shared_ptr<PaneModel> model, ViewContext& ctx);
    ~FileListView() override;

    PaneModel& model() { return *model_; }
    const std::shared_ptr<PaneModel>& model_ptr() const { return model_; }

    void set_columns(std::vector<ColumnSpec> cols);
    const std::vector<ColumnSpec>& columns() const { return columns_; }
    void begin_rename();
    void activate_focused();
    void focus_row(std::size_t row);
    void refresh_visuals();  // after colour rules / theme / icon changes
    std::optional<std::size_t> focused_row() const;

    // Callbacks wired by the pane panel.
    std::function<void()> onGotFocus;
    std::function<void(const std::filesystem::path&)> onOpenInNewTab;
    std::function<void(const std::filesystem::path& file)> onOpenFile;
    std::function<void(wxPoint screenPos, bool onItem)> onContextMenu;
    std::function<void(const std::string& oldName, const wxString& newName)> onRenamed;
    std::function<void(const std::vector<std::filesystem::path>&, const std::filesystem::path& target,
                       bool move)> onDropFiles;
    std::function<void()> onColumnsChanged;
    std::function<void(int)> onZoom;  // Ctrl+wheel

    // PaneObserver
    void on_rows_reset() override;
    void on_rows_appended(std::size_t n) override;
    void on_selection_changed() override;

    wxString OnGetItemText(long item, long column) const override;
    int OnGetItemImage(long item) const override;
    wxItemAttr* OnGetItemAttr(long item) const override;

private:
    void rebuild_columns();
    void update_sort_indicator();
    void sync_model_from_ctrl();
    void sync_ctrl_from_model(bool full = false);  // incremental unless `full` (the rows were replaced)
    void refresh_visible();                        // repaint the rows on screen only
    void on_item_activated(wxListEvent& e);
    void on_col_click(wxListEvent& e);
    void on_col_right(wxListEvent& e);
    void on_key(wxKeyEvent& e);
    void on_mouse(wxMouseEvent& e);
    void on_begin_drag(wxListEvent& e);
    void on_idle(wxIdleEvent& e);
    ColumnId column_id(long col) const;

    std::shared_ptr<PaneModel> model_;
    ViewContext& ctx_;
    std::vector<ColumnSpec> columns_;
    std::vector<ColumnId> shown_;
    bool syncing_ = false;
    std::vector<char> applied_;  // rows the control currently shows selected (what sync last set or read)
    bool syncPending_ = false;
    std::string typeAhead_;
    wxLongLong typeAheadAt_ = 0;
    mutable wxItemAttr attr_;
    mutable std::unordered_map<std::uint64_t, wxString> cache_;  // lazily formatted cells
    std::string topName_;
    std::filesystem::path shownPath_;  // the folder the rows belong to
    long topIndex_ = -1;  // the row topName_ was taken from
};

}  // namespace qc::ui
