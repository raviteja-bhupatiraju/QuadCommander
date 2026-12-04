#include "self_test.hpp"
#include "tool_dialogs.hpp"
#include "qc/search.hpp"
#include "wx_all.hpp"

#ifdef _WIN32
#include <windows.h>
#endif
#include <wx/app.h>
#include <wx/uiaction.h>
#include <wx/display.h>
#include <wx/dcclient.h>
#include <wx/dcscreen.h>
#include <wx/dcmemory.h>
#include <wx/utils.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>

#include "main_frame.hpp"
#include "settings_dialog.hpp"
#include "perf.hpp"
#include "qc/path_util.hpp"

namespace qc::app {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {
struct Failure {};

class SelfTest {
public:
    SelfTest(MainFrame& f, AppContext& a) : frame_(f), app_(a) {}

    int run() {
        const auto root = fs::temp_directory_path() / ("qc-selftest-" + std::to_string(Clock::now().time_since_epoch().count()));
        std::error_code ec;
        fs::create_directories(root, ec);
        int rc = 0;
        try {
            body(root);
            std::printf("self-test: all checks passed\n");
        } catch (const Failure&) {
            rc = 1;
        }
        fs::remove_all(root, ec);  // only the temp folder created above
        fs::remove_all(app_.configDir, ec);
        return rc;
    }

private:
    void check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "self-test FAILED: %s\n", what);
            throw Failure{};
        }
        std::printf("  ok: %s\n", what);
        std::fflush(stdout);
    }

    bool wait_until(const std::function<bool()>& pred, int ms = 8000) {
        const auto end = Clock::now() + std::chrono::milliseconds(ms);
        while (Clock::now() < end) {
            wxYield();
            if (pred()) { return true; }
            wxMilliSleep(5);
        }
        return pred();
    }

    bool idle() {
        for (std::size_t i = 0; i < 4; ++i) {
            if (frame_.pane(i).model().loading()) { return false; }
        }
        for (const auto& j : frame_.queue().jobs()) {
            if (!is_finished(j.state)) { return false; }
        }
        return true;
    }

    void settle() {
        wait_until([&] { return idle(); });
        for (int i = 0; i < 20; ++i) { wxYield(); wxMilliSleep(5); }  // let queued UI callbacks drain
    }

    void touch(const fs::path& p, const std::string& text = "x") { std::ofstream(p) << text; }

    void body(const fs::path& root) {
        for (const char* d : {"a", "b", "c", "d"}) {
            fs::create_directories(root / d);
            for (int i = 1; i <= 5; ++i) { touch(root / d / (std::string(d) + std::to_string(i) + ".txt"), std::string(i * 100, 'x')); }
        }
        touch(root / "a" / "photo.png");
        // No modal prompts while scripted.
        app_.settings.confirm = {false, false, false, false, false};
        if (const char* probe = std::getenv("QC_PRINT_OPENWITH")) {  // dev aid: list what the system offers for a file
            for (const auto& a : app_.platform->open_with_apps(qc::from_utf8(probe))) { std::printf("  open-with: %s  [%s]\n", a.name.c_str(), a.id.c_str()); }
            std::fflush(stdout);
        }
        auto& reg = frame_.commands();

        // --- four panes on four folders
        check(reg.run("layout.grid4"), "layout.grid4");
        const char* names[] = {"a", "b", "c", "d"};
        for (std::size_t i = 0; i < 4; ++i) { frame_.pane(i).navigate(root / names[i]); }
        settle();
        for (std::size_t i = 0; i < 4; ++i) {
            std::printf("  pane %zu: path=%s rows=%zu loading=%d\n", i, frame_.pane(i).path().string().c_str(), frame_.pane(i).model().row_count(), frame_.pane(i).model().loading());
        }
        if (std::getenv("QC_RESIZE_BENCH")) {  // dev aid (with QC_PERF=1): a storm of window sizes, as a drag-resize makes
            frame_.Show();
            const auto start = Clock::now();
            for (int i = 0; i < 300; ++i) {
                {
                    ui::perf::Scope sc("bench.resize");
                    frame_.SetSize(900 + (i * 37) % 500, 560 + (i * 53) % 300);
                    frame_.Update();
                }
                wxYield();
            }
            std::printf("  resize bench: 300 sizes in %.0f ms\n", std::chrono::duration<double, std::milli>(Clock::now() - start).count());
        }
        if (const char* shot = std::getenv("QC_SCREENSHOT")) {  // dev aid: dump the window to a PNG
            frame_.Raise();
            {
                const wxRect area = wxDisplay(0u).GetClientArea();
                std::printf("  geometry: frame %dx%d at %d,%d  client-area %dx%d  scale %.2f  panes:", frame_.GetSize().x, frame_.GetSize().y,
                            frame_.GetPosition().x, frame_.GetPosition().y, area.width, area.height, frame_.GetContentScaleFactor());
                for (std::size_t i = 0; i < 4; ++i) { std::printf(" %dx%d", frame_.pane(i).GetSize().x, frame_.pane(i).GetSize().y); }
                std::printf("\n");
            }
            for (int i = 0; i < 40; ++i) { wxYield(); wxMilliSleep(10); }
            wxScreenDC dc;
            const wxSize sz = frame_.GetSize();
            const wxPoint pos = frame_.GetScreenPosition();
            wxBitmap bmp(sz.x, sz.y);
            wxMemoryDC mem(bmp);
            mem.Blit(0, 0, sz.x, sz.y, &dc, pos.x, pos.y);
            mem.SelectObject(wxNullBitmap);
            bmp.SaveFile(shot, wxBITMAP_TYPE_PNG);
        }
        if (const char* shot = std::getenv("QC_SCREENSHOT_DIALOG")) {  // dev aid: capture the saved-workspaces dialog
            frame_.saved_workspaces().save("Work", frame_.capture_session());
            frame_.saved_workspaces().save("Review", frame_.capture_session());
            WorkspacesDialog dlg(&frame_, frame_.saved_workspaces(), [](const std::string&) {});
            dlg.Show();
            for (int i = 0; i < 40; ++i) { wxYield(); wxMilliSleep(10); }
            wxScreenDC dc;
            const wxSize sz = dlg.GetSize();
            const wxPoint pos = dlg.GetScreenPosition();
            wxBitmap bmp(sz.x, sz.y);
            wxMemoryDC mem(bmp);
            mem.Blit(0, 0, sz.x, sz.y, &dc, pos.x, pos.y);
            mem.SelectObject(wxNullBitmap);
            bmp.SaveFile(shot, wxBITMAP_TYPE_PNG);
            dlg.Destroy();
            frame_.saved_workspaces().remove("Work");
            frame_.saved_workspaces().remove("Review");
        }
        check(frame_.pane(0).model().row_count() == 6 && frame_.pane(1).model().row_count() == 5, "four panes list their folders");

        // --- layouts switch without losing pane state
        for (const char* l : {"layout.single", "layout.two-vertical", "layout.two-horizontal", "layout.three-left", "layout.three-right",
                              "layout.three-top", "layout.three-bottom", "layout.grid4"}) {
            check(reg.run(l), l);
            wxYield();
        }
        bool kept = true;
        for (std::size_t i = 0; i < 4; ++i) { kept = kept && frame_.pane(i).path() == root / names[i]; }
        check(kept, "pane paths survive every layout switch");

        // --- copy to the other pane (F5)
        frame_.activate_pane(0);
        frame_.pane(0).model().select_names({"a1.txt", "a2.txt"});
        check(reg.run("file.copy-to-other"), "file.copy-to-other");
        settle();
        check(fs::exists(root / "b" / "a1.txt") && fs::exists(root / "b" / "a2.txt") && fs::exists(root / "a" / "a1.txt"), "copy produced files and kept the sources");
        check(fs::file_size(root / "b" / "a2.txt") == 200, "copied content size matches");

        // --- move to the other pane (F6)
        frame_.pane(0).model().select_names({"a3.txt"});
        check(reg.run("file.move-to-other"), "file.move-to-other");
        settle();
        check(fs::exists(root / "b" / "a3.txt") && !fs::exists(root / "a" / "a3.txt"), "move relocated the file");

        // --- undo the move
        check(reg.run("edit.undo"), "edit.undo");
        wait_until([&] { return fs::exists(root / "a" / "a3.txt"); });
        check(fs::exists(root / "a" / "a3.txt") && !fs::exists(root / "b" / "a3.txt"), "undo moved the file back");

        // --- new folder, rename, permanent delete (never the real trash in a test)
        frame_.activate_pane(2);
        check(reg.run("file.new-folder"), "file.new-folder");
        wait_until([&] { return fs::exists(root / "c" / "New folder"); });
        check(fs::exists(root / "c" / "New folder"), "new folder created");
        settle();
        frame_.rename_item(&frame_.pane(2), "New folder", "Renamed");
        wait_until([&] { return fs::exists(root / "c" / "Renamed"); });
        check(fs::exists(root / "c" / "Renamed"), "inline rename applied");
        settle();
        frame_.pane(2).model().select_names({"c1.txt", "c2.txt"});
        check(reg.run("file.delete-permanent"), "file.delete-permanent");
        settle();
        check(!fs::exists(root / "c" / "c1.txt") && fs::exists(root / "c" / "c3.txt"), "permanent delete removed only the selection");

        // --- folder sizes in the size column (Alt+Shift+Enter)
        std::ofstream(root / "c" / "Renamed" / "payload.bin", std::ios::binary) << std::string(300, 'x');
        frame_.pane(2).model().select_none();
        check(reg.run("view.folder-sizes"), "view.folder-sizes");
        const auto measured = [&] {
            const auto& m = frame_.pane(2).model();
            const auto r = m.row_of("Renamed");
            return r && (m.entry(*r).flags & kSizeKnown) && m.entry(*r).size == 300;
        };
        wait_until(measured);
        check(measured(), "folder size measured into the size column");

        // --- tabs
        frame_.activate_pane(1);
        const int tabs0 = frame_.pane(1).tab_count();
        reg.run("tab.new");
        check(frame_.pane(1).tab_count() == tabs0 + 1, "tab.new");
        frame_.pane(1).navigate(root / "d");
        settle();
        check(reg.run("tab.close"), "tab.close");
        check(frame_.pane(1).tab_count() == tabs0, "tab closed");
        reg.run("tab.reopen");
        check(frame_.pane(1).tab_count() == tabs0 + 1, "closed tab reopened");
        frame_.pane(1).toggle_lock(frame_.pane(1).active_tab());
        check(frame_.pane(1).tab_locked(frame_.pane(1).active_tab()), "tab locked");
        frame_.pane(1).toggle_lock(frame_.pane(1).active_tab());

        // --- filter, sort, selection
        frame_.activate_pane(3);
        frame_.pane(3).set_filter(FilterMode::Wildcard, "*3.txt;*5.txt");
        settle();
        check(frame_.pane(3).model().row_count() == 2, "wildcard filter");
        frame_.pane(3).set_filter(FilterMode::Regex, "([bad");
        settle();
        check(!frame_.pane(3).model().filter().error().empty() && frame_.pane(3).model().row_count() == 5, "invalid regex reports an error and shows everything");
        frame_.pane(3).set_filter(FilterMode::Substring, "");
        settle();
        frame_.pane(3).model().toggle_sort(SortKey::Size);
        frame_.pane(3).model().toggle_sort(SortKey::Size);
        settle();
        check(frame_.pane(3).model().name(0) == "d5.txt", "sort by size descending");
        reg.run("edit.select-all");
        check(frame_.pane(3).model().selected_count() == 5, "select all");
        reg.run("edit.invert");
        check(frame_.pane(3).model().selected_count() == 0, "invert selection");

        if (const char* shot = std::getenv("QC_SCREENSHOT_TERMINAL")) {  // dev aid (Windows): embedded terminal
            reg.run("view.terminal");
            for (int i = 0; i < 500; ++i) { wxYield(); wxMilliSleep(20); }  // give PowerShell time to show its prompt
            const wxSize sz = frame_.GetSize();
            const wxPoint pos = frame_.GetScreenPosition();
            wxBitmap bmp(sz.x, sz.y);
#ifdef _WIN32
            {   // CAPTUREBLT includes layered/GPU-composited windows such as the modern console
                HDC screen = GetDC(nullptr);
                wxMemoryDC mem(bmp);
                BitBlt(reinterpret_cast<HDC>(mem.GetHDC()), 0, 0, sz.x, sz.y, screen, pos.x, pos.y, SRCCOPY | CAPTUREBLT);
                mem.SelectObject(wxNullBitmap);
                ReleaseDC(nullptr, screen);
            }
#else
            wxScreenDC dc;
            wxMemoryDC mem(bmp);
            mem.Blit(0, 0, sz.x, sz.y, &dc, pos.x, pos.y);
            mem.SelectObject(wxNullBitmap);
#endif
            bmp.SaveFile(shot, wxBITMAP_TYPE_PNG);
            reg.run("view.terminal");  // hide again; the shell is ended with the window
        }

        #if wxUSE_UIACTIONSIMULATOR && defined(_WIN32)  // GTK would start a file drag instead; Windows/Wine behave
        if (std::getenv("QC_TEST_DRAG")) {  // dev aid: drag the vertical sash with the (simulated) mouse
            reg.run("layout.grid4");
            frame_.area().set_fractions({0.5, 0.5, 0.5});
            for (int i = 0; i < 30; ++i) { wxYield(); wxMilliSleep(10); }
            const wxRect left = frame_.pane(0).GetScreenRect();
            const wxPoint sash(left.GetRight() - 1, left.y + left.height / 2);  // inside the pane gutter, left of the divider
            wxUIActionSimulator mouse;
            mouse.MouseMove(sash);
            wxYield(); wxMilliSleep(100);
            mouse.MouseDown();
            for (int step = 1; step <= 10; ++step) { mouse.MouseMove(sash.x + step * 40, sash.y); wxYield(); wxMilliSleep(30); }
            mouse.MouseUp();
            for (int i = 0; i < 30; ++i) { wxYield(); wxMilliSleep(10); }
            std::printf("  drag result: first splitter fraction now %.3f (was 0.5)\n", frame_.capture_session().splitters[0]);
            std::fflush(stdout);
            frame_.area().set_fractions({0.5, 0.5, 0.5});
        }
#endif

#ifdef _WIN32
        const bool testTerminal = std::getenv("QC_TEST_TERMINAL") != nullptr;  // needs ConPTY (not in Wine)
#else
        const bool testTerminal = true;  // a POSIX pty: always available
#endif
        if (testTerminal) {  // the integrated terminal: in its pane, one set per folder tab
            reg.run("view.terminal");
            check(frame_.terminal_visible() && frame_.terminal_count_for_active() == 1, "F4 opens a terminal with one tab in the active pane");
            {
                const auto here = frame_.active_index();
                const auto other = here == 0 ? std::size_t{1} : std::size_t{0};
                check(!frame_.pane(other).terminal_visible(), "the other panes stay as they were");
                frame_.activate_pane(other);
                wxYield();
                check(frame_.pane(here).terminal_visible() && !frame_.pane(other).terminal_visible(),
                      "activating another pane leaves the terminal where it was");
                frame_.activate_pane(here);
                wxYield();
            }
            reg.run("terminal.new-tab");
            check(frame_.terminal_count_for_active() == 2, "a second terminal tab opens beside it");
            reg.run("tab.new");
            wxYield();
            check(!frame_.terminal_visible() && frame_.terminal_count_for_active() == 0, "a new folder tab starts without terminals");
            reg.run("view.terminal");
            check(frame_.terminal_visible() && frame_.terminal_count_for_active() == 1, "F4 there gives that folder tab its own terminal");
            frame_.active().select_tab(0);
            wxYield();
            check(frame_.terminal_visible() && frame_.terminal_count_for_active() == 2, "switching back shows the first tab's two terminals");
            reg.run("view.terminal");
            check(!frame_.terminal_visible(), "F4 hides the terminal (shells keep running)");
            reg.run("view.terminal");
            check(frame_.terminal_visible() && frame_.terminal_count_for_active() == 2, "F4 again brings the same terminals back");
            {
                auto& pane = frame_.active();
                const auto saved = pane.state();
                check(!saved.tabs[static_cast<std::size_t>(saved.activeTab)].terminals.empty() &&
                          saved.tabs[static_cast<std::size_t>(saved.activeTab)].terminalShown,
                      "the saved tab records its terminals and that they were open");
                pane.restore(saved);  // as after a restart: the shells start again, in the tab's folder
                for (int i = 0; i < 40; ++i) { wxYield(); wxMilliSleep(10); }
                check(frame_.terminal_visible() && frame_.terminal_count_for_active() == 2, "restoring starts the terminals again");
            }
            frame_.active().select_tab(1);
            frame_.active().close_tab(1);  // closing a folder tab ends its terminals
            wxYield();
            frame_.active().select_tab(0);
            wxYield();
            reg.run("view.terminal");  // hide before the rest of the run
        }

        // --- tabs can be docked side by side inside a pane
        {
            auto& pane = frame_.pane(1);
            while (pane.tab_count() < 2) { pane.open_tab(root / "d", false); }
            pane.dock_tab(1, wxRIGHT);
            wxYield();
            check(pane.tab_count() == 2, "a second folder tab docked beside the first");
            const auto saved = pane.state();
            check(saved.dock == "c1,r1" && saved.tabs.size() == 2, "the saved pane records the two strips");
            pane.restore(saved);
            for (int i = 0; i < 10; ++i) { wxYield(); wxMilliSleep(5); }
            check(!pane.dock_pending(), "the strips are rebuilt as soon as the pane has its size");
            const auto again = pane.state();
            check(pane.tab_count() == 2 && again.dock == saved.dock, "restoring brings the docked tabs back side by side");
            pane.open_tab(root / "d", true);  // joins the active strip
            wxYield();
            const auto three = pane.state();
            pane.restore(three);
            for (int i = 0; i < 10; ++i) { wxYield(); wxMilliSleep(5); }
            check(pane.state().dock == three.dock && pane.tab_count() == 3, "a strip with two tabs round-trips too");
            while (pane.tab_count() > 1) { pane.close_tab(pane.tab_count() - 1); }
        }

        // --- the resize cursor is offered only on the gutter beside a divider, never inside the pane
        {
            auto& pane = frame_.pane(0);  // top-left in the grid: its bottom edge touches the row divider
            const wxSize ps = pane.GetClientSize();
            wxSetCursorEvent inside(ps.x / 2, ps.y / 2);
            inside.SetEventObject(&pane);
            pane.GetEventHandler()->ProcessEvent(inside);
            check(!inside.HasCursor(), "no resize cursor inside the pane");
            wxSetCursorEvent edge(ps.x / 2, ps.y - 1);
            edge.SetEventObject(&pane);
            pane.GetEventHandler()->ProcessEvent(edge);
            check(edge.HasCursor(), "resize cursor on the gutter at the pane edge");
            wxSetCursorEvent beyond(ps.x / 2, ps.y - pane.FromDIP(12));
            beyond.SetEventObject(&pane);
            pane.GetEventHandler()->ProcessEvent(beyond);
            check(!beyond.HasCursor(), "no resize cursor 12 px inside the edge");
        }

        // --- Ctrl+L focuses the address bar (F4 belongs to the terminal)
        check(frame_.shortcut_for("nav.address") == "Ctrl+L" && frame_.shortcut_for("view.terminal") == "F4", "Ctrl+L is the address bar, F4 the terminal");
        reg.run("nav.address");
        wxYield();
        check(frame_.active().address_editing(), "nav.address puts the address bar into edit mode");
        
        frame_.active().focus_content();
        wxYield();

        // --- view modes
        for (const char* m : {"view.list", "view.icons", "view.thumbs", "view.details"}) {
            check(reg.run(m), m);
            wxYield();
        }
        check(frame_.pane(3).model().row_count() == 5, "view modes keep the model");

        // --- maximize / restore, pane focus
        reg.run("layout.maximize");
        reg.run("layout.maximize");
        reg.run("pane.focus-2");
        check(frame_.active_index() == 1, "pane.focus-2");

        // --- session round trip through the text format
        const auto session = frame_.capture_session();
        const auto reparsed = load_layout(save_layout(session));
        check(!reparsed.usedDefaults && reparsed.session == session, "session text round trip");

        // --- a search-results tab has no folder model: nothing may dereference it (this used to crash on the next idle)
        {
            auto& pane = frame_.active();
            SearchSpec spec;
            spec.root = root;
            auto* view = new ui::SearchResultsView(&frame_, frame_.view_context(), spec);
            const int before = pane.tab_count();
            pane.add_search_tab("Search: test", view);
            wxYield();
            check(pane.tab_count() == before + 1 && pane.current_search_page() != nullptr, "a search-results tab is opened and selected");
            bool survived = true;
            for (const auto& id : reg.ids()) { survived = survived && (reg.is_enabled(id) || true); }  // every enable check runs
            check(survived && !reg.is_enabled("file.delete") && !reg.is_enabled("edit.copy"), "commands that need a selection are off on a search tab");
            check(!pane.path().empty(), "the pane still has a folder to answer path() with");
            check(!reg.run("file.delete") , "Delete on a search tab does nothing");
            wxYield();
            pane.close_tab(pane.tab_count() - 1);
            wxYield();
            check(pane.current_search_page() == nullptr, "closing the search tab returns to the folder tabs");
        }

        // --- a terminal size the user sets is what the saved session records
        frame_.terminal_resized(333);
        check(frame_.capture_session().panels.terminalHeight == 333, "the terminal size a pane reports is saved with the session");

        // --- what a pane keeps beyond folders: docked strips, terminals, icon size (frame level)
        {
            auto rich = frame_.capture_session();
            auto& pane = rich.panes[0];
            pane.tabs.push_back(pane.tabs[0]);
            pane.tabs[0].iconSize = 128;
            pane.tabs[0].terminals = {{"", "Shell"}};
            pane.tabs[0].terminalShown = false;  // kept for later; started when the tab asks for it
            pane.dock = "c1,r1";
            frame_.apply_session(rich, false);
            settle();
            const auto back = frame_.capture_session();
            check(back.panes[0].dock == "c1,r1" && back.panes[0].tabs.size() == 2, "applying then capturing keeps the docked strips");
            check(back.panes[0].tabs[0].iconSize == 128 && back.panes[0].tabs[0].terminals.size() == 1 &&
                      back.panes[0].tabs[0].terminals[0].label == "Shell",
                  "icon size and terminals survive applying and capturing a session");
            frame_.apply_session(session, false);
            settle();
        }

        // --- saved workspaces: save a setup, change everything, switch back
        reg.run("layout.two-vertical");
        frame_.pane(1).navigate(root / "d");
        settle();
        check(!frame_.saved_workspaces().save("Work", frame_.capture_session()), "save a workspace");
        reg.run("layout.single");
        frame_.pane(1).navigate(root / "a");
        settle();
        frame_.switch_to_workspace("Work");
        settle();
        check(frame_.layout() == LayoutKind::TwoVertical && frame_.pane(1).path() == root / "d", "opening a saved workspace restores layout and folders");
        check(frame_.saved_workspaces().active() == "Work", "the workspace in use is remembered");
        wait_until([] { return false; }, 1200);  // let the baseline settle (the timer runs inside wxYield)
        check(!reg.is_enabled("workspace.save"), "Save is off while the setup matches the saved workspace");
        frame_.pane(0).navigate(root / "b");
        check(wait_until([&] { return reg.is_enabled("workspace.save"); }, 3000), "Save lights up after a change");
        check(reg.run("workspace.save"), "workspace.save saves the change");
        check(!reg.is_enabled("workspace.save"), "Save is off again after saving");
        wait_until([] { return false; }, 1200);
        check(!reg.is_enabled("workspace.save"), "a saved setup stays saved once the panes settle");
        frame_.activate_pane(1);
        wait_until([] { return false; }, 800);
        check(!reg.is_enabled("workspace.save"), "moving the focus to another pane is not a change");
        frame_.pane(0).navigate(root / "c");
        check(wait_until([&] { return reg.is_enabled("workspace.save"); }, 3000), "a new change lights the button");
        frame_.recheck_workspace_against_file();
        check(reg.is_enabled("workspace.save"), "unsaved changes still show after a restart (compared with the file)");
        frame_.pane(0).navigate(root / "b");
        check(wait_until([&] { return !reg.is_enabled("workspace.save"); }, 3000), "undoing the change by hand clears it");
        const auto reloaded = frame_.saved_workspaces().load("Work");
        check(reloaded.has_value() && reloaded->panes[0].tabs[0].path == qc::to_utf8(root / "b"), "the saved workspace holds the saved folder");

        // --- several workspaces open at once (tabs); switching keeps unsaved changes
        const auto& ws = frame_.workspaces();
        check(ws.size() == 2 && ws.current().name == "Work", "a saved workspace opens as a tab next to the unsaved one");
        check(!frame_.saved_workspaces().save("Other", frame_.capture_session()), "save a second workspace");
        frame_.pane(0).navigate(root / "c");  // an unsaved change in "Work"
        check(wait_until([&] { return reg.is_enabled("workspace.save"); }, 3000), "Work has an unsaved change");
        const auto* workPane = &frame_.pane(0);
        frame_.switch_to_workspace("Other");
        settle();
        check(ws.size() == 3 && ws.current().name == "Other" && frame_.pane(0).path() == root / "b", "the second workspace opens in its own tab");
        check(ws.at(*ws.find("Work")).dirty, "the parked tab remembers its unsaved change");
        frame_.select_workspace(*ws.find("Work"));
        check(&frame_.pane(0) == workPane && frame_.pane(0).model().row_count() > 0,
              "switching back shows the same, still loaded panes at once");
        settle();
        check(frame_.pane(0).path() == root / "c" && reg.is_enabled("workspace.save"), "switching back restores the unsaved change");
        frame_.pane(0).navigate(root / "b");
        check(wait_until([&] { return !reg.is_enabled("workspace.save"); }, 3000), "changed back: clean again");
        frame_.close_workspace_tab(*ws.find("Other"));
        check(ws.size() == 2 && !ws.find("Other") && ws.current().name == "Work", "closing a workspace without changes");

        // --- renaming: a saved workspace's file is renamed, an unsaved one gets saved
        const auto work = *ws.find("Work");
        check(frame_.rename_workspace_to(work, "Office") && ws.at(work).name == "Office" &&
                  frame_.saved_workspaces().exists("Office") && !frame_.saved_workspaces().exists("Work") &&
                  frame_.saved_workspaces().active() == "Office",
              "renaming a saved workspace renames its file and keeps it in use");
        check(!frame_.rename_workspace_to(work, "Other"), "a name that is taken is refused");
        const auto unsaved = work == 0 ? 1 : 0;
        check(!ws.at(unsaved).name && frame_.rename_workspace_to(unsaved, "Scratch") && ws.at(unsaved).name == "Scratch" &&
                  frame_.saved_workspaces().exists("Scratch"),
              "naming the unsaved workspace saves it");

        // --- a vanished folder falls back to the nearest existing parent
        frame_.pane(0).navigate(root / "a" / "gone" / "deeper");
        settle();
        check(frame_.pane(0).path() == root / "a", "missing path navigates to the nearest existing parent");

        // --- tabs: duplicate, move to another pane, closing a pane's last tab closes the pane
        reg.run("layout.grid4");
        settle();
        for (std::size_t i = 0; i < 4; ++i) {
            ui::TabState t;
            t.path = root / names[i];
            ui::PaneState ps;
            ps.tabs = {t};
            frame_.pane(i).restore(ps);
        }
        settle();
        frame_.pane(1).duplicate_tab(0);
        check(frame_.pane(1).tab_count() == 2, "duplicate tab");
        const auto moved = frame_.pane(1).tab_state_at(1);
        frame_.pane(0).open_tab_state(*moved, true, 0);
        frame_.pane(1).close_tab(1, true);
        settle();
        check(frame_.pane(0).tab_count() == 2 && frame_.pane(0).active_tab() == 0 && frame_.pane(0).path() == root / "b" &&
                  frame_.pane(1).tab_count() == 1, "a tab moves to another pane at the drop position");
        frame_.pane(0).select_tab(1);  // back to "a"
        frame_.activate_pane(3);
        frame_.pane(3).close_tab(0);  // its only tab
        wait_until([&] { return frame_.layout() != LayoutKind::Grid4; });
        check(frame_.layout() == LayoutKind::ThreeRightBig && frame_.pane(0).path() == root / "b" &&
                  frame_.pane(1).path() == root / "a" && frame_.pane(2).path() == root / "c",
              "closing the last tab of the bottom-right pane leaves three panes, top-right taking the column");
        reg.run("layout.single");
        settle();
        frame_.pane(0).close_tab(0);
        frame_.pane(0).close_tab(0);
        settle();
        check(frame_.layout() == LayoutKind::Single && frame_.pane(0).tab_count() == 1, "a single pane keeps its last tab");
        reg.run("layout.grid4");
        settle();
    }

    MainFrame& frame_;
    AppContext& app_;
};
}  // namespace

int run_self_test(MainFrame& frame, AppContext& app) { return SelfTest(frame, app).run(); }

}  // namespace qc::app
