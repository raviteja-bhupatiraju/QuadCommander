// The main window: menus, toolbar, favorites bar, folder tree, the pane area, progress panel,
// and every command. Menus, toolbar, context menus and accelerators dispatch through the
// CommandRegistry so each feature has one code path.
#pragma once
#include <optional>
#include <wx/frame.h>
#include <wx/fswatcher.h>
#include <wx/timer.h>

#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <exception>
#include <set>

#include "qc/log.hpp"

#include "app_context.hpp"
#include "commands.hpp"
#include "folder_tree.hpp"
#include "icon_cache.hpp"
#include "pane_area.hpp"
#include "pane_panel.hpp"
#include "progress_panel.hpp"
#include "shortcuts_dialog.hpp"
#include "title_bar.hpp"
#include "workspace_tabs.hpp"
#include "qc/workspaces.hpp"
#include "qc/workspace_store.hpp"
#include "qc/platform/volume_monitor.hpp"
#include "qc/undo.hpp"
#include "flat_splitter.hpp"
#include "state_button.hpp"
#include "terminal_dock.hpp"
#include "terminal_panel.hpp"
#include "tool_dialogs.hpp"
#include "view_context.hpp"

class wxSplitterWindow;
class wxToolBar;
class wxChoice;
class wxPanel;

namespace qc::app {

// Runs `f` once on the UI thread after `ms` milliseconds.
void call_later(int ms, std::function<void()> f);

class MainFrame : public wxFrame, public ui::PaneHost {
public:
#ifdef __WXMSW__
    WXLRESULT MSWWindowProc(WXUINT msg, WXWPARAM wParam, WXLPARAM lParam) override;
    // While the window is being dragged, a change of screen scale (DPI) is held back and applied once
    // when it is dropped: applying it re-scales and re-lays-out every control, and Windows can ask for
    // it again and again as the window moves over screens of different scale.
    bool inMoveLoop_ = false;
    struct PendingDpi {
        WXWPARAM wParam;
        long rect[4];  // left, top, right, bottom: the size Windows suggests at the new scale
    };
    std::optional<PendingDpi> pendingDpi_;
    // Keys for an embedded console skip the app's shortcuts (menu or accelerator table).
    bool MSWTranslateMessage(WXMSG* msg) override;
#endif
    MainFrame(AppContext& app, Session session);
    ~MainFrame() override;

    // ---- external entry points
    void open_paths(const std::vector<std::string>& paths);  // command line / second instance
    Session capture_session() const;
    void apply_session(const Session& s, bool placeWindow = true);
    void refresh_workspace_ui();
    WorkspaceStore& saved_workspaces() { return savedWorkspaces_; }
    std::string shortcut_for(const std::string& id) const { return shortcuts_.shortcut_of(id); }
    void switch_to_workspace(const std::string& name) { open_workspace(name); }
    // What startup does: compare the setup with the active workspace's file again.
    void recheck_workspace_against_file() { rebase_workspace(); on_workspace_timer(); }
    const Workspaces& workspaces() const { return workspaces_; }
    void select_workspace(std::size_t i) { switch_workspace(i); }
    void close_workspace_tab(std::size_t i) { close_workspace(i); }
    void place_window(const WindowGeometry& g);
    void save_session_now();
    void apply_settings();           // after the settings dialog or an import
    bool confirm_exit_with_jobs();

    // ---- access for the self-test
    ui::CommandRegistry& commands() { return commands_; }
    ui::PanePanel& pane(std::size_t i) { return *panes_[i]; }
    std::size_t active_index() const { return active_; }
    LayoutKind layout() const { return layout_; }
    ui::ViewContext& view_context() { return ctx_; }
    OperationQueue& queue() { return *app_.queue; }
    UndoJournal& undo_journal() { return undo_; }
    void activate_pane(std::size_t i);
    ui::PanePanel& active() { return *panes_[active_]; }
    ui::PaneArea& area() { return *area_; }
    int tree_width_dip() { return showTree_ ? ToDIP(treeSplit_->GetSashPosition()) : treeWidthDip_; }
    bool watching() const { return watchOk_; }
    bool terminal_visible() { return active().terminal_visible(); }
    int terminal_count_for_active() { return active().terminal_count(); }

    // ---- ui::PaneHost
    void pane_activated(ui::PanePanel* pane) override;
    void pane_navigated(ui::PanePanel* pane, bool tabSwitch = false) override;
    void pane_changed() override;
    void selection_changed(ui::PanePanel* pane) override;
    void show_context_menu(ui::PanePanel* pane, wxPoint screenPos, bool onItem) override;
    void open_file(const std::filesystem::path& file) override;
    void drop_files(ui::PanePanel* pane, const std::vector<std::filesystem::path>& paths,
                    const std::filesystem::path& dest, bool move) override;
    void rename_item(ui::PanePanel* pane, const std::string& oldName, const wxString& newName) override;
    std::vector<Volume> volumes() override;
    void query_free_space(const std::filesystem::path& p, std::function<void(std::optional<SpaceInfo>)> cb) override;
    void tab_menu(ui::PanePanel* pane, int tabIndex, wxPoint screenPos) override;
    void pane_zoomed(ui::PanePanel* pane, int direction) override;
    void terminal_resized(int sizeDip) override;
    void close_pane(ui::PanePanel* pane) override;
    ui::PanePanel* pane_at(wxPoint screenPt) override;

private:
    // construction
    void register_commands();
    void add(const std::string& id, const wxString& label, const std::string& icon, const std::string& shortcut,
             std::function<void()> run, std::function<bool()> enabled = {}, std::function<bool()> checked = {});
    void build_menus();
    void build_toolbar();
    void build_favorites_bar();
    void refresh_dynamic_menus();
    void on_char_hook(wxKeyEvent& e);
    wxMenu* make_menu(const std::vector<std::string>& ids);
    wxString with_shortcut(wxString label, const std::string& commandId) const;  // appends the current shortcut as a hint
    std::vector<ui::ShortcutGroup> shortcut_groups() const;

    // layout / panes
    void set_layout(LayoutKind kind);
    void apply_layout();
    std::vector<ui::PanePanel*> visible_panes() const;
    ui::PanePanel* other_pane();
    ui::PanePanel* pick_target_pane(bool ask);
    void swap_panes();
    void toggle_maximize();
    void update_title();
    void update_tree_follow();

    // file operations (main_frame_ops.cpp)
    void start_operation(OpKind kind, std::vector<std::filesystem::path> sources, std::filesystem::path dest);
    void on_plan_ready(OpKind kind, std::shared_ptr<Plan> plan, std::string title);
    void on_job_finished(JobId id, const JobSummary& s);
    void show_job_errors(JobId id);
    void delete_selection(bool permanent);
    void copy_move_to(bool move, bool ask);
    void clipboard_copy(bool cut);
    void clipboard_paste(bool forceMove);
    void new_folder();
    void new_file();
    void create_link(bool hard);
    void batch_rename();
    void show_properties();
    void open_with();
    void undo_last();
    void run_search();
    void export_listing_to_file(ui::ExportFormat fmt);
    void print_listing();
    void refresh_panes(bool all);
    void after_refresh_rename(ui::PanePanel* pane, std::string name);
    void report_error(const wxString& what, std::error_code ec);
    std::vector<std::filesystem::path> selection_or_focus();
    template <class F>
    void on_pool(F&& f);

    // navigation helpers
    void go_to_known(int which);
    void add_favorite();
    void save_layout_file();
    void load_layout_file();
    void sync_navigation_from(ui::PanePanel* pane);
    void save_workspace_as();
    void save_workspace();
    void manage_workspaces();
    void set_tree_visible(bool visible);
    void apply_panels(const PanelState& p);
    void toggle_terminal();
    void new_terminal_tab();
    void note_setup_changed();
    void on_workspace_timer();
    void rebase_workspace();             // re-reads the active workspace's file as the "saved" reference
    Session as_applied(Session s) const;
    bool confirm_leave_workspace();      // unsaved changes: save, discard or cancel (false)

    // open workspaces, shown as tabs
    void open_workspace(const std::string& name);     // a saved one; switches to it if it is open already
    void rename_workspace(std::size_t i);  // asks for the name
public:
    bool rename_workspace_to(std::size_t i, const std::string& name);  // false: name taken or saving failed
private:
    void switch_workspace(std::size_t i);
    void close_workspace(std::size_t i);
    void park_current_workspace();                    // the live setup goes into its workspace
    void reload_current_workspace();                  // applies the active workspace's parked setup again
    // Puts the active workspace's pane set on screen in place of `outgoing` (built from its parked
    // setup the first time).
    struct PaneView;
    void show_current_workspace(PaneView outgoing);
    void preload_workspace_views(std::size_t from);   // builds the hidden pane sets after startup, one per timer step
    bool confirm_workspace_changes(std::size_t i);    // save / discard / cancel (false) for one workspace
    void restore_workspaces();
    void save_workspaces();
    void refresh_workspace_tabs();
    void wire_workspace_tabs();
    void show_workspace_menu(std::size_t i, wxPoint screen);
    void show_open_workspace_menu(wxPoint screen);

    // watching / volumes
    void update_watches();
    void on_fs_event(wxFileSystemWatcherEvent& e);
    void flush_dirty();
    void poll_volumes();

    // persistence helpers
    void remember_folder_view(ui::PanePanel* pane);
    void apply_remembered_view(ui::PanePanel* pane);

    AppContext& app_;
    ui::IconCache icons_;
    ui::ViewContext ctx_;
    ui::CommandRegistry commands_;
    ui::ShortcutMap shortcuts_;
    std::vector<ui::PanePanel*> panes_;
    ui::PaneArea* area_ = nullptr;
    ui::FolderTree* tree_ = nullptr;
    ui::FlatSplitter* treeSplit_ = nullptr;
    wxPanel* treeHolder_ = nullptr;
    wxPanel* favBar_ = nullptr;
    wxToolBar* toolbar_ = nullptr;
    ui::PreviewPanel* preview_ = nullptr;
    ui::FlatSplitter* rightSplit_ = nullptr;  // holds the panes (and the preview beside them)
    wxPanel* topPanel_ = nullptr;
    std::string lastSavedSession_;  // the session text last written: the autosave skips an unchanged one
    int treeWidthDip_ = 200, terminalHeightDip_ = 260;  // last sizes, kept while a panel is hidden
    ui::ProgressPanel* progress_ = nullptr;
    wxMenu *goMenu_ = nullptr, *favMenu_ = nullptr;
    LayoutKind layout_ = LayoutKind::Grid4;
    std::vector<double> fractions_;
    std::size_t active_ = 0;
    int maximized_ = -1;
    bool showTree_ = true, showPreview_ = false, syncNav_ = false, restoring_ = false;
    std::map<std::size_t, std::filesystem::path> syncBase_;
    bool inSync_ = false;

    WorkspaceStore savedWorkspaces_;
    Session baseline_;          // the active workspace's file, as applying it would set things up
    bool setupDirty_ = false;   // the setup differs from the active workspace's file
    bool hasBaseline_ = false;  // baseline_ holds the active workspace's saved setup
    wxTimer workspaceTimer_;
    Workspaces workspaces_;
    // One open workspace's panes: kept alive while another is on screen, so switching back is
    // instant (folders, scroll positions and selections stay).
    struct PaneView {
        ui::PaneArea* area = nullptr;
        std::vector<ui::PanePanel*> panes;
        LayoutKind layout = LayoutKind::Grid4;
        std::vector<double> fractions;
        std::size_t active = 0;
        int maximized = -1;
        PanelState panels;
    };
    std::map<std::uint64_t, PaneView> views_;  // pane sets of the open workspaces not on screen
    PaneView take_current_view();               // detaches the on-screen set from the members
    PanelState put_view(PaneView v);            // makes `v` the members' set; returns its panels
    PaneView make_view();                       // a new, hidden, empty set
    void build_hidden_view(const Workspace& w); // views_[w.id] from its parked setup
    void discard_view(PaneView v);              // its tabs end; the windows go a little later
    std::vector<ui::PanePanel*> all_panes() const;  // every set, on screen or not
    bool is_current_pane(const ui::PanePanel* p) const;
    PanelState current_panels() const;
    void apply_panes(const Session& s);         // panes, layout fields and active pane only
    ui::WorkspaceTabs* workspaceTabs_ = nullptr;
    // Title-bar mode (Windows): no system caption or menu bar; menus, workspace tabs and the
    // window buttons live in titleBar_, shortcuts in an accelerator table.
    bool titleMode_ = false;
    ui::TitleBar* titleBar_ = nullptr;
    wxPanel* rootPanel_ = nullptr;
    wxBoxSizer* rootSizer_ = nullptr;
    std::vector<std::unique_ptr<wxMenu>> titleMenus_;
    std::vector<wxString> titleMenuLabels_;  // "&File" ...
    static constexpr int kMenuKeyIds = wxID_HIGHEST + 7000;  // Alt+letter opens title menu (id - kMenuKeyIds)
    void install_accelerators();
    ui::StateButton* saveButton_ = nullptr;
    wxMenu* workspaceMenu_ = nullptr;
    std::vector<std::string> savedNames_;
    UndoJournal undo_;
    std::mutex undoMu_;
    std::map<JobId, std::shared_ptr<std::atomic<bool>>> cancelFlags_;
    std::vector<std::uint64_t> signalIds_;

    std::unique_ptr<wxFileSystemWatcher> watcher_;
    std::set<std::filesystem::path> watched_;
    std::set<std::filesystem::path> dirty_;
    std::chrono::steady_clock::time_point dirtySince_;  // first unflushed change: caps the debounce
    bool watchOk_ = true;
    wxTimer dirtyTimer_, autosaveTimer_, volumeTimer_, typesTimer_;  // typesTimer_: repaint once after file-type names arrive

    std::mutex volMu_;
    std::vector<Volume> volumesCache_;
    std::shared_ptr<VolumeMonitor> volumeMonitor_;
    std::atomic<bool> polling_{false};
    std::map<std::string, wxMenu*> namedMenus_;
    std::vector<std::string> favIds_;
    std::filesystem::path lastDir_;
    std::vector<std::filesystem::path> goTargets_, favTargets_;
};

template <class F>
void MainFrame::on_pool(F&& f) {
    app_.pool->submit([fn = std::forward<F>(f)]() mutable {
        // Worker entry boundary: nothing may escape.
        try {
            fn();
        } catch (const std::exception& e) {
            qc::log(LogLevel::Error, std::string("worker: ") + e.what());
        } catch (...) {
            qc::log(LogLevel::Error, "worker: unknown exception");
        }
    });
}

}  // namespace qc::app
