// File-operation commands of the main frame. Anything that touches the disk runs on a pool
// thread; results come back through CallAfter.
#include <wx/choicdlg.h>
#include "wx_all.hpp"
#include <wx/msgdlg.h>
#include <wx/textdlg.h>
#include <wx/utils.h>
#include <wx/html/htmprint.h>
#include <wx/filedlg.h>

#include <cstdio>
#include <fstream>

#include "clipboard.hpp"
#include "conflict_dialog.hpp"
#include "format.hpp"
#include "main_frame.hpp"
#include "qc/log.hpp"
#include "qc/path_util.hpp"
#include "qc/platform/path_rules.hpp"

namespace qc::app {
namespace fs = std::filesystem;
using ui::PanePanel;

namespace {
// Fire-and-forget one-shot timer (wx has no portable "call later" for plain functions).
class OneShot : public wxTimer {
public:
    explicit OneShot(std::function<void()> f) : fn_(std::move(f)) {}
    void Notify() override {
        auto f = std::move(fn_);
        wxTheApp->CallAfter([self = this] { delete self; });
        f();
    }

private:
    std::function<void()> fn_;
};
// The wanted name if free, otherwise "name (2)", "name (3)", ...
fs::path fresh_name(IFileSystem& fsys, const fs::path& wanted, bool isDir) {
    return fsys.stat(wanted) ? unique_name(fsys, wanted, isDir) : wanted;
}
}  // namespace

void call_later(int ms, std::function<void()> f) { (new OneShot(std::move(f)))->StartOnce(ms); }

void MainFrame::report_error(const wxString& what, std::error_code ec) {
    if (app_.cli.selfTest) {  // automated runs must never wait for a click
        std::fprintf(stderr, "dialog suppressed (self-test): %s: %s\n", ui::utf8_from_wx(what).c_str(), ec.message().c_str());
        return;
    }
    wxMessageBox(what + ": " + ui::wx_from_utf8(ec.message()), "Quad Commander", wxOK | wxICON_WARNING, this);
}

std::vector<fs::path> MainFrame::selection_or_focus() {
    auto& m = active().model();
    auto paths = m.selected_paths();
    if (paths.empty()) {
        if (const auto r = active().focused_row()) { paths.push_back(m.path_of(*r)); }
    }
    return paths;
}

void MainFrame::refresh_panes(bool all) {
    for (auto* p : all ? std::vector<PanePanel*>(panes_.begin(), panes_.end()) : visible_panes()) {
        for (int i = 0; i < p->tab_count(); ++i) {
            if (i == p->active_tab() && !p->current_search_page()) {
                p->model().refresh();
                if (showTree_ && tree_) { tree_->refresh_folder(p->path()); }  // the tree lists a folder once: new and removed folders show up here
            }
        }
    }
}

// ---- copy / move / delete -----------------------------------------------------------------

void MainFrame::copy_move_to(bool move, bool ask) {
    auto sources = selection_or_focus();
    if (sources.empty()) { return; }
    fs::path dest;
    if (ask || visible_panes().size() < 2) {
        if (visible_panes().size() >= 2) {
            auto* target = pick_target_pane(true);
            if (!target) { return; }
            dest = target->path();
        } else {
            wxDirDialog d(this, move ? _("Move to...") : _("Copy to..."), ui::wx_from_utf8(qc::to_utf8(active().path())));
            if (d.ShowModal() != wxID_OK) { return; }
            dest = qc::from_utf8(ui::utf8_from_wx(d.GetPath()));
        }
    } else {
        dest = pick_target_pane(false)->path();
    }
    start_operation(move ? OpKind::Move : OpKind::Copy, std::move(sources), std::move(dest));
}

void MainFrame::delete_selection(bool permanent) {
    auto sources = selection_or_focus();
    if (sources.empty()) { return; }
    const auto& c = app_.settings.confirm;
    const bool ask = permanent ? c.deletePermanent : c.deleteToTrash;
    if (ask) {
        // Name what is affected: the item itself for one, the first few for several.
        wxString names;
        for (std::size_t i = 0; i < std::min<std::size_t>(sources.size(), 5); ++i) {
            names += "\n   " + ui::wx_from_utf8(qc::to_utf8(sources[i].filename()));
        }
        if (sources.size() > 5) { names += wxString::Format(_("\n   ... and %zu more"), sources.size() - 5); }
        const wxString msg = permanent ? wxString::Format(_("Permanently delete these %zu item(s)? This cannot be undone.%s"), sources.size(), names)
                                       : wxString::Format(_("Move these %zu item(s) to the trash?%s"), sources.size(), names);
        if (wxMessageBox(msg, _("Confirm delete"), wxYES_NO | wxICON_QUESTION, this) != wxYES) { return; }
    }
    start_operation(permanent ? OpKind::DeletePermanent : OpKind::Delete, std::move(sources), {});
}

void MainFrame::drop_files(PanePanel* pane, const std::vector<fs::path>& paths, const fs::path& dest, bool move) {
    pane_activated(pane);
    // Dropping an item onto its own folder, or into the folder it already lives in, does nothing.
    std::vector<fs::path> useful;
    for (const auto& p : paths) {
        if (p.lexically_normal() != dest.lexically_normal() && p.parent_path().lexically_normal() != dest.lexically_normal()) {
            useful.push_back(p);
        }
    }
    if (useful.empty() || dest.empty()) { return; }
    start_operation(move ? OpKind::Move : OpKind::Copy, std::move(useful), dest);
}

void MainFrame::start_operation(OpKind kind, std::vector<fs::path> sources, fs::path dest) {
    const wxString verb = kind == OpKind::Copy ? _("Copy") : kind == OpKind::Move ? _("Move") : _("Delete");
    std::string title = ui::utf8_from_wx(verb) + " " + std::to_string(sources.size()) + " item(s)";
    if (!dest.empty()) { title += " -> " + qc::to_utf8(dest); }
    // Planning walks the trees, so it runs on a worker (it can be slow on big folders/network).
    on_pool([this, kind, sources = std::move(sources), dest = std::move(dest), title = std::move(title)]() mutable {
        auto plan = std::make_shared<Plan>(make_plan(*app_.fs, kind, sources, dest));
        CallAfter([this, kind, plan, title = std::move(title)] { on_plan_ready(kind, plan, title); });
    });
}

void MainFrame::on_plan_ready(OpKind kind, std::shared_ptr<Plan> plan, std::string title) {
    if (std::getenv("QC_OPS_TRACE")) {  // troubleshooting aid: what the planner decided
        std::fprintf(stderr, "ops: plan '%s' steps=%zu issues=%zu errors=%d\n", title.c_str(), plan->steps.size(), plan->issues.size(), plan->has_errors());
        for (const auto& i : plan->issues) { std::fprintf(stderr, "ops:   issue %s (%s)\n", i.message.c_str(), i.ec.message().c_str()); }
        std::fflush(stderr);
    }
    if (plan->has_errors() && app_.cli.selfTest) {
        std::fprintf(stderr, "dialog suppressed (self-test): the operation was refused\n");
        return;
    }
    if (plan->has_errors()) {
        wxString msg;
        for (const auto& i : plan->issues) {
            if (i.severity == PlanIssue::Severity::Error) {
                msg += ui::wx_from_utf8(i.message.empty() ? i.ec.message() : i.message) + "\n  " + ui::wx_from_utf8(qc::to_utf8(i.path)) + "\n";
            }
        }
        wxMessageBox(msg, _("This operation cannot be performed"), wxOK | wxICON_ERROR, this);
        return;
    }
    for (const auto& i : plan->issues) {
        if (i.severity == PlanIssue::Severity::Warning) { SetStatusText(ui::wx_from_utf8(i.message), 0); }
    }
    auto cancelled = std::make_shared<std::atomic<bool>>(false);
    auto resolver = std::make_shared<ui::UiConflictResolver>(this, ctx_.post, cancelled);
    const auto id = app_.queue->enqueue(title, *plan, OpOptions{}, app_.fs, resolver);
    cancelFlags_[id] = cancelled;
    (void)kind;
}

void MainFrame::on_job_finished(JobId id, const JobSummary& s) {
    if (std::getenv("QC_OPS_TRACE")) {
        std::fprintf(stderr, "ops: job finished state=%d ok=%llu skipped=%llu failed=%llu\n", static_cast<int>(s.state),
                     static_cast<unsigned long long>(s.succeeded), static_cast<unsigned long long>(s.skipped), static_cast<unsigned long long>(s.failed));
        for (const auto& e : s.errors) { std::fprintf(stderr, "ops:   error %s: %s [%s] step=%d\n", qc::to_utf8(e.step.src).c_str(), e.ec.message().c_str(), e.message.c_str(), static_cast<int>(e.step.kind)); }
        std::fflush(stderr);
    }
    cancelFlags_.erase(id);
    const auto fsys = app_.fs;
    on_pool([this, fsys, s] {  // the journal snapshots files, so keep that off the UI thread
        std::lock_guard lock(undoMu_);
        undo_.record_job(*fsys, s.kind, s);
    });
    refresh_panes(true);
    if (s.failed > 0) { show_job_errors(id); }
}

void MainFrame::show_job_errors(JobId id) {
    const auto summary = app_.queue->summary(id);
    if (!summary || summary->errors.empty()) { return; }
    if (app_.cli.selfTest) {  // automated runs must never wait for a click
        std::fprintf(stderr, "dialog suppressed (self-test): %llu item(s) failed\n", static_cast<unsigned long long>(summary->failed));
        return;
    }
    wxString text = wxString::Format(_("%llu item(s) failed:\n\n"), static_cast<unsigned long long>(summary->failed));
    std::size_t shown = 0;
    for (const auto& e : summary->errors) {
        if (shown++ >= 25) { text += _("...\n"); break; }
        text += ui::wx_from_utf8(qc::to_utf8(e.step.src)) + "\n    " + ui::wx_from_utf8(e.message.empty() ? e.ec.message() : e.message) + "\n";
    }
    wxMessageDialog dlg(this, text, _("Operation finished with errors"), wxYES_NO | wxICON_WARNING);
    dlg.SetYesNoLabels(_("Retry failed items"), _("Skip"));
    if (dlg.ShowModal() == wxID_YES) { app_.queue->retry_failed(id); }
}

bool MainFrame::confirm_exit_with_jobs() {
    if (!app_.settings.confirm.exitWithRunningOperations) { return true; }
    for (const auto& j : app_.queue->jobs()) {
        if (!is_finished(j.state)) {
            return wxMessageBox(_("File operations are still running. Cancel them and quit?"), _("Quad Commander"), wxYES_NO | wxICON_QUESTION, this) == wxYES;
        }
    }
    return true;
}

// ---- clipboard ----------------------------------------------------------------------------

void MainFrame::clipboard_copy(bool cut) {
    const auto paths = selection_or_focus();
    if (paths.empty()) { return; }
    ui::clipboard_set_files(paths, cut ? ClipOp::Cut : ClipOp::Copy);
}

void MainFrame::clipboard_paste(bool forceMove) {
    const auto clip = ui::clipboard_get_files();
    if (!clip) { return; }
    const bool move = forceMove || clip->op == ClipOp::Cut;
    start_operation(move ? OpKind::Move : OpKind::Copy, clip->paths, active().path());
}

// ---- create / rename / link ---------------------------------------------------------------

void MainFrame::after_refresh_rename(PanePanel* pane, std::string name) {
    // Wait (without blocking) until the refresh shows the new item, then start inline rename.
    auto tries = std::make_shared<int>(0);
    auto poll = std::make_shared<std::function<void()>>();
    *poll = [this, pane, name, tries, poll] {
        if (pane->model().loading() || !pane->model().row_of(name)) {
            if (++*tries < 60) { call_later(50, [poll] { (*poll)(); }); }
            return;
        }
        pane->model().select_names({name});
        pane->model().set_focus_name(name);
        pane->focus_content();
        pane->begin_rename();
    };
    (*poll)();
}

void MainFrame::new_folder() {
    auto* pane = &active();
    const auto dir = pane->path();
    on_pool([this, pane, dir] {
        const auto target = fresh_name(*app_.fs, dir / "New folder", true);
        if (auto ec = app_.fs->make_dir(target)) {
            CallAfter([this, ec] { report_error(_("Could not create the folder"), ec); });
            return;
        }
        {
            std::lock_guard lock(undoMu_);
            undo_.record_new_folder(*app_.fs, target);
        }
        CallAfter([this, pane, name = qc::to_utf8(target.filename())] {
            pane->model().refresh();
            after_refresh_rename(pane, name);
        });
    });
}

void MainFrame::new_file() {
    auto* pane = &active();
    const auto dir = pane->path();
    on_pool([this, pane, dir] {
        const auto target = fresh_name(*app_.fs, dir / "New file.txt", false);
        std::error_code ec;
        {
            std::ofstream out(target, std::ios::binary | std::ios::trunc);
            if (!out) { ec = std::make_error_code(std::errc::permission_denied); }
        }
        if (ec) { CallAfter([this, ec] { report_error(_("Could not create the file"), ec); }); return; }
        CallAfter([this, pane, name = qc::to_utf8(target.filename())] {
            pane->model().refresh();
            after_refresh_rename(pane, name);
        });
    });
}

void MainFrame::rename_item(PanePanel* pane, const std::string& oldName, const wxString& newName) {
    const auto nn = ui::utf8_from_wx(newName);
    if (nn == oldName) { return; }
    if (const auto bad = validate_filename(nn)) {
        wxMessageBox(wxString::Format(_("\"%s\" is not a valid file name (%s)."), newName, ui::wx_from_utf8(std::string(*bad))), _("Rename"), wxOK | wxICON_WARNING, this);
        return;
    }
    const auto from = pane->path() / qc::from_utf8(oldName);
    const auto to = pane->path() / qc::from_utf8(nn);
    on_pool([this, pane, from, to, nn] {
        // A case-only rename on a case-insensitive volume names the same file: allow it.
        const auto existing = app_.fs->stat(to);
        const auto same = existing ? app_.fs->same_file(from, to) : std::expected<bool, std::error_code>(false);
        if (existing && !(same && *same)) {
            CallAfter([this] { wxMessageBox(_("An item with that name already exists."), _("Rename"), wxOK | wxICON_WARNING, this); });
            return;
        }
        if (auto ec = app_.fs->rename(from, to)) {
            CallAfter([this, ec] { report_error(_("Rename failed"), ec); });
            return;
        }
        {
            std::lock_guard lock(undoMu_);
            undo_.record_rename(*app_.fs, from, to);
        }
        CallAfter([pane, nn] {
            pane->model().set_focus_name(nn);
            pane->model().select_names({nn});
            pane->model().refresh();
        });
    });
}

void MainFrame::create_link(bool hard) {
    const auto sources = selection_or_focus();
    auto* pane = &active();
    on_pool([this, hard, sources, pane] {
        for (const auto& src : sources) {
            const auto link = fresh_name(*app_.fs, src.parent_path() / (qc::to_utf8(src.filename()) + " - link"), false);
            const auto ec = hard ? app_.fs->create_hardlink(src, link) : app_.fs->create_symlink(src, link);
            if (ec) { CallAfter([this, ec] { report_error(_("Could not create the link"), ec); }); return; }
        }
        CallAfter([pane] { pane->model().refresh(); });
    });
}

void MainFrame::batch_rename() {
    auto& m = active().model();
    const auto names = m.selected_names();
    if (names.size() < 1) { return; }
    std::vector<RenameItem> items;
    for (const auto& n : names) {
        if (const auto r = m.row_of(n)) { items.push_back({n, m.entry(*r).mtime, m.entry(*r).is_dir()}); }
    }
    auto* pane = &active();
    const auto dir = pane->path();
    on_pool([this, items, dir, pane] {
        auto children = app_.fs->list_children(dir);
        CallAfter([this, items, dir, pane, children] {
            std::vector<std::string> existing;
            if (children) { for (const auto& c : *children) { existing.push_back(qc::to_utf8(c.filename())); } }
            ui::BatchRenameDialog dlg(this, items, existing);
            if (dlg.ShowModal() != wxID_OK) { return; }
            const auto steps = dlg.steps();
            const auto renamed = dlg.renamed_count();
            on_pool([this, steps, dir, pane, renamed] {
                // All or nothing: a failure rolls back the renames already made.
                const auto res = qc::apply_rename_steps(*app_.fs, dir, steps);
                if (res.ec) {
                    CallAfter([this, res] {
                        report_error(wxString::Format(_("Batch rename of \"%s\" failed; nothing was renamed"),
                                                      ui::wx_from_utf8(res.failedName)), res.ec);
                    });
                }
                if (!res.applied.empty()) {
                    std::vector<qc::UndoJournal::Move> moves;
                    for (const auto& s : res.applied) {
                        moves.emplace_back(dir / qc::from_utf8(s.from), dir / qc::from_utf8(s.to));
                    }
                    std::lock_guard lock(undoMu_);
                    undo_.record_batch_rename(*app_.fs, moves, res.ec ? moves.size() : renamed);
                }
                CallAfter([pane] { pane->model().refresh(); });
            });
        });
    });
}

void MainFrame::undo_last() {
    on_pool([this] {
        UndoResult r;
        {
            std::lock_guard lock(undoMu_);
            r = undo_.undo(*app_.fs);
        }
        CallAfter([this, r] {
            if (!r.ok) {
                wxMessageBox(ui::wx_from_utf8(r.message.empty() ? r.ec.message() : r.message), _("Undo"), wxOK | wxICON_INFORMATION, this);
            }
            refresh_panes(true);
        });
    });
}

void MainFrame::open_with() {
    const auto paths = selection_or_focus();
    if (paths.empty()) { return; }
    // The list comes from the system (shell handlers / desktop entries for this file type); reading it
    // can touch the registry or disk, so it happens on a worker and the menu opens when it is ready.
    on_pool([this, paths] {
        auto apps = app_.platform->open_with_apps(paths.front());
        CallAfter([this, paths, apps = std::move(apps)] {
            wxMenu menu;
            for (std::size_t i = 0; i < apps.size(); ++i) {
                menu.Append(static_cast<int>(i) + 1, ui::wx_from_utf8(apps[i].name));
            }
            if (apps.empty()) { menu.Append(wxID_ANY, _("(no registered applications)"))->Enable(false); }
            menu.AppendSeparator();
            constexpr int kChoose = 10000, kCustom = 10001;
            menu.Append(kChoose, _("Choose application..."));
            menu.Append(kCustom, _("Custom command..."));
            const int pick = GetPopupMenuSelectionFromUser(menu, ScreenToClient(wxGetMousePosition()));
            OpenWithApp chosen;
            if (pick >= 1 && static_cast<std::size_t>(pick) <= apps.size()) {
                chosen = apps[static_cast<std::size_t>(pick) - 1];
            } else if (pick == kChoose) {
                wxFileDialog d(this, _("Choose an application"), "", "",
#ifdef __WXMSW__
                               _("Programs (*.exe)|*.exe|All files|*.*"),
#else
                               _("All files|*"),
#endif
                               wxFD_OPEN | wxFD_FILE_MUST_EXIST);
                if (d.ShowModal() != wxID_OK) { return; }
                chosen = {ui::utf8_from_wx(d.GetFilename()), "\"" + ui::utf8_from_wx(d.GetPath()) + "\" {path}"};
            } else if (pick == kCustom) {
                wxTextEntryDialog d(this, _("Command (use {path} for the file):"), _("Open with"), "");
                if (d.ShowModal() != wxID_OK || d.GetValue().empty()) { return; }
                chosen = {"custom", ui::utf8_from_wx(d.GetValue())};
                if (chosen.id.find("{path}") == std::string::npos) { chosen.id += " {path}"; }
            } else {
                return;
            }
            on_pool([this, paths, chosen] {
                for (const auto& p : paths) {
                    if (auto ec = app_.platform->open_with_app(p, chosen)) {
                        CallAfter([this, ec] { report_error(_("Could not start the program"), ec); });
                        return;
                    }
                }
            });
        });
    });
}

void MainFrame::show_properties() {
    auto paths = active().current_search_page() ? std::vector<fs::path>{} : selection_or_focus();
    if (paths.empty()) { paths.push_back(active().path()); }
    ui::PropertiesDialog dlg(this, ctx_, *app_.platform, paths);
    dlg.ShowModal();
}

// ---- search / export / print --------------------------------------------------------------

void MainFrame::run_search() {
    ui::SearchDialog dlg(this, active().path());
    if (dlg.ShowModal() != wxID_OK) { return; }
    auto spec = dlg.spec();
    auto* pane = &active();
    auto* view = new ui::SearchResultsView(this, ctx_, spec);  // re-parented into the tab strip
    view->onStatus = [this](const wxString& s) { SetStatusText(s, 0); };
    view->onOpen = [this, pane](const fs::path& p) {
        std::error_code ec;
        const auto st = app_.fs->stat(p);
        if (st && st->is_dir()) { pane->navigate(p); } else { open_file(p); }
    };
    view->onReveal = [pane](const fs::path& p) { pane->navigate(p.parent_path()); };
    pane->add_search_tab(_("Search: ") + ui::wx_from_utf8(qc::to_utf8(spec.root.filename())), view);
}

void MainFrame::export_listing_to_file(ui::ExportFormat fmt) {
    const char* ext[] = {"csv", "txt", "html"};
    const auto i = static_cast<std::size_t>(fmt);
    wxFileDialog d(this, _("Export file list"), "", wxString("files.") + ext[i], wxString("*.") + ext[i] + "|*." + ext[i], wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
    if (d.ShowModal() != wxID_OK) { return; }
    const auto text = ui::export_listing(active().model(), active().columns(), fmt);  // current sort, filter, columns
    const auto path = qc::from_utf8(ui::utf8_from_wx(d.GetPath()));
    on_pool([this, text, path] {
        if (auto ec = write_file_atomic(path, text)) { CallAfter([this, ec] { report_error(_("Export failed"), ec); }); }
    });
}

void MainFrame::print_listing() {
    static wxHtmlEasyPrinting* printer = new wxHtmlEasyPrinting(_("Quad Commander"), this);
    const auto html = ui::export_listing(active().model(), active().columns(), ui::ExportFormat::Html);
    printer->PreviewText(wxString::FromUTF8(html.data(), html.size()));
}

}  // namespace qc::app
