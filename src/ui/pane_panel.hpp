// One of the (up to four) panes: address bar, navigation buttons, volume menu, tabs, filter box
// and status line. All state is per pane: path, history, view mode, sort, filter, selection, tabs.
#pragma once
#include "alive.hpp"
#include <wx/panel.h>
#include <wx/timer.h>

#include <deque>
#include <filesystem>
#include <functional>
#include <optional>
#include <map>
#include <memory>
#include <set>
#include <vector>

#include "address_bar.hpp"
#include "file_list_view.hpp"
#include "folder_tree.hpp"
#include "grid_view.hpp"
#include "qc/platform/platform.hpp"
#include "qc/session.hpp"

class wxAuiNotebook;
class wxAuiTabCtrl;
class wxAuiNotebookEvent;
class wxButton;
class wxChoice;
class wxStaticText;
class wxTextCtrl;
class wxSplitterWindow;

namespace qc::ui {

class FlatSplitter;
class TerminalDock;

class PanePanel;

struct TabState {
    std::filesystem::path path;
    bool locked = false;
    ViewMode mode = ViewMode::Details;
    SortSpec sort;
    std::string filterText;
    FilterMode filterMode = FilterMode::Substring;
    std::vector<ColumnSpec> columns = default_columns();
    int iconSize = 96;
    std::vector<qc::TerminalState> terminals;  // restarted when the tab is shown (see PanePanel::restore)
    bool terminalShown = false;
};

struct PaneState {
    std::vector<TabState> tabs;
    int activeTab = 0;
    bool showTree = false;  // per-pane tree mode
    std::string dock;       // tab strip arrangement (the tab notebook's perspective)
};

// Services the frame provides to its panes.
class PaneHost {
public:
    virtual ~PaneHost() = default;
    virtual void pane_activated(PanePanel* pane) = 0;
    virtual void pane_navigated(PanePanel* pane, bool tabSwitch = false) = 0;  // active tab's path changed (or another tab was selected)
    virtual void pane_changed() = 0;                   // something worth persisting changed
    virtual void selection_changed(PanePanel* pane) = 0;
    virtual void show_context_menu(PanePanel* pane, wxPoint screenPos, bool onItem) = 0;
    virtual void open_file(const std::filesystem::path& file) = 0;
    virtual void drop_files(PanePanel* pane, const std::vector<std::filesystem::path>& paths,
                            const std::filesystem::path& dest, bool move) = 0;
    virtual void rename_item(PanePanel* pane, const std::string& oldName, const wxString& newName) = 0;
    virtual std::vector<Volume> volumes() = 0;  // cached; never blocks
    virtual void query_free_space(const std::filesystem::path& p, std::function<void(std::optional<SpaceInfo>)> cb) = 0;
    virtual void tab_menu(PanePanel* pane, int tabIndex, wxPoint screenPos) = 0;
    virtual void pane_zoomed(PanePanel* pane, int direction) = 0;
    virtual void terminal_resized(int sizeDip) = 0;  // the user sized a pane's terminal area: remember it for next time
    virtual void close_pane(PanePanel* pane) = 0;    // its last tab was closed: switch to a smaller layout
    virtual PanePanel* pane_at(wxPoint screenPt) = 0;  // the visible pane under a screen point
};

class PanePanel : public wxPanel {
public:
    PanePanel(wxWindow* parent, ViewContext& ctx, PaneHost& host, int index);
    ~PanePanel() override;

    int index() const noexcept { return index_; }
    std::weak_ptr<void> alive_token() const { return alive_.token(); }  // for work that finishes on another thread
    void restore(const PaneState& s, std::function<std::string(const std::filesystem::path&)> fallback = {});
    PaneState state() const;
    void set_active(bool active);
    bool active() const noexcept { return active_; }

    // ---- current tab
    PaneModel& model();
    void set_show_hidden_everywhere(bool hidden, bool system);  // every folder tab, not only the visible one
    std::shared_ptr<PaneModel> model_ptr();
    const std::filesystem::path& path() const { return const_cast<PanePanel*>(this)->model().path(); }
    void navigate(const std::filesystem::path& p);
    ViewMode view_mode() const;
    void set_view_mode(ViewMode m);
    void zoom_icons(int direction);
    void focus_content();
    void begin_rename();
    void edit_address();
    bool address_editing() const;
    void focus_filter();
    void set_filter(FilterMode mode, const std::string& text);
    void apply_columns(const std::vector<ColumnSpec>& cols);
    std::vector<ColumnSpec> columns() const;
    void refresh_all_visuals();
    void rebuild_all_models_refresh();
    std::optional<std::size_t> focused_row();

    // ---- tabs
    int tab_count() const;
    int active_tab() const;
    // Docks a tab beside the others inside this pane (what dragging a tab to the pane edge does).
    void dock_tab(int index, int direction);  // wxLEFT/wxRIGHT/wxTOP/wxBOTTOM
    const void* active_tab_id() const;  // identifies the active folder tab until it is closed
    // `at`: notebook position of the new tab (-1 = after the last one).
    int open_tab(const std::filesystem::path& p, bool select = true, int at = -1);
    int open_tab_state(TabState ts, bool select = true, int at = -1);
    // Closing the last tab closes the pane (when the layout has more than one). `moving`: the tab
    // lives on in another pane, so locks do not apply and it is not offered by "reopen closed tab".
    void close_tab(int index, bool moving = false);
    void release_tabs();  // the pane is going away: its folder tabs' terminals end

    // ---- integrated terminal: inside this pane, under its folder tabs; one set per folder tab
    bool toggle_terminal();  // show/hide the current folder tab's terminals (starts one if none)
    bool new_terminal(const std::string& shell = {}, const wxString& label = {});  // "" = the default shell
    bool terminal_visible() const noexcept { return terminalShown_; }
    int terminal_count() const;
    std::optional<TabState> tab_state_at(int index) const;  // folder tabs only
    void duplicate_tab(int index);
    void toggle_lock(int index);
    bool tab_locked(int index) const;
    void reopen_closed_tab();
    void next_tab(int delta);
    int add_search_tab(const wxString& title, wxWindow* page);  // search results etc.
    void select_tab(int index);
    wxWindow* current_search_page() const;

    PaneHost& host() { return host_; }
    ViewContext& context() { return ctx_; }
    void sync_chrome();  // update address bar, buttons, status after the active model changed

private:
    Alive alive_;
    struct TabPage;
    TabPage* page_at(int index) const;
    TabPage* current_page() const;
    TabPage* make_page(const TabState& ts);
    void wire_page(TabPage* page);
    void update_status();
    void update_title(TabPage* page);
    void on_page_changed(wxAuiNotebookEvent& e);
    void show_history_menu(bool back);
    void show_volume_menu();
    void apply_filter_from_controls();
    void set_filter_mode(FilterMode mode);
    void show_filter_mode_menu();
    void attach_tab_strips();  // every tab strip of the notebook: drop target, double-click, tab drags
    void finish_tab_drag(wxPoint screenPt);
public:
    // Notebook position for a tab dropped at `screenPt` (-1 = at the end); nothing when the point
    // is not over this pane's tab bar.
    std::optional<int> strip_insert_index(wxPoint screenPt) const;

private:
    struct InsertSpot {
        wxAuiTabCtrl* strip;
        int index;          // notebook position (-1 = at the end)
        wxWindow* page;     // the tab the new one goes next to (null on an empty strip)
        bool before;        // before `page`, else after it
    };
    std::optional<InsertSpot> insert_spot(wxPoint screenPt) const;
    void show_insert_hint(const std::optional<InsertSpot>& spot);  // nullopt clears it
    void track_tab_drag(wxPoint screenPt);
    TabState tab_state(const TabPage* page) const;
    friend class TabObserver;

    ViewContext& ctx_;
    PaneHost& host_;
    int index_;
    bool active_ = false;
    wxButton *back_, *fwd_, *up_, *refresh_, *volumes_;
    AddressBar* address_;
    wxAuiNotebook* tabs_;
    wxTextCtrl* filter_;
    wxButton* filterMode_;  // shows the mode; click for a menu
    FilterMode filterModeValue_ = FilterMode::Substring;
    wxStaticText* status_;
    std::optional<SpaceInfo> space_;
    std::filesystem::path spacePath_;
    std::deque<TabState> closed_;
    wxWindow* draggedPage_ = nullptr;
    // Terminals: body_ splits the folder tabs from termHost_, which stacks one dock per folder tab.
    FlatSplitter* body_ = nullptr;
    wxPanel* termHost_ = nullptr;
    std::map<const void*, TerminalDock*> terminals_;
    std::set<const void*> terminalWanted_;  // folder tabs whose terminals were left open
    struct PendingTerminals {
        std::vector<qc::TerminalState> specs;
        bool shown = false;
    };
    std::map<const void*, PendingTerminals> pending_;  // restored tabs whose terminals start when first shown
    bool start_pending(const void* tabId);
    // Tabs docked side by side are rebuilt once the pane has its real size: split while it is still
    // unsized and the strips come out collapsed (invisible until the next dock re-lays them out).
    wxTimer noticeTimer_;  // clears the status-line error message
    std::shared_ptr<PaneModel> fallback_;  // answers model() when no folder tab exists
    std::string pendingDock_;
    void apply_pending_dock();
public:
    bool dock_pending() const noexcept { return !pendingDock_.empty(); }
private:
    bool terminalShown_ = false;
    int terminalSizeDip_ = 0;               // 0 = take ctx_.terminalSizeDip
    TerminalDock* dock_for(const void* tabId) const;
    void show_terminals(bool show, bool evenIfEmpty = false);
    void sync_terminals();                  // after a folder-tab switch
    void drop_terminals(const void* tabId);
    void show_shell_menu(wxPoint screen);  // tab being dragged (between BEGIN_DRAG and the mouse release)
    PanePanel* hintPane_ = nullptr;    // pane showing where the dragged tab would land
    bool restoring_ = false;
};

}  // namespace qc::ui
