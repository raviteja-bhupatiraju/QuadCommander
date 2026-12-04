#include "perf.hpp"
#include "main_frame.hpp"
#include "app.hpp"
#include "logging.hpp"
#include "wx_all.hpp"

#include <wx/artprov.h>
#include <wx/button.h>
#include <wx/choice.h>
#include <wx/clipbrd.h>
#include <wx/dirdlg.h>
#include <wx/display.h>
#include <wx/filedlg.h>
#include <wx/fswatcher.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/splitter.h>
#include <wx/textctrl.h>
#include <wx/textdlg.h>
#include <wx/toolbar.h>

#include <algorithm>
#include <cmath>
#include <chrono>
#include <unordered_map>

#include "clipboard.hpp"
#include "format.hpp"
#include "flat_splitter.hpp"
#include "icons.hpp"
#include "sash_grab.hpp"
#include "qc/log.hpp"
#include "qc/path_util.hpp"
#include "settings_dialog.hpp"

namespace qc::app {
namespace fs = std::filesystem;
using ui::PanePanel;

namespace {
ui::ViewMode to_ui(ViewMode m) {
    switch (m) {
    case ViewMode::Details: return ui::ViewMode::Details;
    case ViewMode::List: return ui::ViewMode::List;
    case ViewMode::Icons:
    case ViewMode::Tiles: return ui::ViewMode::Icons;
    case ViewMode::Thumbnails: return ui::ViewMode::Thumbnails;
    }
    return ui::ViewMode::Details;
}

ViewMode to_core(ui::ViewMode m) {
    switch (m) {
    case ui::ViewMode::Details: return ViewMode::Details;
    case ui::ViewMode::List: return ViewMode::List;
    case ui::ViewMode::Icons: return ViewMode::Icons;
    case ui::ViewMode::Thumbnails: return ViewMode::Thumbnails;
    }
    return ViewMode::Details;
}

const char* kColumnNames[] = {"name", "size", "type", "modified", "created", "attributes", "extension"};

std::vector<ui::ColumnSpec> to_ui_columns(const std::vector<ColumnSpec>& cols) {
    std::vector<ui::ColumnSpec> out;
    for (const auto& c : cols) {
        for (std::size_t i = 0; i < std::size(kColumnNames); ++i) {
            if (c.id == kColumnNames[i]) {
                out.push_back({static_cast<ui::ColumnId>(i), c.width, c.visible});
            }
        }
    }
    for (std::size_t i = 0; i < std::size(kColumnNames); ++i) {  // columns not listed stay available, hidden
        const auto id = static_cast<ui::ColumnId>(i);
        if (std::ranges::none_of(out, [&](const auto& c) { return c.id == id; })) {
            out.push_back({id, 100, false});
        }
    }
    if (out.empty() || out.front().id != ui::ColumnId::Name) {
        std::erase_if(out, [](const auto& c) { return c.id == ui::ColumnId::Name; });
        out.insert(out.begin(), {ui::ColumnId::Name, 260, true});
    }
    return out;
}

std::vector<ColumnSpec> to_core_columns(const std::vector<ui::ColumnSpec>& cols) {
    std::vector<ColumnSpec> out;
    for (const auto& c : cols) {
        out.push_back({kColumnNames[static_cast<std::size_t>(c.id)], c.width, c.visible});
    }
    return out;
}

ui::TabState to_ui_tab(const TabState& t, const fs::path& home) {
    ui::TabState u;
    u.path = t.path.empty() ? home : qc::from_utf8(t.path);
    u.locked = t.locked;
    u.mode = to_ui(t.view.mode);
    u.sort = t.view.sort;
    u.filterText = t.filterText;
    u.filterMode = t.filterMode;
    u.columns = to_ui_columns(t.view.columns);
    if (t.iconSize > 0) { u.iconSize = t.iconSize; }
    u.terminals = t.terminals;
    u.terminalShown = t.terminalShown;
    return u;
}

TabState to_core_tab(const ui::TabState& u) {
    TabState t;
    t.path = qc::to_utf8(u.path);
    t.locked = u.locked;
    t.view.mode = to_core(u.mode);
    t.view.sort = u.sort;
    t.view.columns = to_core_columns(u.columns);
    t.filterText = u.filterText;
    t.filterMode = u.filterMode;
    t.iconSize = u.iconSize;
    t.terminals = u.terminals;
    t.terminalShown = u.terminalShown;
    return t;
}

wxTextCtrl* focused_text() {
    return dynamic_cast<wxTextCtrl*>(wxWindow::FindFocus());
}

bool in_content(wxWindow* w) {
    for (; w; w = w->GetParent()) {
        if (dynamic_cast<ui::FileListView*>(w) || dynamic_cast<ui::GridView*>(w)) {
            return true;
        }
    }
    return false;
}

std::string accel_menu_text(const std::string& accel) {
    // wx menu accelerators ("Ctrl+Shift+T"); plain keys are handled by the key hook instead.
    return accel;
}
}  // namespace

// Safe mode starts from defaults and an empty favorites list: writing those back would wipe the user's files.
void AppContext::save_settings() const {
    if (cli.safeMode) { return; }
    if (auto ec = save_settings_file(settings_file(), settings)) {
        qc::log(LogLevel::Error, "saving settings failed: " + ec.message());
    }
}
void AppContext::save_favorites() const {
    if (cli.safeMode) { return; }
    std::error_code ec;
    fs::create_directories(configDir, ec);
    if (auto e = write_file_atomic(favorites_file(), serialize_favorites(favorites))) {
        qc::log(LogLevel::Error, "saving favorites failed: " + e.message());
    }
}
void AppContext::save_session(const Session& s) const {
    std::error_code ec;
    fs::create_directories(configDir, ec);
    if (auto e = write_file_atomic(session_file(), save_layout(s))) {
        qc::log(LogLevel::Error, "saving session failed: " + e.message());
    }
}

// ---------------------------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------------------------

MainFrame::MainFrame(AppContext& app, Session session)
    : wxFrame(nullptr, wxID_ANY, "Quad Commander", wxDefaultPosition, wxDefaultSize),
      app_(app), icons_(this), savedWorkspaces_(app.workspaces_dir()), workspaceTimer_(this), dirtyTimer_(this), autosaveTimer_(this), volumeTimer_(this), typesTimer_(this) {
#ifdef __WXMSW__
    SetIcon(wxICON(aaaa));  // from app.rc
    if (std::getenv("QC_COMPOSITED")) {  // experiment: Windows double-buffers the whole window tree, which removes tearing while resizing
        ::SetWindowLongPtrW(GetHWND(), GWL_EXSTYLE, ::GetWindowLongPtrW(GetHWND(), GWL_EXSTYLE) | WS_EX_COMPOSITED);
    }
#else
    SetIcon(wxArtProvider::GetIcon(wxART_FOLDER, wxART_FRAME_ICON));
#endif
    ctx_.fs = app_.fs;
    ctx_.pool = app_.pool.get();
    ctx_.icons = &icons_;
    ctx_.post = [this](std::function<void()> f) { CallAfter(std::move(f)); };
    ctx_.caseSensitive = app_.platform->is_case_sensitive_fs(app_.platform->known_folders().home);
    ctx_.dark = wxSystemSettings::GetAppearance().IsDark();
    apply_settings();

    // Per-extension type text: looked up on a worker the first time, then cached.
    struct TypeCache { std::mutex mu; std::unordered_map<std::string, std::string> map; };
    auto types = std::make_shared<TypeCache>();
    ctx_.typeDescription = [this, types](std::string_view ext) -> std::string {
        if (ext.empty()) { return {}; }
        const std::string key(ext);
        {
            std::lock_guard lock(types->mu);
            if (const auto it = types->map.find(key); it != types->map.end()) { return it->second; }
            types->map[key] = {};  // pending marker
        }
        app_.pool->submit([this, types, key, p = app_.platform] {
            auto d = p->type_description(key);
            { std::lock_guard lock(types->mu); types->map[key] = d; }
            // Many types arrive in a burst: one repaint of what is on screen, shortly after the last one.
            CallAfter([this] { typesTimer_.StartOnce(60); });
        });
        return {};
    };

    register_commands();
    shortcuts_.reset(commands_, app_.settings.shortcuts);
    ui::TerminalPanel::prefetch();  // fonts and Windows Terminal's profiles, off the UI thread

    // ---- body: [tree | panes + preview], progress panel below
    // The root panel lets title-bar caption points through to the frame (see CaptionPassPanel).
    auto* root = new ui::CaptionPassPanel(this, [this](wxPoint screen) {
        return titleBar_ && titleBar_->GetScreenRect().Contains(screen) &&
               titleBar_->hit_test(titleBar_->ScreenToClient(screen)) == ui::TitleBar::Part::Caption;
    });
    auto* rootSizer = new wxBoxSizer(wxVERTICAL);
    rootPanel_ = root;
    rootSizer_ = rootSizer;
#ifdef __WXMSW__
    titleMode_ = app_.settings.titleBarTabs && !app_.cli.safeMode;  // safe mode: the plain system frame
#endif
    if (std::getenv("QC_FORCE_TITLE_BAR")) { titleMode_ = true; }  // dev aid: lay it out on any platform
    if (titleMode_) {
        titleBar_ = new ui::TitleBar(root);
        rootSizer->Add(titleBar_, 0, wxEXPAND);
        titleBar_->onMenu = [this](std::size_t i) {
            if (i < titleMenus_.size()) {
                refresh_dynamic_menus();
                PopupMenu(titleMenus_[i].get(), ScreenToClient(titleBar_->menu_anchor(i)));
            }
        };
        Bind(wxEVT_MENU, [this](wxCommandEvent& e) {  // Alt+letter: open that title-bar menu
            titleBar_->onMenu(static_cast<std::size_t>(e.GetId() - kMenuKeyIds));
        }, kMenuKeyIds, kMenuKeyIds + 31);
        titleBar_->onMinimize = [this] { Iconize(true); };
        titleBar_->onMaximize = [this] { Maximize(!IsMaximized()); };
        titleBar_->onClose = [this] { Close(); };
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
            titleBar_->set_maximized(IsMaximized());
            e.Skip();
        });
        Bind(wxEVT_ACTIVATE, [this](wxActivateEvent& e) {
            titleBar_->set_window_active(e.GetActive());
            e.Skip();
        });
    }
    favBar_ = new wxPanel(root, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL | wxCLIP_CHILDREN);
    favBar_->SetSizer(new wxBoxSizer(wxHORIZONTAL));
    rootSizer->Add(favBar_, 0, wxEXPAND);
    treeSplit_ = new ui::FlatSplitter(root);
    treeSplit_->throttle_drag();
    treeHolder_ = new wxPanel(treeSplit_, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL | wxCLIP_CHILDREN);  // gutter beside the tree gives the splitter a wider grab zone
    tree_ = new ui::FolderTree(treeHolder_, ctx_);
    {
        auto* holderSizer = new wxBoxSizer(wxHORIZONTAL);
        holderSizer->Add(tree_, 1, wxEXPAND | wxRIGHT, FromDIP(3));
        treeHolder_->SetSizer(holderSizer);
    }
    ui::forward_sash_events(treeHolder_);
    rightSplit_ = new ui::FlatSplitter(treeSplit_);
    rightSplit_->throttle_drag();
    topPanel_ = new wxPanel(rightSplit_, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL | wxCLIP_CHILDREN);
    auto* right = topPanel_;
    auto* rightSizer = new wxBoxSizer(wxHORIZONTAL);
    area_ = new ui::PaneArea(right);
    preview_ = new ui::PreviewPanel(right, ctx_);
    rightSizer->Add(area_, 1, wxEXPAND);
    rightSizer->Add(preview_, 0, wxEXPAND);
    preview_->SetMinSize(wxSize(FromDIP(300), -1));
    preview_->Hide();
    right->SetSizer(rightSizer);
    rightSplit_->Initialize(topPanel_);
    treeSplit_->SplitVertically(treeHolder_, rightSplit_, FromDIP(200));
    treeSplit_->SetMinimumPaneSize(FromDIP(120));
    rootSizer->Add(treeSplit_, 1, wxEXPAND);
    progress_ = new ui::ProgressPanel(root, *app_.queue);
    rootSizer->Add(progress_, 0, wxEXPAND);
    root->SetSizer(rootSizer);

    for (int i = 0; i < 4; ++i) {
        panes_.push_back(new ui::PanePanel(area_, ctx_, *this, i));
    }
    CreateStatusBar(3);
    const int widths[] = {-1, 170, 220};
    SetStatusWidths(3, widths);

    tree_->onSelect = [this](const fs::path& p) { active().navigate(p); };
    tree_->onOpenInNewTab = [this](const fs::path& p) { active().open_tab(p, false); };
    tree_->onDropFiles = [this](const std::vector<fs::path>& paths, const fs::path& dest, bool move) {
        drop_files(&active(), paths, dest, move);
    };
    tree_->onGotFocus = [] {};
    progress_->onShowErrors = [this](JobId id) { show_job_errors(id); };
    progress_->onCancelRequested = [this](JobId id) {
        if (const auto it = cancelFlags_.find(id); it != cancelFlags_.end()) { it->second->store(true); }
    };

    signalIds_.push_back(app_.queue->on_finished.connect([this](JobId id, const JobSummary& s) {
        CallAfter([this, id, s] { on_job_finished(id, s); });
    }));

    build_menus();
    build_toolbar();
    build_favorites_bar();

    restoring_ = true;
    apply_session(session);
    restoring_ = false;

    Bind(wxEVT_CHAR_HOOK, &MainFrame::on_char_hook, this);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
        if (const auto* id = commands_.command_for_wx_id(e.GetId())) { commands_.run(*id); } else { e.Skip(); }
    });
    Bind(wxEVT_UPDATE_UI, [this](wxUpdateUIEvent& e) {
        if (const auto* id = commands_.command_for_wx_id(e.GetId())) {
            e.Enable(commands_.is_enabled(*id));
            if (const auto* c = commands_.find(*id); c && c->checked) { e.Check(c->checked()); }
        } else {
            e.Skip();
        }
    });
    Bind(wxEVT_MENU_OPEN, [this](wxMenuEvent& e) {  // only the menus with dynamic entries; rebuilding an open submenu would pull it away
        if (const auto* m = e.GetMenu(); !m || m == goMenu_ || m == favMenu_ || m == workspaceMenu_) { refresh_dynamic_menus(); }
        e.Skip();
    });
    // Dynamic menu entries (drives, recent locations, favorites) use fixed id ranges.
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
        const int id = e.GetId();
        if (id >= wxID_HIGHEST + 9000 && static_cast<std::size_t>(id - (wxID_HIGHEST + 9000)) < savedNames_.size()) {
            open_workspace(savedNames_[static_cast<std::size_t>(id - (wxID_HIGHEST + 9000))]);
        } else if (id >= wxID_HIGHEST + 8000 && static_cast<std::size_t>(id - (wxID_HIGHEST + 8000)) < favTargets_.size()) {
            active().navigate(favTargets_[static_cast<std::size_t>(id - (wxID_HIGHEST + 8000))]);
        } else if (id >= wxID_HIGHEST + 5000 && static_cast<std::size_t>(id - (wxID_HIGHEST + 5000)) < goTargets_.size()) {
            active().navigate(goTargets_[static_cast<std::size_t>(id - (wxID_HIGHEST + 5000))]);
        } else {
            e.Skip();
        }
    });
    Bind(wxEVT_ACTIVATE, [this](wxActivateEvent& e) {
        if (e.GetActive() && !watchOk_) { refresh_panes(false); }  // refresh-on-focus fallback
        e.Skip();
    });
    Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& e) {
        if (e.CanVeto() && !confirm_exit_with_jobs()) { e.Veto(); return; }
        // Open workspaces keep their unsaved changes across a restart, except the one that
        // opens at startup: it is loaded from its file again.
        if (const auto startup = savedWorkspaces_.startup(); e.CanVeto() && startup) {
            if (const auto i = workspaces_.find(*startup); i && !confirm_workspace_changes(*i)) { e.Veto(); return; }
        }
        for (const auto& job : cancelFlags_) { job.second->store(true); }  // a job waiting on a conflict answer must not outlive the window
        save_session_now();
        app_.save_settings();
        app_.save_favorites();
        e.Skip();
    });
    Bind(wxEVT_TIMER, [this](wxTimerEvent& e) {
        if (e.GetId() == dirtyTimer_.GetId()) { flush_dirty(); }
        else if (e.GetId() == typesTimer_.GetId()) { for (auto* pane : visible_panes()) { pane->refresh_all_visuals(); } }
        else if (e.GetId() == autosaveTimer_.GetId()) { save_session_now(); }
        else if (e.GetId() == volumeTimer_.GetId()) { poll_volumes(); }
        else if (e.GetId() == workspaceTimer_.GetId()) { on_workspace_timer(); }
    });
    autosaveTimer_.Start(60 * 1000);
    volumeTimer_.Start(5000);

    Bind(wxEVT_FSWATCHER, &MainFrame::on_fs_event, this);
    // The inotify watcher asserts unless an event loop is running, so it is created from the loop.
    CallAfter([this] {
        watcher_ = std::make_unique<wxFileSystemWatcher>();
        watcher_->SetOwner(this);
        update_watches();
    });

    volumeMonitor_ = std::make_shared<VolumeMonitor>(
        [p = app_.platform] { return p->volumes(false); },
        [this](const VolumeChange&, const std::vector<Volume>&) {
            CallAfter([this] {
                // Rebuild the shared tree's roots when volumes appear or vanish.
                std::vector<ui::FolderTree::Root> roots;
                const auto kf = app_.platform->known_folders();
                roots.push_back({_("Home"), kf.home});
                roots.push_back({_("Desktop"), kf.desktop});
                roots.push_back({_("Documents"), kf.documents});
                roots.push_back({_("Downloads"), kf.downloads});
                for (const auto& v : volumes()) {
                    roots.push_back({ui::wx_from_utf8(v.label.empty() ? qc::to_utf8(v.mount) : v.label), v.mount});
                }
                tree_->set_roots(roots);
                tree_->reveal(active().path());
            });
        });
    poll_volumes();
    refresh_workspace_ui();  // fills the toolbar switcher and the title
    // Compared with the file, so a setup restored from the last session with unsaved changes still
    // shows as changed; checked once the panes have settled (missing folders fall back first).
    restore_workspaces();
    rebase_workspace();
    refresh_workspace_ui();
    call_later(1500, [self = wxWeakRef<MainFrame>(this)] { if (self) { self->preload_workspace_views(0); } });  // the other open workspaces, out of sight
#ifdef __WXMSW__
    if (titleMode_) {  // apply WM_NCCALCSIZE: the system caption gives way to our title bar
        ::SetWindowPos(GetHWND(), nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
#endif
    workspaceTimer_.StartOnce(1500);
}

MainFrame::~MainFrame() {
    ui::perf::report();
    // Stop everything that can call back into the frame before its children disappear.
    workspaceTimer_.Stop();
    dirtyTimer_.Stop();
    autosaveTimer_.Stop();
    volumeTimer_.Stop();
    typesTimer_.Stop();
    // Background tasks post their results to this frame and read its members: let them finish first
    // (bounded: a call stuck on a dead network share must not keep the app from closing).
    if (app_.pool) { app_.pool->wait_idle_for(std::chrono::seconds(3)); }
    Unbind(wxEVT_FSWATCHER, &MainFrame::on_fs_event, this);
    watcher_.reset();
    DestroyChildren();  // views use icons_/ctx_, which are destroyed before the wxFrame base class
    if (app_.queue) {
        for (auto id : signalIds_) { app_.queue->on_finished.disconnect(id); }
    }
}

void MainFrame::add(const std::string& id, const wxString& label, const std::string& icon, const std::string& shortcut,
                    std::function<void()> run, std::function<bool()> enabled, std::function<bool()> checked) {
    ui::Command c;
    c.id = id;
    c.label = label;
    c.icon = icon;
    c.defaultShortcut = shortcut;
    c.run = std::move(run);
    c.enabled = std::move(enabled);
    c.checked = std::move(checked);
    commands_.add(std::move(c));
}

void MainFrame::apply_settings() {
    ctx_.terminalShell = app_.settings.terminal.shell;
    ctx_.terminalFont = app_.settings.terminal.fontFace;
    ctx_.terminalOnRight = app_.settings.terminal.dockRight;
    ctx_.colorFor = [this](const Entry& e, std::string_view, std::string_view ext) -> std::optional<ui::RowColors> {
        const auto& rules = app_.settings.colorRules;
        if (rules.empty()) { return std::nullopt; }
        const auto nowUs = std::chrono::duration_cast<std::chrono::microseconds>(
                               std::chrono::system_clock::now().time_since_epoch()).count();
        const auto* r = first_match(rules, subject_of(e, ext), nowUs);
        if (!r || (!r->fg && !r->bg)) { return std::nullopt; }
        ui::RowColors out;
        const auto base = wxSystemSettings::GetColour(wxSYS_COLOUR_LISTBOX);
        Color bg{base.Red(), base.Green(), base.Blue(), 255};
        if (r->bg) {
            bg = *r->bg;
            out.bg = wxColour(bg.r, bg.g, bg.b, bg.a);
        }
        if (r->fg) {
            // Dark mode: nudge the foreground until it is readable against the effective background.
            const Color fg = ctx_.dark ? ensure_contrast(*r->fg, bg, 4.5) : *r->fg;
            out.fg = wxColour(fg.r, fg.g, fg.b, fg.a);
        }
        return out;
    };
    ctx_.dark = wxSystemSettings::GetAppearance().IsDark();
    wxFont f = wxSystemSettings::GetFont(wxSYS_DEFAULT_GUI_FONT);
    f.SetPointSize(std::clamp(app_.settings.fontSize, 6, 48));
    SetFont(f);
    const auto& general = app_.settings.general;
    ctx_.showHidden = general.showHidden;
    for (auto* p : all_panes()) {
        if (p) {
            p->SetFont(f);
            if (p->model().options().showHidden != general.showHidden || p->model().options().showSystem != general.showSystem) {
                p->set_show_hidden_everywhere(general.showHidden, general.showSystem);  // the checkbox in Settings acts at once
            }
            p->refresh_all_visuals();
        }
    }
    if (!shortcuts_.conflicts().empty() || !commands_.ids().empty()) {
        shortcuts_.reset(commands_, app_.settings.shortcuts);
    }
}

// ---------------------------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------------------------

void MainFrame::register_commands() {
    const auto isFiles = [this] { return active().current_search_page() == nullptr; };
    // Search-result tabs have no folder model: nothing is selected there, and commands must not act on
    // the folder tab hidden behind it.
    const auto hasSel = [this, isFiles] { return isFiles() && (active().model().selected_count() > 0 || active().focused_row().has_value()); };
    const auto always = std::function<bool()>{};
    const auto canCut = [this, hasSel] { return app_.platform->info().supports_cut_in_clipboard && hasSel(); };
    const auto twoPanes = [this] { return visible_panes().size() > 1; };

    // ---- file
    add("file.new-folder", _("New &Folder"), "new-folder", "F7", [this] { new_folder(); }, isFiles);
    add("file.new-file", _("New F&ile"), "new-file", "Shift+F4", [this] { new_file(); }, isFiles);
    add("file.open-with", _("Open &With..."), "", "", [this] { open_with(); }, hasSel);
    add("view.terminal", _("Integrated &Terminal"), "terminal", "F4", [this] { toggle_terminal(); }, {}, [this] { return active().terminal_visible(); });
    add("terminal.new-tab", _("New Terminal &Tab in This Folder"), "", "Ctrl+Alt+T", [this] { new_terminal_tab(); });
    add("file.open-terminal", _("Open &External Terminal Here"), "", "F9", [this] {
        const auto dir = active().path();
        on_pool([this, dir] {
            if (auto ec = app_.platform->open_terminal_here(dir)) {
                CallAfter([this, ec] { report_error(_("Could not open a terminal"), ec); });
            }
        });
    });
    add("file.copy-to-other", _("&Copy to Other Pane"), "copy", "F5", [this] { copy_move_to(false, false); }, hasSel);
    add("file.move-to-other", _("&Move to Other Pane"), "move", "F6", [this] { copy_move_to(true, false); }, hasSel);
    add("file.copy-to", _("Copy To..."), "", "Ctrl+F5", [this] { copy_move_to(false, true); }, hasSel);
    add("file.move-to", _("Move To..."), "", "Ctrl+F6", [this] { copy_move_to(true, true); }, hasSel);
    add("file.delete", _("&Delete (Trash)"), "delete", "Delete", [this] { delete_selection(false); }, hasSel);
    add("file.delete-permanent", _("Delete &Permanently"), "", "Shift+Delete", [this] { delete_selection(true); }, hasSel);
    add("file.rename", _("&Rename"), "", "F2", [this] { active().begin_rename(); }, hasSel);
    add("file.batch-rename", _("&Batch Rename..."), "", "Ctrl+F2", [this] { batch_rename(); }, hasSel);
    add("file.create-symlink", _("Create &Symbolic Link"), "", "", [this] { create_link(false); }, hasSel);
    add("file.create-hardlink", _("Create &Hard Link"), "", "", [this] { create_link(true); }, hasSel);
    add("file.properties", _("P&roperties"), "", "Alt+Enter", [this] { show_properties(); }, isFiles);
    add("file.search", _("&Search..."), "find", "Ctrl+F", [this] { run_search(); }, isFiles);
    add("file.export-csv", _("Export List as &CSV..."), "", "", [this] { export_listing_to_file(ui::ExportFormat::Csv); }, isFiles);
    add("file.export-txt", _("Export List as &Text..."), "", "", [this] { export_listing_to_file(ui::ExportFormat::Txt); }, isFiles);
    add("file.export-html", _("Export List as &HTML..."), "", "", [this] { export_listing_to_file(ui::ExportFormat::Html); }, isFiles);
    add("file.print", _("&Print List..."), "", "Ctrl+P", [this] { print_listing(); }, isFiles);
    add("app.quit", _("&Quit"), "", "Ctrl+Q", [this] { Close(); });

    // ---- edit
    add("edit.undo", _("&Undo File Operation"), "undo", "Ctrl+Z", [this] {
        if (auto* t = focused_text()) { t->Undo(); } else { undo_last(); }
    }, [this] {
        if (focused_text() != nullptr) { return true; }
        std::lock_guard lock(undoMu_);  // pool threads record into the journal
        return undo_.can_undo();
    });
    add("edit.cut", _("Cu&t"), "move", "Ctrl+X", [this] {
        if (auto* t = focused_text()) { t->Cut(); } else { clipboard_copy(true); }
    }, [this, canCut] { return focused_text() != nullptr || canCut(); });
    add("edit.copy", _("&Copy"), "copy", "Ctrl+C", [this] {
        if (auto* t = focused_text()) { t->Copy(); } else { clipboard_copy(false); }
    }, [this, hasSel] { return focused_text() != nullptr || hasSel(); });
    add("edit.paste", _("&Paste"), "paste", "Ctrl+V", [this] {
        if (auto* t = focused_text()) { t->Paste(); } else { clipboard_paste(false); }
    });
    add("edit.paste-move", _("Paste as &Move (Move Here)"), "", "Ctrl+Shift+V", [this] { clipboard_paste(true); });
    add("edit.select-all", _("Select &All"), "", "Ctrl+A", [this] {
        if (auto* t = focused_text()) { t->SelectAll(); } else { active().model().select_all(); }
    });
    add("edit.select-none", _("Select &None"), "", "Ctrl+Shift+N", [this] { active().model().select_none(); });
    add("edit.invert", _("&Invert Selection"), "", "Ctrl+Shift+A", [this] { active().model().invert_selection(); });
    add("edit.select-pattern", _("Select by &Pattern..."), "", "Ctrl+Shift+P", [this] {
        wxTextEntryDialog d(this, _("Pattern (e.g. *.cpp;*.h):"), _("Select by pattern"), "*");
        if (d.ShowModal() == wxID_OK) {
            active().model().select_matching(Filter(FilterMode::Wildcard, ui::utf8_from_wx(d.GetValue())), true);
        }
    });
    add("edit.deselect-pattern", _("&Deselect by Pattern..."), "", "Ctrl+Shift+D", [this] {
        wxTextEntryDialog d(this, _("Pattern (e.g. *.tmp):"), _("Deselect by pattern"), "*");
        if (d.ShowModal() == wxID_OK) {
            active().model().select_matching(Filter(FilterMode::Wildcard, ui::utf8_from_wx(d.GetValue())), false);
        }
    });
    add("edit.select-ext", _("Select Same E&xtension"), "", "Ctrl+Shift+E", [this] {
        if (const auto r = active().focused_row()) { active().model().select_same_extension(*r); }
    }, hasSel);
    const auto copy_text = [this](int what) {
        auto& m = active().model();
        auto paths = m.selected_paths();
        if (paths.empty()) { if (const auto r = active().focused_row()) { paths.push_back(m.path_of(*r)); } }
        wxString out;
        if (what == 2 && paths.empty()) { out = ui::wx_from_utf8(qc::to_utf8(m.path())); }
        for (const auto& p : paths) {
            if (!out.empty()) { out += "\n"; }
            out += ui::wx_from_utf8(what == 0 ? qc::to_utf8(p) : what == 1 ? qc::to_utf8(p.filename()) : qc::to_utf8(p.parent_path()));
        }
        ui::clipboard_set_text(out);
    };
    add("edit.copy-path", _("Copy Full P&ath"), "", "Ctrl+Shift+C", [copy_text] { copy_text(0); }, hasSel);
    add("edit.copy-name", _("Copy &Name"), "", "", [copy_text] { copy_text(1); }, hasSel);
    add("edit.copy-folder-path", _("Copy &Folder Path"), "", "", [copy_text] { copy_text(2); });
    add("app.settings", _("&Settings..."), "settings", "Ctrl+,", [this] {
        SettingsDialog dlg(this, app_, commands_);
        if (dlg.ShowModal() == wxID_OK) {
            apply_theme(app_.settings.theme);  // before apply_settings: it reads the appearance
            if (!std::getenv("QC_LOG_DEBUG")) { set_verbosity(static_cast<Verbosity>(static_cast<int>(app_.settings.logVerbosity))); }
            apply_settings();
            app_.save_settings();
            build_menus();
            for (auto* p : all_panes()) { p->rebuild_all_models_refresh(); }
        }
    });

    // ---- view
    const auto mode_cmd = [this](const std::string& id, const wxString& label, const std::string& key, ui::ViewMode m) {
        add(id, label, "", key, [this, m] { active().set_view_mode(m); }, {},
            [this, m] { return active().view_mode() == m; });
    };
    mode_cmd("view.details", _("&Details"), "Ctrl+Shift+1", ui::ViewMode::Details);
    mode_cmd("view.list", _("&List"), "Ctrl+Shift+2", ui::ViewMode::List);
    mode_cmd("view.icons", _("&Icons"), "Ctrl+Shift+3", ui::ViewMode::Icons);
    mode_cmd("view.thumbs", _("&Thumbnails"), "Ctrl+Shift+4", ui::ViewMode::Thumbnails);
    add("view.hidden", _("Show &Hidden Files"), "", "Ctrl+H", [this] {
        auto& g = app_.settings.general;
        g.showHidden = !g.showHidden;
        for (auto* p : all_panes()) { p->model().set_show_hidden(g.showHidden, g.showSystem); }
    }, {}, [this] { return app_.settings.general.showHidden; });
    add("view.refresh", _("&Refresh"), "refresh", "Ctrl+R", [this] { refresh_panes(false); }, isFiles);
    add("view.tree", _("Folder &Tree"), "tree", "Ctrl+B", [this] { set_tree_visible(!showTree_); }, {}, [this] { return showTree_; });
    add("view.preview", _("Pre&view Panel"), "", "F3", [this] {
        showPreview_ = !showPreview_;
        preview_->Show(showPreview_);
        preview_->GetParent()->Layout();
        selection_changed(&active());
        note_setup_changed();
    }, {}, [this] { return showPreview_; });
    add("view.zoom-in", _("Zoom &In Icons"), "", "Ctrl+=", [this] { active().zoom_icons(1); });
    add("view.zoom-out", _("Zoom &Out Icons"), "", "Ctrl+-", [this] { active().zoom_icons(-1); });
    add("view.filter", _("Quick &Filter"), "", "Ctrl+Shift+F", [this] { active().focus_filter(); });
    add("view.folder-sizes", _("Calculate Folder &Sizes"), "", "Alt+Shift+Enter", [this] {
        auto& m = active().model();
        m.calculate_folder_sizes(m.selected_names());  // nothing selected: every folder in view
    }, isFiles);

    // ---- layout / panes
    struct L { const char* id; const char* label; LayoutKind kind; };
    static const L layouts[] = {
        {"layout.single", "Single Pane", LayoutKind::Single}, {"layout.two-vertical", "Two Panes (Side by Side)", LayoutKind::TwoVertical},
        {"layout.two-horizontal", "Two Panes (Stacked)", LayoutKind::TwoHorizontal}, {"layout.three-left", "Three Panes (Big Left)", LayoutKind::ThreeLeftBig},
        {"layout.three-right", "Three Panes (Big Right)", LayoutKind::ThreeRightBig}, {"layout.three-top", "Three Panes (Big Top)", LayoutKind::ThreeTopBig},
        {"layout.three-bottom", "Three Panes (Big Bottom)", LayoutKind::ThreeBottomBig}, {"layout.grid4", "Four Panes (Grid)", LayoutKind::Grid4}};
    for (const auto& l : layouts) {
        std::string iconName = l.id;
        iconName[iconName.find('.')] = '-';  // "layout.grid4" -> icon "layout-grid4"
        add(l.id, wxGetTranslation(l.label), iconName, "", [this, k = l.kind] { set_layout(k); }, {}, [this, k = l.kind] { return layout_ == k && maximized_ < 0; });
    }
    add("layout.equalize", _("&Equalize Splitters"), "", "", [this] { area_->equalize(); });
    add("layout.maximize", _("&Maximize / Restore Pane"), "", "Ctrl+M", [this] { toggle_maximize(); });
    add("layout.hide-pane", _("Hide Last &Pane"), "", "", [this] {
        static const LayoutKind smaller[] = {LayoutKind::Single, LayoutKind::Single, LayoutKind::TwoVertical, LayoutKind::ThreeLeftBig};
        set_layout(smaller[static_cast<std::size_t>(std::max(0, pane_count(layout_) - 1)) % 4]);
    }, [this] { return pane_count(layout_) > 1; });
    add("workspace.save-as", _("Save Workspace &As..."), "", "Ctrl+Alt+S", [this] { save_workspace_as(); });
    // Saves the changes; an unsaved workspace asks for a name first.
    add("workspace.save", _("&Save Workspace"), "save", "Ctrl+S", [this] { save_workspace(); },
        [this] { return setupDirty_ || !savedWorkspaces_.active().has_value(); });  // changed, or never saved
    add("workspace.rename", _("&Rename Workspace..."), "", "", [this] { rename_workspace(workspaces_.active()); });
    add("workspace.manage", _("&Manage Saved Workspaces..."), "", "", [this] { manage_workspaces(); });
    add("workspace.next", _("&Next Workspace"), "", "Ctrl+Alt+PageDown", [this] {
        switch_workspace((workspaces_.active() + 1) % workspaces_.size());
    }, [this] { return workspaces_.size() > 1; });
    add("workspace.prev", _("&Previous Workspace"), "", "Ctrl+Alt+PageUp", [this] {
        switch_workspace((workspaces_.active() + workspaces_.size() - 1) % workspaces_.size());
    }, [this] { return workspaces_.size() > 1; });
    add("workspace.close", _("&Close Workspace"), "", "", [this] { close_workspace(workspaces_.active()); },
        [this] { return workspaces_.size() > 1; });
    add("layout.save", _("Export Workspace to &File..."), "", "", [this] { save_layout_file(); });
    add("layout.load", _("Import Workspace from F&ile..."), "", "", [this] { load_layout_file(); });
    add("pane.swap", _("S&wap Panes"), "", "Ctrl+Shift+W", [this] { swap_panes(); }, twoPanes);
    add("pane.open-in-other", _("Open Folder in &Other Pane"), "", "Ctrl+Shift+O", [this] {
        if (auto* o = other_pane()) { o->navigate(active().path()); }
    }, twoPanes);
    add("pane.sync", _("S&ynchronized Navigation"), "", "", [this] {
        syncNav_ = !syncNav_;
        syncBase_.clear();
        for (auto* p : visible_panes()) { syncBase_[static_cast<std::size_t>(p->index())] = p->path(); }
    }, twoPanes, [this] { return syncNav_; });
    for (int i = 0; i < 4; ++i) {
        add("pane.focus-" + std::to_string(i + 1), wxString::Format(_("Focus Pane %d"), i + 1), "", "Ctrl+" + std::to_string(i + 1),
            [this, i] { if (static_cast<std::size_t>(i) < visible_panes().size()) { activate_pane(static_cast<std::size_t>(i)); } });
    }
    add("pane.next", _("Next Pane"), "", "Tab", [this] {
        const auto v = visible_panes();
        if (v.size() > 1) { activate_pane(static_cast<std::size_t>(v[(static_cast<std::size_t>(active_) + 1) % v.size()]->index())); }
    });
    add("pane.prev", _("Previous Pane"), "", "Shift+Tab", [this] {
        const auto v = visible_panes();
        if (v.size() > 1) { activate_pane(static_cast<std::size_t>(v[(static_cast<std::size_t>(active_) + v.size() - 1) % v.size()]->index())); }
    });

    // ---- tabs
    add("tab.new", _("&New Tab"), "", "Ctrl+T", [this] { active().open_tab(active().path(), true); }, isFiles);
    add("tab.close", _("&Close Tab"), "", "Ctrl+W", [this] { active().close_tab(active().active_tab()); },
        [this] { return active().tab_count() > 1 || pane_count(layout_) > 1; });  // the last tab closes the pane
    add("tab.duplicate", _("&Duplicate Tab"), "", "", [this] { active().duplicate_tab(active().active_tab()); }, isFiles);
    add("tab.lock", _("&Lock / Unlock Tab"), "", "", [this] { active().toggle_lock(active().active_tab()); }, isFiles);
    add("tab.reopen", _("&Reopen Closed Tab"), "", "Ctrl+Shift+T", [this] { active().reopen_closed_tab(); });
    add("tab.next", _("Ne&xt Tab"), "", "Ctrl+Tab", [this] { active().next_tab(1); });
    add("tab.prev", _("&Previous Tab"), "", "Ctrl+Shift+Tab", [this] { active().next_tab(-1); });

    // ---- navigation
    add("nav.back", _("&Back"), "back", "Alt+Left", [this] { active().model().back(); }, [this, isFiles] { return isFiles() && active().model().history().can_back(); });
    add("nav.forward", _("&Forward"), "forward", "Alt+Right", [this] { active().model().forward(); }, [this, isFiles] { return isFiles() && active().model().history().can_forward(); });
    add("nav.up", _("&Up"), "up", "Alt+Up", [this] { active().model().up(); }, [this, isFiles] { return isFiles() && active().model().can_up(); });
    add("nav.address", _("Edit &Address"), "", "Ctrl+L", [this] { active().edit_address(); });
    add("nav.home", _("&Home"), "home", "", [this] { go_to_known(0); });
    add("nav.desktop", _("&Desktop"), "", "", [this] { go_to_known(1); });
    add("nav.documents", _("D&ocuments"), "", "", [this] { go_to_known(2); });
    add("nav.downloads", _("Down&loads"), "", "", [this] { go_to_known(3); });
    add("fav.add", _("&Add Current Folder to Favorites"), "", "Ctrl+D", [this] { add_favorite(); }, isFiles);
    add("fav.manage", _("&Manage Favorites..."), "", "", [this] {
        FavoritesDialog dlg(this, app_.favorites);
        dlg.ShowModal();
        app_.save_favorites();
        build_favorites_bar();
    });
    add("help.shortcuts", _("&Keyboard Shortcuts"), "", "F1", [this] {
        ui::ShortcutsDialog dlg(this, shortcut_groups());
        dlg.ShowModal();
    });
    add("help.about", _("&About Quad Commander"), "", "", [this] {
        wxMessageBox(wxString("Quad Commander ") + QC_VERSION + _("\nA quad-pane file manager.\nMIT licensed.") + "\n\n" + _("Author: ") + "Ravi Teja Bhupatiraju", _("About"), wxOK, this);
    });
}

// Commands with a shortcut, grouped by the area their id names ("file.copy" -> File), in menu order.
std::vector<ui::ShortcutGroup> MainFrame::shortcut_groups() const {
    static const std::pair<const char*, const char*> kAreas[] = {
        {"file", "Files"}, {"edit", "Edit and selection"}, {"view", "View"}, {"nav", "Navigation"},
        {"tab", "Tabs"}, {"pane", "Panes"}, {"layout", "Layouts"}, {"workspace", "Workspaces"},
        {"terminal", "Terminal"}, {"fav", "Favorites"}, {"app", "Application"}, {"help", "Help"}};
    std::vector<ui::ShortcutGroup> groups;
    for (const auto& [prefix, title] : kAreas) {
        groups.push_back({wxGetTranslation(title), {}});
    }
    for (const auto& id : commands_.ids()) {
        const auto keys = shortcuts_.shortcut_of(id);
        if (keys.empty()) {
            continue;
        }
        wxString label = commands_.find(id)->label;
        label.Replace("&", "");
        label.Replace("...", "");
        const auto area = id.substr(0, id.find('.'));
        auto it = std::ranges::find_if(kAreas, [&](const auto& a) { return area == a.first; });
        const std::size_t g = it != std::end(kAreas) ? static_cast<std::size_t>(it - std::begin(kAreas)) : groups.size();
        if (g == groups.size()) {
            groups.push_back({ui::wx_from_utf8(area), {}});
        }
        groups[g].entries.push_back({label, ui::wx_from_utf8(keys)});
    }
    std::erase_if(groups, [](const auto& gr) { return gr.entries.empty(); });
    return groups;
}

wxString MainFrame::with_shortcut(wxString label, const std::string& commandId) const {
    const auto accel = shortcuts_.shortcut_of(commandId);
    if (accel.empty()) { return label; }
    // GTK cannot use Tab-based accelerators, and plain keys (F5, Delete, ...) must not be menu
    // accelerators or they would steal typing from text fields: both are dispatched by the
    // key hook and only shown as a hint in the label.
    if (ui::ShortcutMap::is_plain_key(accel) || accel.find("Tab") != std::string::npos) {
        return label + "    (" + ui::wx_from_utf8(accel) + ")";
    }
    return label + "\t" + ui::wx_from_utf8(accel_menu_text(accel));
}

wxMenu* MainFrame::make_menu(const std::vector<std::string>& ids) {
    auto* menu = new wxMenu;
    for (const auto& id : ids) {
        if (id.empty()) {
            menu->AppendSeparator();
            continue;
        }
        const auto* c = commands_.find(id);
        if (!c) { continue; }
        const wxString label = with_shortcut(c->label, id);
        const int wxId = commands_.wx_id(id);
        if (c->checked) { menu->AppendCheckItem(wxId, label); } else { menu->Append(wxId, label); }
    }
    return menu;
}

void MainFrame::build_menus() {
    // Built into a menu bar; in title-bar mode the menus are lifted out of it afterwards.
    auto* bar = new wxMenuBar;
    bar->Append(make_menu({"file.new-folder", "file.new-file", "", "file.open-with", "file.open-terminal", "",
                           "file.copy-to-other", "file.move-to-other", "file.copy-to", "file.move-to", "file.delete",
                           "file.delete-permanent", "file.rename", "file.batch-rename", "file.create-symlink",
                           "file.create-hardlink", "", "file.properties", "file.search", "", "file.export-csv",
                           "file.export-txt", "file.export-html", "file.print", "", "app.quit"}), _("&File"));
    bar->Append(make_menu({"edit.undo", "", "edit.cut", "edit.copy", "edit.paste", "edit.paste-move", "",
                           "edit.select-all", "edit.select-none", "edit.invert", "edit.select-pattern",
                           "edit.deselect-pattern", "edit.select-ext", "", "edit.copy-path", "edit.copy-name",
                           "edit.copy-folder-path", "", "app.settings"}), _("&Edit"));
    bar->Append(make_menu({"view.details", "view.list", "view.icons", "view.thumbs", "", "view.hidden", "view.refresh",
                           "view.tree", "view.preview", "view.terminal", "terminal.new-tab", "", "view.zoom-in", "view.zoom-out", "", "view.filter", "view.folder-sizes"}), _("&View"));
    workspaceMenu_ = make_menu({"workspace.save", "workspace.save-as", "workspace.rename", "workspace.manage", "",
                                "workspace.next", "workspace.prev", "workspace.close", ""});
    bar->Append(workspaceMenu_, _("&Workspaces"));
    bar->Append(make_menu({"layout.single", "layout.two-vertical", "layout.two-horizontal", "layout.three-left",
                           "layout.three-right", "layout.three-top", "layout.three-bottom", "layout.grid4", "",
                           "layout.equalize", "layout.maximize", "layout.hide-pane", "", "pane.swap",
                           "pane.open-in-other", "pane.sync", "", "pane.focus-1", "pane.focus-2", "pane.focus-3",
                           "pane.focus-4", "pane.next", "pane.prev", "", "layout.save", "layout.load"}), _("&Panes"));
    bar->Append(make_menu({"tab.new", "tab.close", "tab.duplicate", "tab.lock", "tab.reopen", "tab.next", "tab.prev"}), _("&Tabs"));
    goMenu_ = make_menu({"nav.back", "nav.forward", "nav.up", "nav.address", "", "nav.home", "nav.desktop",
                         "nav.documents", "nav.downloads", ""});
    bar->Append(goMenu_, _("&Go"));
    favMenu_ = make_menu({"fav.add", "fav.manage", ""});
    bar->Append(favMenu_, _("F&avorites"));
    bar->Append(make_menu({"help.shortcuts", "help.about"}), _("&Help"));
    if (titleMode_) {
        std::vector<wxString> labels;
        std::vector<std::unique_ptr<wxMenu>> menus;
        while (bar->GetMenuCount() > 0) {
            labels.push_back(bar->GetMenuLabel(0));
            menus.emplace_back(bar->Remove(0));
        }
        delete bar;
        titleMenus_ = std::move(menus);  // the old menus go only now: nothing refers to them any more
        titleMenuLabels_ = labels;
        titleBar_->set_menus(std::move(labels));
        refresh_dynamic_menus();
        install_accelerators();
        return;
    }
    SetMenuBar(bar);  // wx deletes the previous bar
    refresh_dynamic_menus();
}

void MainFrame::refresh_dynamic_menus() {
    // Go menu: mounted drives and recent locations; Favorites menu: the favorites tree.
    static const int kBase = wxID_HIGHEST + 5000;
    const auto trim = [](wxMenu* m, std::size_t keep) {
        while (m->GetMenuItemCount() > keep) {
            m->Destroy(m->FindItemByPosition(m->GetMenuItemCount() - 1));
        }
    };
    if (goMenu_) {
        trim(goMenu_, 10);
        const auto vols = volumes();
        std::vector<fs::path> targets;
        for (const auto& v : vols) { targets.push_back(v.mount); }
        const auto recent = app_.favorites.recent();
        auto* recentMenu = new wxMenu;
        for (const auto& r : recent) { targets.push_back(qc::from_utf8(r)); }
        for (std::size_t i = 0; i < vols.size(); ++i) {
            goMenu_->Append(kBase + static_cast<int>(i), ui::wx_from_utf8(qc::to_utf8(vols[i].mount)) + "  " + ui::wx_from_utf8(vols[i].label));
        }
        if (!recent.empty()) {
            goMenu_->AppendSeparator();
            for (std::size_t i = 0; i < recent.size(); ++i) {
                recentMenu->Append(kBase + static_cast<int>(vols.size() + i), ui::wx_from_utf8(recent[i]));
            }
            goMenu_->AppendSubMenu(recentMenu, _("Recent Locations"));
        } else {
            delete recentMenu;
        }
        goTargets_ = targets;
    }
    if (workspaceMenu_) {
        trim(workspaceMenu_, 9);  // the fixed entries made in build_menus; the saved workspaces follow
        savedNames_ = savedWorkspaces_.list();
        const auto active = savedWorkspaces_.active();
        for (std::size_t i = 0; i < savedNames_.size(); ++i) {
            wxString label = ui::wx_from_utf8(savedNames_[i]);
            if (i < 9) { label += wxString::Format("\tCtrl+Alt+%zu", i + 1); }  // quick switch: first nine
            auto* item = workspaceMenu_->AppendCheckItem(wxID_HIGHEST + 9000 + static_cast<int>(i), label);
            item->Check(active && *active == savedNames_[i]);
        }
        if (savedNames_.empty()) { workspaceMenu_->Append(wxID_ANY, _("(no saved workspaces)"))->Enable(false); }
    }
    if (favMenu_) {
        trim(favMenu_, 3);
        static const int kFav = wxID_HIGHEST + 8000;
        std::vector<fs::path> targets;
        std::function<void(const FavNode&, wxMenu*)> fill = [&](const FavNode& n, wxMenu* m) {
            for (const auto& c : n.children) {
                if (c.kind == FavNode::Kind::Folder) {
                    auto* sub = new wxMenu;
                    fill(c, sub);
                    m->AppendSubMenu(sub, ui::wx_from_utf8(c.name));
                } else {
                    m->Append(kFav + static_cast<int>(targets.size()), ui::wx_from_utf8(c.name));
                    targets.push_back(qc::from_utf8(c.path));
                }
            }
        };
        fill(app_.favorites.root(), favMenu_);
        favTargets_ = targets;
    }
}

void MainFrame::build_toolbar() {
    if (titleMode_) {
        // Below our title bar: a frame toolbar would sit at the very top of the window instead.
        // wxTB_NOALIGN: a native Windows toolbar otherwise pins itself to the top of its parent,
        // over the title bar.
        toolbar_ = new wxToolBar(rootPanel_, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                 wxTB_HORIZONTAL | wxTB_FLAT | wxTB_NODIVIDER | wxTB_NOALIGN);
        rootSizer_->Insert(1, toolbar_, 0, wxEXPAND);
    } else {
        toolbar_ = CreateToolBar(wxTB_HORIZONTAL | wxTB_FLAT | wxTB_NODIVIDER);
    }
    toolbar_->SetToolBitmapSize(FromDIP(wxSize(16, 16)));
    const auto tool = [&](const std::string& id) {
        const auto* c = commands_.find(id);
        wxString label = c->label;
        label.Replace("&", "");
        const auto bundle = ui::icon_bundle(c->icon.empty() ? "file" : c->icon, ui::icon_ink());
        if (c->checked) {
            toolbar_->AddCheckTool(commands_.wx_id(id), label, bundle, wxNullBitmap, label);  // toggles: current layout, tree
        } else {
            toolbar_->AddTool(commands_.wx_id(id), label, bundle, label);
        }
    };
    for (const auto* id : {"nav.back", "nav.forward", "nav.up", "view.refresh"}) { tool(id); }
    toolbar_->AddSeparator();
    for (const auto* id : {"file.copy-to-other", "file.move-to-other", "file.delete", "file.new-folder", "file.search"}) { tool(id); }
    toolbar_->AddSeparator();
    // Q-Dir style: tree toggle, then one schematic button per pane layout (current one pressed).
    tool("view.tree");
    toolbar_->AddSeparator();
    for (const char* id : {"layout.single", "layout.two-vertical", "layout.two-horizontal", "layout.three-left", "layout.three-right",
                           "layout.three-top", "layout.three-bottom", "layout.grid4"}) {
        tool(id);
    }
    toolbar_->AddSeparator();
    // Open workspaces as tabs: in the title bar, or where the switcher used to be.
    if (titleMode_) {
        workspaceTabs_ = titleBar_->tabs();
    } else {
        workspaceTabs_ = new ui::WorkspaceTabs(toolbar_);
        workspaceTabs_->SetBackgroundColour(toolbar_->GetBackgroundColour());
        toolbar_->AddControl(workspaceTabs_, _("Workspaces"));
    }
    wire_workspace_tabs();
    // Custom button: grey when saved, amber when the setup differs from the saved workspace, green flash on save.
    saveButton_ = new ui::StateButton(toolbar_, _("Save"), _("Save changes"), wxString::FromUTF8("Saved \xE2\x9C\x93"),
                                      ui::icon_bundle("save", ui::icon_ink()));
    saveButton_->onClick = [this] { commands_.run("workspace.save"); };
    toolbar_->AddControl(saveButton_, _("Save workspace"));
    toolbar_->Realize();
}

void MainFrame::build_favorites_bar() {
    auto* sizer = favBar_->GetSizer();
    sizer->Clear(true);
    std::size_t shown = 0;
    for (std::size_t i = 0; i < app_.favorites.root().children.size() && shown < 12; ++i) {
        const auto& n = app_.favorites.root().children[i];
        auto* b = new wxButton(favBar_, wxID_ANY, ui::wx_from_utf8(n.name), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT | wxBORDER_NONE);
        if (n.kind == FavNode::Kind::Item) {
            b->Bind(wxEVT_BUTTON, [this, p = qc::from_utf8(n.path)](wxCommandEvent&) { active().navigate(p); });
        } else {
            b->Bind(wxEVT_BUTTON, [this, b, i](wxCommandEvent&) {
                wxMenu menu;
                std::vector<fs::path> targets;
                std::function<void(const FavNode&, wxMenu&)> fill = [&](const FavNode& f, wxMenu& m) {
                    for (const auto& c : f.children) {
                        if (c.kind == FavNode::Kind::Folder) { auto* sub = new wxMenu; fill(c, *sub); m.AppendSubMenu(sub, ui::wx_from_utf8(c.name)); }
                        else { m.Append(static_cast<int>(targets.size()) + 1, ui::wx_from_utf8(c.name)); targets.push_back(qc::from_utf8(c.path)); }
                    }
                };
                fill(app_.favorites.root().children[i], menu);
                const int pick = b->GetPopupMenuSelectionFromUser(menu, 0, b->GetSize().y);
                if (pick >= 1) { active().navigate(targets[static_cast<std::size_t>(pick) - 1]); }
            });
        }
        sizer->Add(b, 0, wxEXPAND | wxRIGHT, 2);
        ++shown;
    }
    favBar_->Show(shown > 0);
    favBar_->Layout();
    favBar_->GetParent()->Layout();
}

void MainFrame::on_char_hook(wxKeyEvent& e) {
    const auto accel = ui::ShortcutMap::from_key_event(e);
    const auto* cmd = accel.empty() ? nullptr : shortcuts_.command_for(accel);
    if (!cmd) { e.Skip(); return; }
    auto* focus = wxWindow::FindFocus();
    const bool inText = dynamic_cast<wxTextCtrl*>(focus) != nullptr;
    if (inText && ui::ShortcutMap::is_plain_key(accel)) { e.Skip(); return; }  // typing wins
    // Delete, Enter, F-less plain keys act on the file selection only while a file view has the focus:
    // in the folder tree or on a favorites button they would hit a selection the user is not looking at.
    // F-keys (F2, F5 ... ) stay global, as in Total Commander.
    const bool functionKey = accel.starts_with("F") || accel.starts_with("Shift+F");
    if (ui::ShortcutMap::is_plain_key(accel) && !functionKey && !in_content(focus) && accel != "Tab" && accel != "Shift+Tab") { e.Skip(); return; }
    if ((accel == "Tab" || accel == "Shift+Tab") && !in_content(focus)) { e.Skip(); return; }
    if (!commands_.run(*cmd)) { e.Skip(); }
}

// ---------------------------------------------------------------------------------------------
// Layout and panes
// ---------------------------------------------------------------------------------------------

std::vector<PanePanel*> MainFrame::visible_panes() const {
    std::vector<PanePanel*> out;
    if (maximized_ >= 0) { out.push_back(panes_[static_cast<std::size_t>(maximized_)]); return out; }
    for (int i = 0; i < pane_count(layout_); ++i) { out.push_back(panes_[static_cast<std::size_t>(i)]); }
    return out;
}

PanePanel* MainFrame::other_pane() {
    const auto v = visible_panes();
    if (v.size() < 2) { return nullptr; }
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (v[i] == panes_[active_]) { return v[(i + 1) % v.size()]; }
    }
    return v.front();
}

PanePanel* MainFrame::pick_target_pane(bool ask) {
    const auto v = visible_panes();
    if (v.size() < 2) { return nullptr; }
    if (!ask && v.size() == 2) { return other_pane(); }
    if (!ask) { return other_pane(); }  // F5/F6 with more panes: the next pane in order
    wxMenu menu;
    std::vector<PanePanel*> choices;
    for (auto* p : v) {
        if (p == panes_[active_]) { continue; }
        menu.Append(static_cast<int>(choices.size()) + 1, wxString::Format(_("Pane %d: %s"), p->index() + 1, ui::wx_from_utf8(qc::to_utf8(p->path()))));
        choices.push_back(p);
    }
    const int pick = GetPopupMenuSelectionFromUser(menu);
    return pick >= 1 ? choices[static_cast<std::size_t>(pick) - 1] : nullptr;
}

void MainFrame::set_layout(LayoutKind kind) {
    layout_ = kind;
    maximized_ = -1;
    fractions_ = default_splitters(kind);
    apply_layout();
}

void MainFrame::apply_layout() {
    std::vector<wxWindow*> ws;
    LayoutKind effective = layout_;
    if (maximized_ >= 0) {
        effective = LayoutKind::Single;
        ws.push_back(panes_[static_cast<std::size_t>(maximized_)]);
        for (auto* p : panes_) { if (p->index() != maximized_) { ws.push_back(p); } }
    } else {
        for (auto* p : panes_) { ws.push_back(p); }
    }
    area_->set_layout(effective, ws, maximized_ >= 0 ? std::vector<double>{} : fractions_);
    const auto v = visible_panes();
    if (std::ranges::find(v, panes_[active_]) == v.end()) { active_ = static_cast<std::size_t>(v.front()->index()); }
    for (auto* p : panes_) { p->set_active(p == panes_[active_]); }
    update_watches();
    pane_changed();
}

void MainFrame::toggle_maximize() {
    maximized_ = maximized_ >= 0 ? -1 : static_cast<int>(active_);
    apply_layout();
}

void MainFrame::activate_pane(std::size_t i) {
    if (i >= panes_.size()) { return; }
    const auto v = visible_panes();
    if (std::ranges::find(v, panes_[i]) == v.end()) { return; }
    active_ = i;
    for (auto* p : panes_) { p->set_active(p == panes_[active_]); }
    panes_[active_]->focus_content();
    update_title();
    update_tree_follow();
    selection_changed(panes_[active_]);
}

ui::PanePanel* MainFrame::pane_at(wxPoint screenPt) {
    for (auto* p : visible_panes()) {
        if (p->GetScreenRect().Contains(screenPt)) {
            return p;
        }
    }
    return nullptr;
}

void MainFrame::close_pane(ui::PanePanel* pane) {
    if (!is_current_pane(pane)) { return; }  // a pane of a workspace that is not on screen
    const auto smaller = qc::layout_without(layout_, pane->index());
    if (!smaller) {
        return;  // a single pane keeps its last tab
    }
    // The remaining panes' contents move to the slots of the smaller layout; the closed pane's
    // folder parks in the slot that becomes hidden (a larger layout shows it again).
    std::vector<ui::PaneState> states;
    for (const int i : smaller->order) {
        states.push_back(panes_[static_cast<std::size_t>(i)]->state());
    }
    states.push_back(pane->state());
    const auto activeAt = std::ranges::find(smaller->order, static_cast<int>(active_));
    const std::size_t newActive =
        activeAt != smaller->order.end() ? static_cast<std::size_t>(activeAt - smaller->order.begin()) : 0;
    for (std::size_t k = 0; k < states.size(); ++k) {
        const bool unchanged = k < smaller->order.size() && smaller->order[k] == static_cast<int>(k);
        if (!unchanged) {
            panes_[k]->restore(states[k]);
        }
    }
    active_ = newActive;
    set_layout(smaller->kind);
    activate_pane(newActive);
}

void MainFrame::swap_panes() {
    auto* o = other_pane();
    if (!o) { return; }
    auto& a = active();
    const auto sa = a.state();
    const auto so = o->state();
    a.restore(so);
    o->restore(sa);
    pane_changed();
}

void MainFrame::update_title() {
    const auto cfg = savedWorkspaces_.active();
    SetTitle(wxString("Quad Commander") + (cfg ? " [" + ui::wx_from_utf8(*cfg) + "]" : wxString()) + " - " +
             ui::wx_from_utf8(qc::to_utf8(active().path())));
    if (titleBar_) { titleBar_->set_title(GetTitle()); }
}

void MainFrame::update_tree_follow() {
    if (showTree_ && active().current_search_page() == nullptr) { tree_->reveal(active().path()); }
}

PanelState MainFrame::current_panels() const {
    PanelState p;
    p.showTree = showTree_;
    p.treeWidth = showTree_ ? ToDIP(treeSplit_->GetSashPosition()) : treeWidthDip_;
    p.showPreview = showPreview_;
    p.terminalHeight = terminalHeightDip_;
    return p;
}

Session MainFrame::capture_session() const {
    Session s;
    s.layout = layout_;
    s.panes.clear();
    for (auto* p : panes_) {
        PaneState ps;
        ps.tabs.clear();
        const auto st = p->state();
        for (const auto& t : st.tabs) { ps.tabs.push_back(to_core_tab(t)); }
        ps.activeTab = static_cast<std::size_t>(std::max(0, st.activeTab));
        ps.dock = st.dock;
        s.panes.push_back(std::move(ps));
    }
    s.activePane = active_;
    s.panels = current_panels();
    s.splitters = maximized_ >= 0 ? fractions_ : area_->fractions();
    if (s.splitters.empty()) { s.splitters = default_splitters(layout_); }
    const auto pos = GetPosition();
    const auto size = GetSize();
    s.window = {pos.x, pos.y, size.x, size.y, IsMaximized()};
    normalize(s);
    return s;
}

void MainFrame::apply_session(const Session& sIn, bool placeWindow) {
    Session s = sIn;
    normalize(s);
    if (placeWindow) { place_window(s.window); }
    apply_panes(s);
    apply_panels(s.panels);
    apply_layout();
    activate_pane(active_);
}

void MainFrame::apply_panes(const Session& sIn) {
    Session s = sIn;
    normalize(s);
    const auto home = app_.platform->known_folders().home;
    layout_ = s.layout;
    maximized_ = -1;
    fractions_ = s.splitters;
    for (std::size_t i = 0; i < panes_.size(); ++i) {
        ui::PaneState ps;
        static const PaneState kEmpty;
        const PaneState& src = i < s.panes.size() ? s.panes[i] : kEmpty;
        for (const auto& t : src.tabs) { ps.tabs.push_back(to_ui_tab(t, home)); }
        ps.activeTab = static_cast<int>(src.activeTab);
        ps.dock = src.dock;
        for (auto& t : ps.tabs) {
            t.sort.caseSensitive = ctx_.caseSensitive;
        }
        panes_[i]->restore(ps);
        panes_[i]->model().set_show_hidden(app_.settings.general.showHidden, app_.settings.general.showSystem);
    }
    active_ = std::min(s.activePane, panes_.size() - 1);
}

void MainFrame::place_window(const WindowGeometry& g) {
    SetMinSize(FromDIP(wxSize(760, 460)));
    const WindowGeometry defaults;
    const bool firstRun = g.x == defaults.x && g.y == defaults.y && g.width == defaults.width && g.height == defaults.height;
    // The display holding the saved title bar; none (monitor unplugged, odd values) means start fresh.
    const int saved = (g.width > 200 && g.height > 200) ? wxDisplay::GetFromPoint(wxPoint(g.x + g.width / 2, g.y + 20)) : wxNOT_FOUND;
    const int index = (!firstRun && saved != wxNOT_FOUND) ? saved : 0;
    const wxRect area = wxDisplay(static_cast<unsigned>(index)).GetClientArea();
    wxRect r;
    if (firstRun || saved == wxNOT_FOUND) {
        // Fresh start: about 80% of the work area, centered.
        const int w = std::clamp(area.width * 4 / 5, std::min(area.width, FromDIP(960)), area.width);
        const int h = std::clamp(area.height * 4 / 5, std::min(area.height, FromDIP(600)), area.height);
        r = wxRect(area.x + (area.width - w) / 2, area.y + (area.height - h) / 2, w, h);
    } else {
        r = wxRect(g.x, g.y, std::min(g.width, area.width), std::min(g.height, area.height));
        r.x = std::clamp(r.x, area.x, area.x + area.width - r.width);   // keep fully on that display
        r.y = std::clamp(r.y, area.y, area.y + area.height - r.height);
    }
    SetSize(r);
    Maximize(g.maximized && !firstRun);
}

void MainFrame::save_session_now() {
    if (app_.cli.safeMode) { return; }
    // The autosave runs every minute: rewriting identical files (and capturing sessions) for nothing is
    // wasted I/O on the UI thread, so only a changed session is written.
    const auto session = capture_session();
    const auto text = qc::save_layout(session);
    if (text != lastSavedSession_) {
        app_.save_session(session);
        lastSavedSession_ = text;
    }
    save_workspaces();
}

void MainFrame::open_paths(const std::vector<std::string>& paths) {
    if (paths.empty()) { return; }
    if (static_cast<int>(paths.size()) > pane_count(layout_)) {
        const LayoutKind byCount[] = {LayoutKind::Single, LayoutKind::Single, LayoutKind::TwoVertical, LayoutKind::ThreeLeftBig, LayoutKind::Grid4};
        set_layout(byCount[std::min<std::size_t>(paths.size(), 4)]);
    }
    const auto v = visible_panes();
    for (std::size_t i = 0; i < paths.size(); ++i) {
        const auto p = qc::from_utf8(paths[i]);
        if (i < v.size()) { v[i]->navigate(p); } else { v.back()->open_tab(p, false); }
    }
}

void MainFrame::set_tree_visible(bool visible) {
    if (visible == showTree_) { return; }
    if (visible) {
        treeSplit_->SplitVertically(treeHolder_, rightSplit_, FromDIP(treeWidthDip_));
        treeHolder_->Show();
    } else {
        treeWidthDip_ = ToDIP(treeSplit_->GetSashPosition());  // remembered while hidden
        treeSplit_->Unsplit(treeHolder_);
    }
    showTree_ = visible;
    note_setup_changed();
}

void MainFrame::apply_panels(const PanelState& p) {
    treeWidthDip_ = p.treeWidth;
    terminalHeightDip_ = p.terminalHeight;
    ctx_.terminalSizeDip = p.terminalHeight;  // what a pane's terminal area starts with
    set_tree_visible(p.showTree);
    if (showTree_) { treeSplit_->SetSashPosition(FromDIP(p.treeWidth)); }
    if (showPreview_ != p.showPreview) {
        showPreview_ = p.showPreview;
        preview_->Show(showPreview_);
        preview_->GetParent()->Layout();
    }
}

// The integrated terminal lives in the panes (PanePanel::toggle_terminal); without an embeddable
// system console (not Windows) F4 opens an external terminal instead.
void MainFrame::toggle_terminal() {
    if (!ui::TerminalPanel::supported()) {
        commands_.run("file.open-terminal");
        return;
    }
    active().toggle_terminal();
}

void MainFrame::new_terminal_tab() {
    if (!ui::TerminalPanel::supported()) {
        commands_.run("file.open-terminal");
        return;
    }
    active().new_terminal();
}

void MainFrame::go_to_known(int which) {
    const auto kf = app_.platform->known_folders();
    const fs::path targets[] = {kf.home, kf.desktop, kf.documents, kf.downloads};
    active().navigate(targets[which]);
}

void MainFrame::add_favorite() {
    const auto p = active().path();
    wxTextEntryDialog d(this, _("Name:"), _("Add to favorites"), ui::wx_from_utf8(qc::to_utf8(p.filename().empty() ? p : p.filename())));
    if (d.ShowModal() == wxID_OK) {
        app_.favorites.add_item({}, ui::utf8_from_wx(d.GetValue()), qc::to_utf8(p));
        app_.save_favorites();
        build_favorites_bar();
    }
}

void MainFrame::refresh_workspace_ui() {
    savedNames_ = savedWorkspaces_.list();
    refresh_workspace_tabs();
    if (saveButton_) {
        const auto active = savedWorkspaces_.active();
        saveButton_->set_state(setupDirty_ && active ? ui::StateButton::State::Dirty : ui::StateButton::State::Clean);
        saveButton_->SetToolTip(active ? wxString::Format(_("Save changes to \"%s\" (Ctrl+S)"), ui::wx_from_utf8(*active)) : _("This workspace is not saved yet (Ctrl+S saves it)"));
    }
    update_title();
}

void MainFrame::save_workspace_as() {
    const auto active = savedWorkspaces_.active();
    wxTextEntryDialog d(this, _("Name for this workspace (layout, panes, tabs, folders, views):"), _("Save workspace"),
                        ui::wx_from_utf8(active ? *active : "Workspace"));
    if (d.ShowModal() != wxID_OK) { return; }
    const auto name = WorkspaceStore::sanitize(ui::utf8_from_wx(d.GetValue()));
    if (savedWorkspaces_.exists(name) && wxMessageBox(wxString::Format(_("\"%s\" already exists. Replace it?"), ui::wx_from_utf8(name)),
                                              _("Save workspace"), wxYES_NO | wxICON_QUESTION, this) != wxYES) {
        return;
    }
    if (auto ec = savedWorkspaces_.save(name, capture_session())) { report_error(_("Could not save the workspace"), ec); return; }
    for (std::size_t i = 0; i < workspaces_.size(); ++i) {  // another tab editing the replaced one is now a loose setup
        if (i != workspaces_.active() && workspaces_.at(i).name == name) {
            workspaces_.at(i).name.reset();
            workspaces_.at(i).dirty = false;
        }
    }
    workspaces_.current().name = name;
    savedWorkspaces_.set_active(name);
    rebase_workspace();
    setupDirty_ = false;
    refresh_workspace_ui();
    SetStatusText(wxString::Format(_("Saved workspace \"%s\""), ui::wx_from_utf8(name)), 0);
}

void MainFrame::save_workspace() {
    const auto active = savedWorkspaces_.active();
    if (!active) { save_workspace_as(); return; }
    if (auto ec = savedWorkspaces_.save(*active, capture_session())) { report_error(_("Could not save the workspace"), ec); return; }
    rebase_workspace();
    setupDirty_ = false;
    refresh_workspace_ui();
    if (saveButton_) { saveButton_->flash(); }  // visible confirmation, also for Ctrl+S
    SetStatusText(wxString::Format(_("Saved workspace \"%s\""), ui::wx_from_utf8(*active)), 0);
}


void MainFrame::note_setup_changed() {
    if (!restoring_ && savedWorkspaces_.active()) { workspaceTimer_.StartOnce(300); }  // debounce bursts of changes
}

// The saved setup as loading it would apply it (default folder, platform case rule), so an
// unchanged setup compares equal to it.
Session MainFrame::as_applied(Session s) const {
    normalize(s);
    const auto home = app_.platform->known_folders().home;
    for (auto& p : s.panes) {
        for (auto& t : p.tabs) {
            // Through the same conversions as applying and capturing: older files lack newer
            // columns, an empty path means the home folder, the case rule is the platform's.
            auto u = to_ui_tab(t, home);
            u.sort.caseSensitive = ctx_.caseSensitive;
            t = to_core_tab(u);
        }
    }
    return s;
}

void MainFrame::rebase_workspace() {
    hasBaseline_ = false;
    if (const auto active = savedWorkspaces_.active()) {
        if (auto saved = savedWorkspaces_.load(*active)) {
            baseline_ = as_applied(std::move(*saved));
            hasBaseline_ = true;
        }
    }
}

void MainFrame::on_workspace_timer() {
    const bool nowDirty = savedWorkspaces_.active().has_value() && hasBaseline_ && !same_setup(capture_session(), baseline_);
    if (nowDirty != setupDirty_) {
        setupDirty_ = nowDirty;
        refresh_workspace_ui();
    }
}

bool MainFrame::confirm_leave_workspace() {
    const auto active = savedWorkspaces_.active();
    if (!setupDirty_ || !active) { return true; }
    const int answer = wxMessageBox(wxString::Format(_("Workspace \"%s\" has unsaved changes.\n\nSave them?"),
                                                     ui::wx_from_utf8(*active)),
                                    _("Unsaved workspace changes"), wxYES_NO | wxCANCEL | wxICON_QUESTION, this);
    if (answer == wxCANCEL) { return false; }
    if (answer == wxYES) {
        save_workspace();
        return !setupDirty_;  // a failed save was reported; stay
    }
    return true;
}

// ---- open workspaces ------------------------------------------------------------------------

void MainFrame::park_current_workspace() {
    auto& w = workspaces_.current();
    w.setup = capture_session();
    w.dirty = setupDirty_;
}

void MainFrame::reload_current_workspace() {
    const auto& w = workspaces_.current();
    savedWorkspaces_.set_active(w.name);
    restoring_ = true;
    apply_session(w.setup, false);  // the window stays where it is; only the setup changes
    restoring_ = false;
    rebase_workspace();
    setupDirty_ = w.dirty && hasBaseline_;
    workspaceTimer_.StartOnce(700);  // re-check once the panes have settled
    refresh_workspace_ui();
}

// ---- pane sets of the open workspaces

MainFrame::PaneView MainFrame::take_current_view() {
    PaneView v;
    v.area = area_;
    v.panes = panes_;
    v.layout = layout_;
    const auto live = area_->fractions();
    v.fractions = maximized_ >= 0 || live.empty() ? fractions_ : live;
    v.active = active_;
    v.maximized = maximized_;
    v.panels = current_panels();
    return v;
}

PanelState MainFrame::put_view(PaneView v) {
    area_ = v.area;
    panes_ = std::move(v.panes);
    layout_ = v.layout;
    fractions_ = std::move(v.fractions);
    active_ = v.active;
    maximized_ = v.maximized;
    return v.panels;
}

MainFrame::PaneView MainFrame::make_view() {
    PaneView v;
    v.area = new ui::PaneArea(topPanel_);
    v.area->Hide();
    for (int i = 0; i < 4; ++i) {
        auto* p = new ui::PanePanel(v.area, ctx_, *this, i);
        p->SetFont(GetFont());
        v.panes.push_back(p);
    }
    v.fractions = default_splitters(v.layout);
    return v;
}

void MainFrame::build_hidden_view(const Workspace& w) {
    if (views_.contains(w.id)) { return; }
    const auto onScreen = take_current_view();
    put_view(make_view());
    restoring_ = true;
    apply_panes(w.setup);  // folders start loading now, out of sight
    area_->set_layout(layout_, std::vector<wxWindow*>(panes_.begin(), panes_.end()), fractions_);
    area_->Hide();
    restoring_ = false;
    views_[w.id] = take_current_view();
    put_view(onScreen);
}

void MainFrame::discard_view(PaneView v) {
    for (auto* p : v.panes) { p->release_tabs(); }  // their terminals end with them
    v.area->Hide();
    // Destroyed a little later: work started from one of its panes may still report back briefly.
    call_later(10000, [area = wxWeakRef<wxWindow>(v.area)] {
        if (area) { area->Destroy(); }
    });
}

std::vector<ui::PanePanel*> MainFrame::all_panes() const {
    auto out = panes_;
    for (const auto& [id, v] : views_) { out.insert(out.end(), v.panes.begin(), v.panes.end()); }
    return out;
}

bool MainFrame::is_current_pane(const ui::PanePanel* p) const { return std::ranges::find(panes_, p) != panes_.end(); }

void MainFrame::show_current_workspace(PaneView outgoing) {
    const auto& w = workspaces_.current();
    bool fresh = false;
    PanelState panels;
    if (auto it = views_.find(w.id); it != views_.end()) {
        panels = put_view(std::move(it->second));
        views_.erase(it);
    } else {
        put_view(make_view());
        fresh = true;
    }
    Freeze();
    topPanel_->GetSizer()->Replace(outgoing.area, area_);
    outgoing.area->Hide();
    area_->Show();
    topPanel_->Layout();
    savedWorkspaces_.set_active(w.name);
    restoring_ = true;
    if (fresh) {
        apply_session(w.setup, false);
    } else {
        apply_panels(panels);
        const auto& g = app_.settings.general;
        for (auto* p : panes_) {
            auto& m = p->model();
            if (m.options().showHidden != g.showHidden || m.options().showSystem != g.showSystem) {
                m.set_show_hidden(g.showHidden, g.showSystem);  // changed while it was out of sight
            }
        }
        for (auto* p : visible_panes()) {
            if (!p->model().loading()) { p->model().refresh(); }  // in the background; the rows stay meanwhile
        }
        activate_pane(active_);
    }
    restoring_ = false;
    Thaw();
    rebase_workspace();
    setupDirty_ = w.dirty && hasBaseline_;
    workspaceTimer_.StartOnce(700);  // re-check once the panes have settled
    update_watches();
    refresh_workspace_ui();
}

// One workspace per timer step, so the UI thread never stalls on a burst of pane construction.
void MainFrame::preload_workspace_views(std::size_t from) {
    for (std::size_t i = from; i < workspaces_.size(); ++i) {
        if (i == workspaces_.active() || views_.contains(workspaces_.at(i).id)) { continue; }
        build_hidden_view(workspaces_.at(i));
        call_later(150, [self = wxWeakRef<MainFrame>(this), i] { if (self) { self->preload_workspace_views(i + 1); } });
        return;
    }
}

void MainFrame::open_workspace(const std::string& name) {
    if (const auto i = workspaces_.find(name)) {
        switch_workspace(*i);
        return;
    }
    auto session = savedWorkspaces_.load(name);
    if (!session) {
        wxMessageBox(ui::wx_from_utf8(session.error()), _("Workspace"), wxOK | wxICON_WARNING, this);
        refresh_workspace_ui();
        return;
    }
    park_current_workspace();
    const auto leaving = workspaces_.current().id;
    Workspace w;
    w.name = name;
    w.setup = std::move(*session);
    workspaces_.set_active(workspaces_.add(std::move(w)));
    auto outgoing = take_current_view();
    views_[leaving] = outgoing;
    show_current_workspace(outgoing);
}

void MainFrame::switch_workspace(std::size_t i) {
    if (i >= workspaces_.size() || i == workspaces_.active()) {
        return;
    }
    park_current_workspace();
    auto outgoing = take_current_view();
    views_[workspaces_.current().id] = outgoing;
    workspaces_.set_active(i);
    show_current_workspace(outgoing);
}

bool MainFrame::confirm_workspace_changes(std::size_t i) {
    if (i >= workspaces_.size()) { return true; }
    const bool live = i == workspaces_.active();
    const auto& w = workspaces_.at(i);
    if (!w.name || !(live ? setupDirty_ : w.dirty)) { return true; }
    if (live) { return confirm_leave_workspace(); }
    const int answer = wxMessageBox(wxString::Format(_("Workspace \"%s\" has unsaved changes.\n\nSave them?"),
                                                     ui::wx_from_utf8(*w.name)),
                                    _("Unsaved workspace changes"), wxYES_NO | wxCANCEL | wxICON_QUESTION, this);
    if (answer == wxCANCEL) { return false; }
    if (answer == wxYES) {
        if (auto ec = savedWorkspaces_.save(*w.name, w.setup)) {
            report_error(_("Could not save the workspace"), ec);
            return false;
        }
        workspaces_.at(i).dirty = false;
    }
    return true;
}

// A workspace's name is the name it is saved under: renaming a saved one renames its file,
// naming an unsaved one saves it.
void MainFrame::rename_workspace(std::size_t i) {
    if (i >= workspaces_.size()) { return; }
    const auto old = workspaces_.at(i).name;
    wxTextEntryDialog d(this, old ? _("New name:") : _("Name (this saves the workspace):"),
                        _("Rename workspace"), old ? ui::wx_from_utf8(*old) : wxString());
    if (d.ShowModal() != wxID_OK) { return; }
    const auto name = WorkspaceStore::sanitize(ui::utf8_from_wx(d.GetValue()));
    if (old && *old == name) { return; }
    if (savedWorkspaces_.exists(name)) {
        wxMessageBox(wxString::Format(_("A workspace named \"%s\" already exists."), ui::wx_from_utf8(name)),
                     _("Rename workspace"), wxOK | wxICON_WARNING, this);
        return;
    }
    rename_workspace_to(i, name);
}

bool MainFrame::rename_workspace_to(std::size_t i, const std::string& name) {
    if (i >= workspaces_.size() || savedWorkspaces_.exists(name)) { return false; }
    const auto old = workspaces_.at(i).name;
    if (!old) {
        switch_workspace(i);  // an unsaved workspace gets its name by being saved
        if (auto ec = savedWorkspaces_.save(name, capture_session())) {
            report_error(_("Could not save the workspace"), ec);
            return false;
        }
        workspaces_.current().name = name;
        savedWorkspaces_.set_active(name);
        rebase_workspace();
        setupDirty_ = false;
    } else {
        if (auto ec = savedWorkspaces_.rename(*old, name)) {  // also moves the "in use" / startup markers
            report_error(_("Could not rename the workspace"), ec);
            return false;
        }
        workspaces_.rename(*old, name);
    }
    save_workspaces();
    refresh_workspace_ui();
    return true;
}

void MainFrame::close_workspace(std::size_t i) {
    if (workspaces_.size() <= 1 || i >= workspaces_.size() || !confirm_workspace_changes(i)) {
        refresh_workspace_tabs();
        return;
    }
    const bool wasActive = i == workspaces_.active();
    const auto closing = workspaces_.at(i).id;
    if (wasActive) {
        auto outgoing = take_current_view();
        workspaces_.remove(i);
        show_current_workspace(outgoing);  // its neighbour takes over the window
        discard_view(std::move(outgoing));
    } else {
        workspaces_.remove(i);
        if (auto it = views_.find(closing); it != views_.end()) {
            discard_view(std::move(it->second));
            views_.erase(it);
        }
        refresh_workspace_tabs();
    }
    save_workspaces();
}

void MainFrame::wire_workspace_tabs() {
    workspaceTabs_->onSelect = [this](std::size_t i) { CallAfter([this, i] { switch_workspace(i); }); };
    workspaceTabs_->onClose = [this](std::size_t i) { CallAfter([this, i] { close_workspace(i); }); };
    workspaceTabs_->onAdd = [this](wxPoint p) { show_open_workspace_menu(p); };
    workspaceTabs_->onMenu = [this](std::size_t i, wxPoint p) { show_workspace_menu(i, p); };
    workspaceTabs_->onMove = [this](std::size_t from, std::size_t to) {
        workspaces_.move(from, to);
        refresh_workspace_tabs();
    };
}

// Title-bar mode has no menu bar to carry the shortcuts: the same keys go into an accelerator
// table, plus Alt+letter for the menus and Ctrl+Alt+1..9 for the first nine saved workspaces.
void MainFrame::install_accelerators() {
    std::vector<wxAcceleratorEntry> entries;
    for (const auto& id : commands_.ids()) {
        const auto keys = shortcuts_.shortcut_of(id);
        if (keys.empty() || ui::ShortcutMap::is_plain_key(keys) || keys.find("Tab") != std::string::npos) {
            continue;  // plain keys and Tab go through the key hook, as with the menu bar
        }
        wxAcceleratorEntry e;
        if (e.FromString(ui::wx_from_utf8(keys))) {
            entries.emplace_back(e.GetFlags(), e.GetKeyCode(), commands_.wx_id(id));
        }
    }
    // Alt + the menu's mnemonic letter opens it, as on a normal menu bar.
    for (std::size_t i = 0; i < titleMenuLabels_.size(); ++i) {
        const wxString& label = titleMenuLabels_[i];
        const int amp = label.Find('&');
        if (amp != wxNOT_FOUND && static_cast<std::size_t>(amp) + 1 < label.length()) {
            entries.emplace_back(wxACCEL_ALT, static_cast<int>(wxToupper(label[static_cast<std::size_t>(amp) + 1])),
                                 kMenuKeyIds + static_cast<int>(i));
        }
    }
    for (std::size_t i = 0; i < std::min<std::size_t>(9, savedNames_.size()); ++i) {
        entries.emplace_back(wxACCEL_CTRL | wxACCEL_ALT, '1' + static_cast<int>(i), wxID_HIGHEST + 9000 + static_cast<int>(i));
    }
    SetAcceleratorTable(wxAcceleratorTable(static_cast<int>(entries.size()), entries.data()));
}

#ifdef __WXMSW__
bool MainFrame::MSWTranslateMessage(WXMSG* msg) {
    const auto m = msg->message;
    if ((m == WM_KEYDOWN || m == WM_SYSKEYDOWN || m == WM_KEYUP || m == WM_SYSKEYUP) && ui::TerminalPanel::console_has_keyboard()) {
        return false;  // the shell gets the key: Ctrl+D ends input there, Ctrl+C interrupts, ...
    }
    return wxFrame::MSWTranslateMessage(msg);
}

WXLRESULT MainFrame::MSWWindowProc(WXUINT msg, WXWPARAM wParam, WXLPARAM lParam) {
    if (msg == WM_ENTERSIZEMOVE) { inMoveLoop_ = true; }
    if (msg == WM_DPICHANGED && inMoveLoop_) {
        const auto* r = reinterpret_cast<const RECT*>(lParam);
        pendingDpi_ = PendingDpi{wParam, {r->left, r->top, r->right, r->bottom}};  // the latest wins
        return 0;
    }
    if (msg == WM_EXITSIZEMOVE) {
        inMoveLoop_ = false;
        const WXLRESULT result = wxFrame::MSWWindowProc(msg, wParam, lParam);
        if (const auto pending = std::exchange(pendingDpi_, std::nullopt)) {
            RECT r{pending->rect[0], pending->rect[1], pending->rect[2], pending->rect[3]};
            wxFrame::MSWWindowProc(WM_DPICHANGED, pending->wParam, reinterpret_cast<WXLPARAM>(&r));
        }
        return result;
    }
    if (titleMode_) {
        const HWND hwnd = GetHWND();
        if (msg == WM_NCCALCSIZE && wParam) {
            // No system caption: keep the side and bottom borders, give the top to the client
            // (our title bar). A maximized window hangs over the screen edge by its border.
            auto* p = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
            const LONG top = p->rgrc[0].top;
            const WXLRESULT r = wxFrame::MSWWindowProc(msg, wParam, lParam);
            p->rgrc[0].top = top;
            if (::IsZoomed(hwnd)) {
                MONITORINFO mi{};
                mi.cbSize = sizeof(mi);
                if (::GetMonitorInfoW(::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
                    p->rgrc[0].top = std::max(p->rgrc[0].top, mi.rcWork.top);
                }
            }
            return r;
        }
        if (msg == WM_NCHITTEST) {
            const WXLRESULT r = wxFrame::MSWWindowProc(msg, wParam, lParam);
            if (r != HTCLIENT) {
                return r;  // side and bottom borders, corners
            }
            const wxPoint screen(static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)));
            const wxPoint pt = ScreenToClient(screen);
            const int border = FromDIP(5);
            if (!::IsZoomed(hwnd) && pt.y < border) {
                const int w = GetClientSize().x;
                return pt.x < 2 * border ? HTTOPLEFT : pt.x >= w - 2 * border ? HTTOPRIGHT : HTTOP;
            }
            if (titleBar_ && titleBar_->GetScreenRect().Contains(screen) &&
                titleBar_->hit_test(titleBar_->ScreenToClient(screen)) == ui::TitleBar::Part::Caption) {
                return HTCAPTION;  // drag, double-click to maximize, snap, system menu
            }
            return r;
        }
    }
    return wxFrame::MSWWindowProc(msg, wParam, lParam);
}
#endif

void MainFrame::refresh_workspace_tabs() {
    if (!workspaceTabs_) { return; }
    std::vector<ui::WorkspaceTabs::Item> items;
    for (std::size_t i = 0; i < workspaces_.size(); ++i) {
        const auto& w = workspaces_.at(i);
        const bool dirty = i == workspaces_.active() ? setupDirty_ : w.dirty;
        ui::WorkspaceTabs::Item it;
        it.label = w.name ? ui::wx_from_utf8(*w.name) : _("Unsaved workspace");
        it.dirty = dirty && w.name;
        it.tooltip = w.name ? wxString::Format(dirty ? _("Workspace \"%s\" (unsaved changes)") : _("Workspace \"%s\""),
                                                 ui::wx_from_utf8(*w.name))
                              : _("Unsaved workspace (Ctrl+S or right-click to save it)");
        items.push_back(std::move(it));
    }
    workspaceTabs_->set_items(std::move(items), workspaces_.active());
    if (titleBar_) {
        titleBar_->relayout();
        refresh_dynamic_menus();   // the saved names behind Ctrl+Alt+1..9 ...
        install_accelerators();    // ... and their keys, which in title-bar mode live in an accelerator table
    }
    // In the toolbar the strip is as wide as its tabs (within limits); the toolbar lays it out again.
    if (toolbar_ && workspaceTabs_->GetParent() == toolbar_) {
        const wxSize want(std::clamp(workspaceTabs_->natural_width(), FromDIP(170), FromDIP(640)), workspaceTabs_->GetBestSize().y);
        if (workspaceTabs_->GetSize() != want) {
            workspaceTabs_->SetMinSize(want);
            workspaceTabs_->SetSize(want);
            toolbar_->Realize();
        }
    }
}

void MainFrame::show_open_workspace_menu(wxPoint screen) {
    wxMenu menu;
    const auto names = savedWorkspaces_.list();
    std::vector<std::string> closed;
    for (const auto& n : names) {
        if (!workspaces_.find(n)) { closed.push_back(n); }
    }
    for (std::size_t i = 0; i < closed.size(); ++i) {
        menu.Append(static_cast<int>(i) + 1, ui::wx_from_utf8(closed[i]));
    }
    if (closed.empty()) {
        menu.Append(wxID_ANY, names.empty() ? _("(no saved workspaces)") : _("(all saved workspaces are open)"))->Enable(false);
    }
    menu.AppendSeparator();
    const int kCopy = 1000, kSaveAs = 1001, kManage = 1002;
    menu.Append(kCopy, _("New Tab with This Setup"));
    menu.Append(kSaveAs, _("Save This Workspace As..."));
    menu.Append(kManage, _("Manage Saved Workspaces..."));
    const int pick = GetPopupMenuSelectionFromUser(menu, ScreenToClient(screen));
    if (pick >= 1 && static_cast<std::size_t>(pick) <= closed.size()) {
        open_workspace(closed[static_cast<std::size_t>(pick) - 1]);
    } else if (pick == kCopy) {
        park_current_workspace();
        const auto leaving = workspaces_.current().id;
        Workspace w;
        w.setup = workspaces_.current().setup;  // an unsaved copy to experiment with
        workspaces_.set_active(workspaces_.add(std::move(w)));
        auto outgoing = take_current_view();
        views_[leaving] = outgoing;
        show_current_workspace(outgoing);
    } else if (pick == kSaveAs) {
        save_workspace_as();
    } else if (pick == kManage) {
        manage_workspaces();
    }
}

void MainFrame::show_workspace_menu(std::size_t i, wxPoint screen) {
    if (i >= workspaces_.size()) { return; }
    const auto& w = workspaces_.at(i);
    const bool dirty = i == workspaces_.active() ? setupDirty_ : w.dirty;
    wxMenu menu;
    enum { kSave = 1, kSaveAs, kRename, kRevert, kClose, kCloseOthers };
    menu.Append(kSave, with_shortcut(_("Save Changes"), "workspace.save"))->Enable(w.name.has_value() && dirty);
    menu.Append(kRename, with_shortcut(_("Rename..."), "workspace.rename"));
    menu.Append(kSaveAs, with_shortcut(_("Save As a New Workspace..."), "workspace.save-as"));
    menu.Append(kRevert, _("Revert to Saved"))->Enable(w.name.has_value() && dirty);
    menu.AppendSeparator();
    menu.Append(kClose, with_shortcut(_("Close"), "workspace.close"))->Enable(workspaces_.size() > 1);
    menu.Append(kCloseOthers, _("Close Others"))->Enable(workspaces_.size() > 1);
    const int pick = GetPopupMenuSelectionFromUser(menu, ScreenToClient(screen));
    if (pick == wxID_NONE) { return; }
    if (pick == kClose) { close_workspace(i); return; }
    if (pick == kRename) { rename_workspace(i); return; }
    if (pick == kCloseOthers) {
        switch_workspace(i);
        for (std::size_t k = workspaces_.size(); k-- > 0;) {
            if (k != workspaces_.active() && workspaces_.size() > 1 && confirm_workspace_changes(k)) {
                if (auto it = views_.find(workspaces_.at(k).id); it != views_.end()) {
                    discard_view(std::move(it->second));
                    views_.erase(it);
                }
                workspaces_.remove(k);
            }
        }
        refresh_workspace_tabs();
        save_workspaces();
        return;
    }
    switch_workspace(i);  // saving and reverting work on the live setup
    if (pick == kSave) {
        save_workspace();
    } else if (pick == kSaveAs) {
        save_workspace_as();
    } else if (pick == kRevert) {
        if (auto saved = savedWorkspaces_.load(*workspaces_.current().name)) {
            workspaces_.current().setup = std::move(*saved);
            workspaces_.current().dirty = false;
            setupDirty_ = false;
            reload_current_workspace();
        }
    }
}

std::filesystem::path workspaces_file_of(const AppContext& app) { return app.configDir / "workspaces.ini"; }

void MainFrame::save_workspaces() {
    if (app_.cli.safeMode) { return; }
    park_current_workspace();
    const auto text = workspaces_.save();
    const auto path = workspaces_file_of(app_);
    if (auto ec = write_file_atomic(path, text)) { qc::log(LogLevel::Warn, "workspaces: " + ec.message()); }
}

void MainFrame::restore_workspaces() {
    bool restored = false;
    if (!app_.cli.safeMode && app_.settings.startup == StartupBehavior::RestoreSession) {
        if (const auto text = read_text_file(workspaces_file_of(app_))) {
            workspaces_ = Workspaces::load(*text);
            restored = true;
        }
    }
    if (!restored) {
        workspaces_.current().name = savedWorkspaces_.active();  // a fresh start: one tab, the live setup
    }
    workspaces_.forget_missing(savedWorkspaces_.list());
    // The live setup belongs to the workspace in use, whichever way it was chosen (last session,
    // the startup workspace, --layout); without one it is an unsaved workspace.
    const auto active = savedWorkspaces_.active();
    std::optional<std::size_t> home = active ? workspaces_.find(*active) : std::nullopt;
    if (!home && !active && !workspaces_.current().name) {
        home = workspaces_.active();
    }
    if (!home) {
        Workspace w;
        w.name = active;
        home = workspaces_.add(std::move(w));
    }
    workspaces_.set_active(*home);
    workspaces_.current().dirty = false;  // worked out again from the file
}

void MainFrame::manage_workspaces() {
    WorkspacesDialog dlg(this, savedWorkspaces_, [this](const std::string& name) { open_workspace(name); },
                      [this](const std::string& from, const std::string& to) { workspaces_.rename(from, to); });
    dlg.ShowModal();
    workspaces_.forget_missing(savedWorkspaces_.list());  // deleted ones stay open, unsaved
    if (!workspaces_.current().name) { savedWorkspaces_.set_active(std::nullopt); }
    rebase_workspace();  // the active one may have been renamed, deleted or replaced by an import
    if (!savedWorkspaces_.active()) { setupDirty_ = false; }
    on_workspace_timer();
    refresh_workspace_ui();
}

void MainFrame::save_layout_file() {
    wxFileDialog d(this, _("Save layout"), "", "layout.qcl", _("Quad Commander layout (*.qcl)|*.qcl"), wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
    if (d.ShowModal() != wxID_OK) { return; }
    const auto path = qc::from_utf8(ui::utf8_from_wx(d.GetPath()));
    const auto text = save_layout(capture_session());
    on_pool([this, path, text] {
        if (auto ec = write_file_atomic(path, text)) { CallAfter([this, ec] { report_error(_("Could not save the layout"), ec); }); }
    });
}

void MainFrame::load_layout_file() {
    wxFileDialog d(this, _("Open layout"), "", "", _("Quad Commander layout (*.qcl)|*.qcl|All files|*"), wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (d.ShowModal() != wxID_OK) { return; }
    const auto path = qc::from_utf8(ui::utf8_from_wx(d.GetPath()));
    on_pool([this, path] {
        auto text = read_text_file(path);
        CallAfter([this, text] {
            if (!text) { report_error(_("Could not read the layout"), text.error()); return; }
            auto parsed = load_layout(*text);
            if (parsed.usedDefaults) { wxMessageBox(_("That file is not a valid layout."), _("Open layout"), wxOK | wxICON_WARNING, this); return; }
            apply_session(parsed.session);
        });
    });
}

// ---------------------------------------------------------------------------------------------
// PaneHost
// ---------------------------------------------------------------------------------------------

void MainFrame::pane_activated(PanePanel* pane) {
    if (!is_current_pane(pane)) { return; }
    const auto idx = static_cast<std::size_t>(pane->index());
    if (idx != active_) {
        active_ = idx;
        for (auto* p : panes_) { p->set_active(p == pane); }
        update_title();
        update_tree_follow();
    }
}

void MainFrame::pane_navigated(PanePanel* pane, bool tabSwitch) {
    if (!is_current_pane(pane)) { return; }  // loads of an off-screen workspace change nothing here
    if (pane == panes_[active_]) {
        { ui::perf::Scope sc("nav.update_title"); update_title(); }
        { ui::perf::Scope sc("nav.update_tree_follow"); update_tree_follow(); }
    }
    { ui::perf::Scope sc("nav.favorites_visit"); app_.favorites.visit(qc::to_utf8(pane->path())); }
    // A folder's remembered view applies when it is entered, not each time its tab is selected.
    if (!restoring_ && !tabSwitch) { ui::perf::Scope sc("nav.apply_remembered_view"); apply_remembered_view(pane); }
    { ui::perf::Scope sc("nav.note_setup_changed"); note_setup_changed(); }
    { ui::perf::Scope sc("nav.update_watches"); update_watches(); }
    if (syncNav_ && !inSync_) { sync_navigation_from(pane); }
}

void MainFrame::sync_navigation_from(PanePanel* pane) {
    const auto idx = static_cast<std::size_t>(pane->index());
    const auto base = syncBase_.find(idx);
    if (base == syncBase_.end()) { return; }
    const auto rel = pane->path().lexically_relative(base->second);
    if (rel.empty() || *rel.begin() == "..") { return; }
    inSync_ = true;
    for (auto* other : visible_panes()) {
        if (other == pane) { continue; }
        const auto ob = syncBase_.find(static_cast<std::size_t>(other->index()));
        if (ob != syncBase_.end()) { other->navigate((ob->second / rel).lexically_normal()); }
    }
    inSync_ = false;
}

void MainFrame::remember_folder_view(PanePanel* pane) {
    if (!app_.settings.general.rememberFolderViews || pane->current_search_page()) { return; }
    ViewPrefs prefs;
    prefs.mode = to_core(pane->view_mode());
    prefs.sort = pane->model().options().sort;
    prefs.columns = to_core_columns(pane->columns());
    app_.settings.folderViews.put(qc::to_utf8(pane->path()), prefs);
}

void MainFrame::apply_remembered_view(PanePanel* pane) {
    if (!app_.settings.general.rememberFolderViews) { return; }
    if (auto prefs = app_.settings.folderViews.get(qc::to_utf8(pane->path()))) {
        pane->model().set_sort(prefs->sort);
        pane->apply_columns(to_ui_columns(prefs->columns));
        pane->set_view_mode(to_ui(prefs->mode));
        return;
    }
    // A folder nobody customised opens with the default order (name, folders first) instead of
    // inheriting the sort of the folder we just came from.
    SortSpec def;
    def.caseSensitive = ctx_.caseSensitive;
    const auto& cur = pane->model().options().sort;
    if (cur.key != def.key || cur.ascending != def.ascending || cur.foldersFirst != def.foldersFirst) {
        pane->model().set_sort(def);
    }
}

void MainFrame::pane_changed() {
    if (restoring_) { return; }
    { ui::perf::Scope sc("changed.note_setup_changed"); note_setup_changed(); }
    { ui::perf::Scope sc("changed.remember_folder_view"); remember_folder_view(panes_[active_]); }
}

void MainFrame::selection_changed(PanePanel* pane) {
    if (!showPreview_ || pane != panes_[active_] || pane->current_search_page()) { return; }
    auto& m = pane->model();
    if (m.selected_count() == 1) {
        const auto p = m.selected_paths().front();
        preview_->show(p);
    }
}

void MainFrame::pane_zoomed(PanePanel* pane, int direction) { pane->zoom_icons(direction); }

void MainFrame::terminal_resized(int sizeDip) {
    terminalHeightDip_ = std::max(sizeDip, 60);  // what the saved session records
    ctx_.terminalSizeDip = terminalHeightDip_;   // and what other panes start with
}

std::vector<Volume> MainFrame::volumes() {
    std::lock_guard lock(volMu_);
    return volumesCache_;
}

void MainFrame::poll_volumes() {
    if (polling_.exchange(true)) { return; }
    on_pool([this] {
        auto v = app_.platform->volumes(true);  // may block on dead mounts: worker only
        {
            std::lock_guard lock(volMu_);
            volumesCache_ = v;
        }
        volumeMonitor_->poll();
        polling_ = false;
    });
}

void MainFrame::query_free_space(const fs::path& p, std::function<void(std::optional<SpaceInfo>)> cb) {
    on_pool([this, p, cb = std::move(cb)] {
        auto r = app_.platform->free_space(p);
        CallAfter([cb, r] { cb(r ? std::optional<SpaceInfo>(*r) : std::nullopt); });
    });
}

void MainFrame::tab_menu(PanePanel* pane, int tabIndex, wxPoint) {
    wxMenu menu;
    enum { kClose = 1, kDup, kLock, kReopen, kOther, kDockRight, kDockLeft, kDockBelow, kDockAbove, kTerminal };
    menu.Append(kTerminal, with_shortcut(_("Open Terminal"), "view.terminal"));
    menu.AppendSeparator();
    menu.Append(kClose, with_shortcut(_("Close Tab"), "tab.close"))->Enable(pane->tab_count() > 1 && !pane->tab_locked(tabIndex));
    menu.Append(kDup, with_shortcut(_("Duplicate Tab"), "tab.duplicate"));
    menu.Append(kLock, with_shortcut(pane->tab_locked(tabIndex) ? _("Unlock Tab") : _("Lock Tab"), "tab.lock"));
    menu.Append(kReopen, with_shortcut(_("Reopen Closed Tab"), "tab.reopen"));
    menu.Append(kOther, _("Open in Other Pane"))->Enable(visible_panes().size() > 1);
    menu.AppendSeparator();
    // Same as dragging the tab to the pane's edge: show two folders side by side inside one pane.
    for (const auto& [id, label] : {std::pair{kDockRight, _("Dock to the Right")}, std::pair{kDockLeft, _("Dock to the Left")},
                                    std::pair{kDockBelow, _("Dock Below")}, std::pair{kDockAbove, _("Dock Above")}}) {
        menu.Append(id, label)->Enable(pane->tab_count() > 1);
    }
    switch (GetPopupMenuSelectionFromUser(menu)) {
    case kTerminal:  // this folder tab's terminal, shown in its pane
        pane_activated(pane);
        pane->select_tab(tabIndex);
        if (!pane->terminal_visible()) { pane->toggle_terminal(); }
        break;
    case kClose: pane->close_tab(tabIndex); break;
    case kDup: pane->duplicate_tab(tabIndex); break;
    case kLock: pane->toggle_lock(tabIndex); break;
    case kReopen: pane->reopen_closed_tab(); break;
    case kOther: if (auto* o = other_pane()) { o->open_tab(pane->path(), true); } break;
    case kDockRight: pane->dock_tab(tabIndex, wxRIGHT); break;
    case kDockLeft: pane->dock_tab(tabIndex, wxLEFT); break;
    case kDockBelow: pane->dock_tab(tabIndex, wxBOTTOM); break;
    case kDockAbove: pane->dock_tab(tabIndex, wxTOP); break;
    default: break;
    }
}

void MainFrame::show_context_menu(PanePanel* pane, wxPoint screenPos, bool onItem) {
    pane_activated(pane);
    const auto& ids = onItem
        ? std::vector<std::string>{"file.open-with", "", "edit.cut", "edit.copy", "edit.paste", "", "file.copy-to-other", "file.move-to-other",
                                   "file.delete", "file.rename", "", "edit.copy-path", "edit.copy-name", "file.create-symlink", "", "file.properties",
                                   "view.folder-sizes", "file.open-terminal"}
        : std::vector<std::string>{"file.new-folder", "file.new-file", "", "edit.paste", "edit.select-all", "view.refresh", "view.folder-sizes", "", "file.open-terminal", "file.properties"};
    std::unique_ptr<wxMenu> menu(make_menu(ids));
    if (onItem) {
        if (const auto r = pane->focused_row(); r && pane->model().entry(*r).is_dir()) {
            const int id = commands_.wx_id("ctx.open-new-tab");
            menu->Prepend(id, _("Open in New Tab"));
            menu->Bind(wxEVT_MENU, [this, pane, r](wxCommandEvent&) { pane->open_tab(pane->model().path_of(*r), false); }, id);
        }
    }
    // Context-menu items go through the same registry as everything else.
    menu->Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
        if (const auto* id = commands_.command_for_wx_id(e.GetId())) { commands_.run(*id); }
    });
    PopupMenu(menu.get(), ScreenToClient(screenPos));
}

void MainFrame::open_file(const fs::path& file) {
    on_pool([this, file] {
        if (auto ec = app_.platform->open_default(file)) {
            CallAfter([this, ec] { report_error(_("Could not open the file"), ec); });
        }
    });
}

// ---------------------------------------------------------------------------------------------
// File watching (visible tabs only) with debounce
// ---------------------------------------------------------------------------------------------

void MainFrame::update_watches() {
    if (!watcher_) { return; }
    std::set<fs::path> wanted;
    for (auto* p : visible_panes()) {
        for (int i = 0; i < p->tab_count(); ++i) {
            if (i == p->active_tab() && p->current_search_page() == nullptr) { wanted.insert(p->path()); }
        }
    }
    for (const auto& w : std::set<fs::path>(watched_)) {
        if (!wanted.contains(w)) {
            watcher_->Remove(wxFileName::DirName(ui::wx_from_utf8(qc::to_utf8(w))));
            watched_.erase(w);
        }
    }
    bool allWatched = true;
    for (const auto& w : wanted) {
        if (watched_.contains(w)) { continue; }
        // Limits (inotify watches) or unsupported mounts fail here: fall back to refresh-on-focus.
        if (watcher_->Add(wxFileName::DirName(ui::wx_from_utf8(qc::to_utf8(w))), wxFSW_EVENT_CREATE | wxFSW_EVENT_DELETE | wxFSW_EVENT_RENAME | wxFSW_EVENT_MODIFY)) {
            watched_.insert(w);
        } else {
            allWatched = false;
        }
    }
    watchOk_ = allWatched;  // one unwatchable folder must not switch auto-refresh off for good
    SetStatusText(watchOk_ ? _("Auto-refresh") : _("Auto-refresh off"), 1);
}

void MainFrame::on_fs_event(wxFileSystemWatcherEvent& e) {
    if (e.GetChangeType() == wxFSW_EVENT_WARNING || e.GetChangeType() == wxFSW_EVENT_ERROR) {
        watchOk_ = false;
        SetStatusText(_("Auto-refresh off"), 1);
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (dirty_.empty()) { dirtySince_ = now; }
    dirty_.insert(qc::from_utf8(ui::utf8_from_wx(e.GetPath().GetPath())));
    if (!e.GetNewPath().GetFullPath().empty()) {
        dirty_.insert(qc::from_utf8(ui::utf8_from_wx(e.GetNewPath().GetPath())));
    }
    // Debounce bursts into one incremental refresh, but never starve it: a folder that is written
    // continuously still refreshes every kMaxDirtyWait.
    constexpr auto kMaxDirtyWait = std::chrono::seconds(2);
    if (now - dirtySince_ < kMaxDirtyWait || !dirtyTimer_.IsRunning()) { dirtyTimer_.Start(300, wxTIMER_ONE_SHOT); }
}

void MainFrame::flush_dirty() {
    const auto dirs = std::move(dirty_);
    dirty_.clear();
    for (auto* p : visible_panes()) {
        for (const auto& d : dirs) {
            if (!p->current_search_page() && p->path().lexically_normal() == d.lexically_normal()) {
                p->model().refresh();
                if (showTree_ && tree_) { tree_->refresh_folder(p->path()); }
                break;
            }
        }
    }
}

}  // namespace qc::app
