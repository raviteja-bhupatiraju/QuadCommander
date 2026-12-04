#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <fstream>

#include "qc/workspace_store.hpp"
#include "qc/session.hpp"
#include "qc/workspaces.hpp"

namespace fs = std::filesystem;

namespace {
struct TempDir {
    fs::path path = fs::temp_directory_path() / ("qc_cfg_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ~TempDir() { std::error_code ec; fs::remove_all(path, ec); }
};
}  // namespace

TEST_CASE("workspace names are made file-safe") {
    CHECK(qc::WorkspaceStore::sanitize("Work: A/B") == "Work_ A_B");
    CHECK(qc::WorkspaceStore::sanitize("  ") == "Workspace");
    CHECK(qc::WorkspaceStore::sanitize("trailing. ") == "trailing");
    CHECK(qc::WorkspaceStore::sanitize(std::string(200, 'x')).size() == 64);
}

TEST_CASE("save, list, load, rename, remove") {
    TempDir t;
    qc::WorkspaceStore store(t.path / "workspaces");
    CHECK(store.list().empty());
    auto s = qc::make_session(qc::LayoutKind::TwoVertical);
    s.panes[0].tabs[0].path = "/work/project";
    REQUIRE_FALSE(store.save("Zeta", s));
    REQUIRE_FALSE(store.save("alpha", qc::make_session(qc::LayoutKind::Grid4)));
    CHECK(store.list() == std::vector<std::string>{"alpha", "Zeta"});
    const auto loaded = store.load("Zeta");
    REQUIRE(loaded.has_value());
    CHECK(loaded->layout == qc::LayoutKind::TwoVertical);
    CHECK(loaded->panes[0].tabs[0].path == "/work/project");

    CHECK(store.rename("alpha", "Zeta") == std::errc::file_exists);
    CHECK_FALSE(store.rename("alpha", "Beta"));
    CHECK(store.exists("Beta"));
    CHECK_FALSE(store.exists("alpha"));
    CHECK_FALSE(store.remove("Beta"));
    CHECK(store.list() == std::vector<std::string>{"Zeta"});
}

TEST_CASE("active and startup markers follow rename and delete") {
    TempDir t;
    qc::WorkspaceStore store(t.path);
    REQUIRE_FALSE(store.save("One", qc::make_session(qc::LayoutKind::Single)));
    CHECK_FALSE(store.active().has_value());
    store.set_active("One");
    store.set_startup("One");
    CHECK(store.active() == "One");
    CHECK(store.startup() == "One");
    REQUIRE_FALSE(store.rename("One", "Two"));
    CHECK(store.active() == "Two");
    CHECK(store.startup() == "Two");
    store.remove("Two");
    CHECK_FALSE(store.active().has_value());
    CHECK_FALSE(store.startup().has_value());
    store.set_startup("Missing");  // pointing at nothing reads back as unset
    CHECK_FALSE(store.startup().has_value());
}

TEST_CASE("panel sizes and splitter fractions survive the text form") {
    auto s = qc::make_session(qc::LayoutKind::Grid4);
    s.splitters = {0.31, 0.42, 0.73};
    s.panels = {false, 333, true, 411};
    const auto back = qc::load_layout(qc::save_layout(s));
    REQUIRE_FALSE(back.usedDefaults);
    CHECK(back.session.splitters == s.splitters);
    CHECK(back.session.panels == s.panels);
    // Out-of-range values are clamped rather than trusted.
    s.panels.treeWidth = 5;
    s.panels.terminalHeight = 99999;
    qc::normalize(s);
    CHECK(s.panels.treeWidth == 80);
    CHECK(s.panels.terminalHeight == 2000);
}

TEST_CASE("corrupt files report errors and import/export round trip") {
    TempDir t;
    qc::WorkspaceStore store(t.path);
    fs::create_directories(t.path);
    std::ofstream(t.path / "Bad.qcl") << "this is not a layout";
    CHECK_FALSE(store.load("Bad").has_value());
    CHECK_FALSE(store.load("Nope").has_value());

    auto s = qc::make_session(qc::LayoutKind::ThreeTopBig);
    REQUIRE_FALSE(store.save("Good", s));
    const auto out = t.path / "export.qcl";
    REQUIRE_FALSE(store.export_to("Good", out));
    const auto name = store.import_from(out, "Imported: copy");
    REQUIRE(name.has_value());
    CHECK(*name == "Imported_ copy");
    CHECK(store.load(*name)->layout == qc::LayoutKind::ThreeTopBig);
    CHECK_FALSE(store.import_from(t.path / "Bad.qcl", "x").has_value());
}

TEST_CASE("importing never overwrites an existing workspace") {
    TempDir t;
    qc::WorkspaceStore store(t.path);
    REQUIRE_FALSE(store.save("Work", qc::make_session(qc::LayoutKind::Single)));
    const auto out = t.path / "export.qcl";
    REQUIRE_FALSE(store.export_to("Work", out));
    REQUIRE_FALSE(store.save("Work", qc::make_session(qc::LayoutKind::Grid4)));
    const auto name = store.import_from(out, "Work");
    REQUIRE(name.has_value());
    CHECK(*name == "Work (2)");
    CHECK(store.load("Work")->layout == qc::LayoutKind::Grid4);
    CHECK(store.load("Work (2)")->layout == qc::LayoutKind::Single);
}

TEST_CASE("closing a pane picks the smaller layout that keeps the others in place") {
    using K = qc::LayoutKind;
    CHECK_FALSE(qc::layout_without(K::Single, 0));
    CHECK_FALSE(qc::layout_without(K::TwoVertical, 2));
    const auto two = qc::layout_without(K::TwoVertical, 0);
    REQUIRE(two);
    CHECK(two->kind == K::Single);
    CHECK(two->order == std::vector<int>{1});
    // Grid: closing the top-left pane lets the bottom-left one take the whole left column.
    const auto grid = qc::layout_without(K::Grid4, 0);
    REQUIRE(grid);
    CHECK(grid->kind == K::ThreeLeftBig);
    CHECK(grid->order == std::vector<int>{2, 1, 3});
    // Big-left: closing the big pane leaves the right column, stacked.
    CHECK(qc::layout_without(K::ThreeLeftBig, 0)->kind == K::TwoHorizontal);
    CHECK(qc::layout_without(K::ThreeLeftBig, 2)->order == std::vector<int>{0, 1});
    // Every result is a valid layout listing each remaining pane exactly once.
    for (auto k : {K::TwoVertical, K::TwoHorizontal, K::ThreeLeftBig, K::ThreeRightBig, K::ThreeTopBig,
                   K::ThreeBottomBig, K::Grid4}) {
        for (int c = 0; c < qc::pane_count(k); ++c) {
            const auto r = qc::layout_without(k, c);
            REQUIRE(r);
            CHECK(qc::pane_count(r->kind) == qc::pane_count(k) - 1);
            auto sorted = r->order;
            std::ranges::sort(sorted);
            std::vector<int> expect;
            for (int i = 0; i < qc::pane_count(k); ++i) {
                if (i != c) { expect.push_back(i); }
            }
            CHECK(sorted == expect);
        }
    }
}

TEST_CASE("same_setup ignores geometry, focus and pixel rounding, not real edits") {
    auto a = qc::make_session(qc::LayoutKind::Grid4);
    a.panes[1].tabs = {qc::TabState{}, qc::TabState{}};
    a.panes[1].tabs[0].path = "/x";
    a.panes[1].tabs[1].path = "/y";
    auto b = a;
    b.window = {5, 6, 700, 500, true};
    b.panels.treeWidth = 333;
    b.panels.terminalHeight = 99;
    b.activePane = 3;
    b.panes[1].activeTab = 1;
    b.splitters[0] += 0.004;
    CHECK(qc::same_setup(a, b));

    auto c = a;
    c.splitters[0] += 0.05;
    CHECK_FALSE(qc::same_setup(a, c));  // a divider really moved
    c = a;
    c.panes[1].tabs[1].path = "/z";
    CHECK_FALSE(qc::same_setup(a, c));
    c = a;
    c.panes[1].tabs[0].filterText = "*.txt";
    CHECK_FALSE(qc::same_setup(a, c));
    c = a;
    c.panels.showTree = !a.panels.showTree;
    CHECK_FALSE(qc::same_setup(a, c));
    c = a;
    c.layout = qc::LayoutKind::Single;
    CHECK_FALSE(qc::same_setup(a, c));
}

TEST_CASE("workspaces: open, switch, close and keep across restarts") {
    qc::Workspaces ws;
    REQUIRE(ws.size() == 1);
    CHECK_FALSE(ws.current().name);
    ws.current().name = "Work";
    ws.current().setup = qc::make_session(qc::LayoutKind::TwoVertical);

    qc::Workspace photos;
    photos.name = "Photos";
    photos.setup = qc::make_session(qc::LayoutKind::Single);
    photos.setup.panes[0].tabs[0].path = "/pics";
    photos.dirty = true;
    const auto at = ws.add(photos);
    CHECK(at == 1);  // right after the active one
    CHECK(ws.active() == 0);
    CHECK(ws.find("Photos") == 1);
    CHECK_FALSE(ws.find("Music"));

    qc::Workspace music;
    music.name = "Music";
    ws.set_active(1);
    CHECK(ws.add(music) == 2);

    // Text round trip keeps order, names, dirty flags, setups and the active one.
    const auto back = qc::Workspaces::load(ws.save());
    REQUIRE(back.size() == 3);
    CHECK(back.active() == 1);
    CHECK(back.at(1).name == "Photos");
    CHECK(back.at(1).dirty);
    CHECK(back.at(1).setup.layout == qc::LayoutKind::Single);
    CHECK(back.at(1).setup.panes[0].tabs[0].path == "/pics");
    CHECK(back.at(0).setup.layout == qc::LayoutKind::TwoVertical);

    // Closing the active tab activates the one that takes its place; the last one cannot close.
    CHECK(ws.remove(1));
    CHECK(ws.at(ws.active()).name == "Music");
    CHECK(ws.remove(1));
    CHECK(ws.active() == 0);
    CHECK_FALSE(ws.remove(0));

    // A deleted saved workspace leaves an unsaved one; a renamed one is followed.
    ws.add(photos);
    ws.rename("Photos", "Pictures");
    CHECK(ws.find("Pictures"));
    ws.forget_missing({"Pictures"});
    CHECK_FALSE(ws.at(0).name);
    CHECK(ws.at(1).name == "Pictures");

    // Garbage gives one unsaved setup.
    const auto junk = qc::Workspaces::load("nonsense\n@@workspace\nname=X\n");
    CHECK(junk.size() == 1);
}

TEST_CASE("workspaces: moving a tab keeps the active one active") {
    qc::Workspaces ws;
    for (const char* n : {"A", "B", "C"}) {
        qc::Workspace w;
        w.name = n;
        ws.set_active(ws.add(w));
    }
    ws.set_active(*ws.find("B"));
    ws.move(*ws.find("B"), 0);
    CHECK(ws.at(0).name == "B");
    CHECK(ws.active() == 0);
    ws.move(*ws.find("C"), 0);
    CHECK(ws.at(ws.active()).name == "B");
}

TEST_CASE("workspaces: ids are unique and stable while tabs move") {
    qc::Workspaces ws;
    qc::Workspace a, b;
    a.name = "A";
    b.name = "B";
    const auto first = ws.at(0).id;
    const auto ia = ws.at(ws.add(a)).id;
    const auto ib = ws.at(ws.add(b)).id;
    CHECK(first != ia);
    CHECK(ia != ib);
    ws.move(*ws.find_id(ib), 0);
    CHECK(ws.at(0).id == ib);
    CHECK(ws.find_id(ia));
    CHECK(ws.remove(*ws.find_id(ia)));
    CHECK_FALSE(ws.find_id(ia));
    const auto back = qc::Workspaces::load(ws.save());
    CHECK(back.at(0).id != back.at(1).id);
}

TEST_CASE("workspaces: files written before the rename (config=) still load") {
    qc::Workspaces ws;
    ws.current().name = "Work";
    auto text = ws.save();
    const auto at = text.find("name=Work");
    REQUIRE(at != std::string::npos);
    text.replace(at, 4, "config");
    const auto back = qc::Workspaces::load(text);
    CHECK(back.current().name == "Work");
}
