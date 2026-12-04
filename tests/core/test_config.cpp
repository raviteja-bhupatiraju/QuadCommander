// Color rules, settings, session, favorites, command line and text codec.
#include <doctest/doctest.h>

#include <algorithm>

#include "qc/color_rules.hpp"
#include "qc/command_line.hpp"
#include "qc/favorites.hpp"
#include "qc/session.hpp"
#include "qc/settings.hpp"
#include "qc/text_codec.hpp"
#include "test_support.hpp"

namespace fs = std::filesystem;
using namespace qc;

namespace {
constexpr std::int64_t kDayUs = 86'400'000'000;
constexpr std::int64_t kNow = 1'700'000'000'000'000;
}  // namespace

// ---- text codec --------------------------------------------------------------------------------

TEST_CASE("escape_field round trips awkward strings") {
    for (const std::string& s : {std::string("plain"), std::string("a;b=c,d"), std::string("  padded  "),
                                std::string("line1\nline2\r"), std::string("back\\slash"), std::string("")}) {
        CHECK(unescape_field(escape_field(s, ";=,")) == s);
    }
    CHECK(split_escaped("a\\;b;c", ';').size() == 2);
}

TEST_CASE("ini parsing is lenient and never throws") {
    std::vector<std::string> errors;
    const auto doc = parse_ini("# c\n[a]\nx = 1\n bad line\n[b\ny=2\n[c]\n=5\nz = v ; not a comment\n", &errors);
    CHECK(*doc.get("a", "x") == "1");
    CHECK(*doc.get("c", "z") == "v ; not a comment");
    CHECK(errors.size() == 3);
    CHECK_FALSE(doc.get("b", "y"));
    IniDoc out;
    out.set("s", "k", " lead\nnewline\\ ");
    CHECK(*parse_ini(write_ini(out)).get("s", "k") == " lead\nnewline\\ ");
    CHECK(double_text(0.1) == "0.1");
    CHECK(*parse_double(double_text(1.0 / 3.0)) == 1.0 / 3.0);
}

// ---- color rules -------------------------------------------------------------------------------

TEST_CASE("color rules: first match wins across the supported conditions") {
    std::vector<ColorRule> rules(6);
    rules[0].name = "images";
    rules[0].extensions = {"png", "jpg"};
    rules[0].fg = Color{1, 2, 3, 255};
    rules[1].name = "folders";
    rules[1].type = RuleType::Folder;
    rules[1].fg = Color{4, 5, 6, 255};
    rules[2].name = "hidden readonly";
    rules[2].type = RuleType::Hidden;
    rules[2].requireFlags = kReadOnly;
    rules[2].bg = Color{7, 8, 9, 255};
    rules[3].name = "recent big";
    rules[3].modifiedWithinDays = 7;
    rules[3].minSize = 1000;
    rules[3].fg = Color{10, 11, 12, 255};
    rules[4].name = "old";
    rules[4].olderThanDays = 365;
    rules[4].maxSize = 10;
    rules[4].fg = Color{13, 14, 15, 255};
    rules[5].name = "exe not link";
    rules[5].type = RuleType::Executable;
    rules[5].forbidFlags = kSymlink;
    rules[5].fg = Color{16, 17, 18, 255};

    const auto match = [&](ColorSubject s) { const auto* r = first_match(rules, s, kNow); return r ? r->name : std::string("none"); };
    CHECK(match({"png", 0, 5, kNow}) == "images");
    CHECK(match({"", kDir, 0, kNow}) == "folders");
    CHECK(match({"txt", kHidden | kReadOnly, 5, kNow}) == "hidden readonly");
    CHECK(match({"txt", kHidden, 5, kNow}) == "none");
    CHECK(match({"log", 0, 5000, kNow - 3 * kDayUs}) == "recent big");
    CHECK(match({"log", 0, 5000, kNow - 30 * kDayUs}) == "none");
    CHECK(match({"log", 0, 5, kNow - 400 * kDayUs}) == "old");
    CHECK(match({"log", 0, 500, kNow - 400 * kDayUs}) == "none");
    CHECK(match({"log", 0, 5, 0}) == "none");  // unknown mtime never satisfies an age rule
    CHECK(match({"sh", kExecutable, 5, kNow}) == "exe not link");
    CHECK(match({"sh", kExecutable | kSymlink, 5, kNow}) == "none");
    CHECK(first_match({}, {"x", 0, 0, 0}, kNow) == nullptr);
}

TEST_CASE("color rules round trip through their text form") {
    ColorRule r;
    r.name = "weird; name=1, \"quoted\"\n";
    r.extensions = {"c", "h;pp"};
    r.type = RuleType::File;
    r.requireFlags = kHidden | kReadOnly;
    r.forbidFlags = kSystem;
    r.modifiedWithinDays = 3;
    r.olderThanDays = 1;
    r.minSize = 0;
    r.maxSize = 1 << 20;
    r.fg = Color{255, 0, 128, 200};
    r.bg = Color{0, 0, 0, 0};
    ColorRule plain;
    plain.name = "plain";
    const auto text = serialize_rules({r, plain});
    const auto parsed = deserialize_rules(text);
    CHECK(parsed.errors.empty());
    REQUIRE(parsed.rules.size() == 2);
    CHECK(parsed.rules[0] == r);
    CHECK(parsed.rules[1] == plain);
}

TEST_CASE("color rule parsing reports bad lines and keeps the good ones") {
    const auto p = deserialize_rules("name=ok;fg=#112233\nname=bad;fg=notacolor\ngarbage\nname=future;newkey=1\n# comment\n");
    CHECK(p.rules.size() == 2);
    CHECK(p.errors.size() == 2);
    CHECK(p.rules[0].fg == Color{0x11, 0x22, 0x33, 255});
    CHECK(color_from_hex("#fa0") == Color{0xff, 0xaa, 0, 255});
    CHECK_FALSE(color_from_hex("fa0"));
    CHECK(color_to_hex({1, 2, 3, 4}) == "#01020304");
}

TEST_CASE("contrast: WCAG ratios and dark-mode adjustment") {
    const Color white{255, 255, 255, 255}, black{0, 0, 0, 255};
    CHECK(contrast_ratio(white, black) == doctest::Approx(21.0));
    CHECK(contrast_ratio(white, white) == doctest::Approx(1.0));

    const Color darkBg{30, 30, 30, 255};
    const Color navy{0, 0, 128, 255};  // unreadable on a dark background
    REQUIRE(contrast_ratio(navy, darkBg) < 4.5);
    const auto fixed = ensure_contrast(navy, darkBg);
    CHECK(contrast_ratio(fixed, darkBg) >= 4.5);
    CHECK(relative_luminance(fixed) > relative_luminance(navy));  // lightened

    const Color lightBg{250, 250, 250, 255};
    const Color paleYellow{255, 255, 150, 128};
    const auto darkened = ensure_contrast(paleYellow, lightBg);
    CHECK(contrast_ratio(darkened, lightBg) >= 4.5);
    CHECK(relative_luminance(darkened) < relative_luminance(paleYellow));
    CHECK(darkened.a == 128);

    const Color good{255, 255, 255, 255};
    CHECK(ensure_contrast(good, darkBg) == good);  // already fine: untouched
    const Color mid{128, 128, 128, 255};
    CHECK(contrast_ratio(ensure_contrast(mid, mid, 4.5), mid) >= 4.5);
}

// ---- settings ----------------------------------------------------------------------------------

namespace {
Settings customized() {
    Settings s;
    s.general.language = "de";
    s.general.showHidden = true;
    s.general.singleClickOpen = true;
    s.defaultLayout = LayoutKind::ThreeLeftBig;
    s.columns = {{"name", 300, true}, {"size", 70, false}};
    s.startup = StartupBehavior::DefaultLayout;
    s.confirm.deleteToTrash = true;
    s.confirm.overwrite = false;
    s.theme = Theme::Dark;
    s.fontSize = 13;
    s.logVerbosity = LogLevel::Debug;
    s.folderViews.set_capacity(3);
    ViewPrefs p;
    p.mode = ViewMode::Icons;
    p.sort.key = SortKey::Modified;
    p.sort.ascending = false;
    s.folderViews.put("/home/a", p);
    p.mode = ViewMode::List;
    s.folderViews.put("/home/b = c", p);
    ColorRule r;
    r.name = "docs";
    r.extensions = {"md", "txt"};
    r.fg = Color{9, 9, 9, 255};
    s.colorRules = {r};
    s.shortcuts = {{"file.copy", "F5"}, {"view.refresh", "Ctrl+R"}};
    return s;
}
}  // namespace

TEST_CASE("settings round trip") {
    const auto original = customized();
    const auto text = serialize_settings(original);
    CHECK(text.find("schema_version = 2") != std::string::npos);
    const auto parsed = parse_settings(text);
    CHECK(parsed.errors.empty());
    CHECK_FALSE(parsed.usedDefaults);
    CHECK(parsed.settings == original);
    CHECK(serialize_settings(parsed.settings) == text);  // stable
}

TEST_CASE("settings: defaults for empty text, per-key fallback for bad values") {
    const auto empty = parse_settings("  \n");
    CHECK(empty.usedDefaults);
    CHECK(empty.errors.empty());
    CHECK(empty.settings == Settings{});

    const auto p = parse_settings("[meta]\nschema_version = 2\n[appearance]\ntheme = purple\nfont_size = 99\n[general]\nlanguage = fr\n");
    CHECK_FALSE(p.usedDefaults);
    CHECK(p.errors.size() == 2);
    CHECK(p.settings.theme == Theme::System);
    CHECK(p.settings.fontSize == 10);
    CHECK(p.settings.general.language == "fr");
}

TEST_CASE("settings: unknown keys and sections are preserved across a save") {
    const std::string text = "[meta]\nschema_version = 2\n[general]\nlanguage = it\nfuture_flag = yes\n[experimental]\nwidget = 7\n";
    const auto p = parse_settings(text);
    CHECK(p.errors.empty());
    CHECK(p.settings.unknown.size() == 2);
    const auto again = parse_settings(serialize_settings(p.settings));
    CHECK(again.settings.unknown == p.settings.unknown);
    CHECK(*parse_ini(serialize_settings(p.settings)).get("experimental", "widget") == "7");
    CHECK(*parse_ini(serialize_settings(p.settings)).get("general", "future_flag") == "yes");
}

TEST_CASE("settings migration v1 to v2 renames fields") {
    const std::string v1 = "[meta]\nschema_version = 1\n[ui]\nfont_pt = 14\ndark = true\n[general]\nlanguage = es\n";
    const auto p = parse_settings(v1);
    CHECK(p.migratedFrom == 1);
    CHECK(p.settings.fontSize == 14);
    CHECK(p.settings.theme == Theme::Dark);
    CHECK(p.settings.general.language == "es");
    CHECK(p.settings.unknown.empty());  // the old keys were consumed by the migration
    CHECK(p.settings.schemaVersion == 2);
    CHECK(parse_settings(serialize_settings(p.settings)).migratedFrom == 0);

    const auto light = parse_settings("[meta]\nschema_version = 1\n[ui]\ndark = no\n");
    CHECK(light.settings.theme == Theme::Light);

    const auto doc = migrate_settings(parse_ini(v1), 1);
    CHECK(*doc.get("appearance", "font_size") == "14");
    CHECK_FALSE(doc.get("ui", "font_pt"));
    CHECK(*doc.get("meta", "schema_version") == "2");
}

TEST_CASE("settings: newer versions load best-effort with a note") {
    const auto p = parse_settings("[meta]\nschema_version = 9\n[appearance]\nfont_size = 12\n[extra]\nk = v\n");
    CHECK(p.settings.fontSize == 12);
    CHECK_FALSE(p.errors.empty());
    CHECK(p.settings.unknown.size() == 1);
}

TEST_CASE("settings: corrupt input falls back to defaults and reports it") {
    for (const std::string& bad : {std::string("\x01\x02garbage\x00\xff", 10), std::string("this is not ini at all"),
                                  std::string("[general]\nlanguage = de\n"),  // no schema_version
                                  std::string("[meta]\nschema_version = banana\n"), std::string("[meta\n=\n")}) {
        const auto p = parse_settings(bad);
        CHECK(p.usedDefaults);
        CHECK_FALSE(p.errors.empty());
        CHECK(p.settings == Settings{});
    }
}

TEST_CASE("settings files: atomic save and load") {
    qc_test::TempDir tmp;
    const auto path = tmp.path / "conf" / "settings.ini";
    CHECK(load_settings_file(path).usedDefaults);  // missing: defaults without complaint
    CHECK(load_settings_file(path).errors.empty());
    const auto s = customized();
    REQUIRE_FALSE(save_settings_file(path, s));
    CHECK(load_settings_file(path).settings == s);
    auto changed = s;
    changed.fontSize = 20;
    REQUIRE_FALSE(save_settings_file(path, changed));
    CHECK(load_settings_file(path).settings.fontSize == 20);
    CHECK(std::distance(fs::directory_iterator(path.parent_path()), fs::directory_iterator{}) == 1);  // no temp left

    qc_test::write_file(path, "garbage");
    const auto bad = load_settings_file(path);
    CHECK(bad.usedDefaults);
    CHECK_FALSE(bad.errors.empty());
}

TEST_CASE("write_file_atomic replaces content and cleans up on failure") {
    qc_test::TempDir tmp;
    CHECK_FALSE(write_file_atomic(tmp.path / "f", "one"));
    CHECK_FALSE(write_file_atomic(tmp.path / "f", "two"));
    CHECK(qc_test::read_file(tmp.path / "f") == "two");
    CHECK(write_file_atomic(tmp.path / "no_such_dir" / "f", "x"));
    CHECK(std::distance(fs::directory_iterator(tmp.path), fs::directory_iterator{}) == 1);
}

TEST_CASE("folder view memory is a size-capped LRU") {
    FolderViewMemory m(2);
    ViewPrefs p;
    m.put("/a", p);
    m.put("/b", p);
    CHECK(m.get("/a"));  // /a becomes most recent
    m.put("/c", p);      // evicts /b
    CHECK_FALSE(m.get("/b"));
    CHECK(m.get("/a"));
    CHECK(m.size() == 2);
    auto copy = m;  // copies must not alias the original's index
    copy.put("/d", p);
    CHECK(m.size() == 2);
    CHECK(m.get("/c"));
    CHECK(copy.size() == 2);
    CHECK(m.entries().size() == 2);
    m.set_capacity(1);
    CHECK(m.size() == 1);
}

TEST_CASE("view prefs encode/decode, tolerating junk") {
    ViewPrefs p;
    p.mode = ViewMode::Tiles;
    p.sort = {SortKey::Size, false, false, true};
    p.showHidden = true;
    p.columns = {{"na;me", 12, true}, {"size", 99, false}};
    bool ok = false;
    CHECK(decode_view_prefs(encode_view_prefs(p), &ok) == p);
    CHECK(ok);
    const auto bad = decode_view_prefs("mode=nonsense;cols=x:y:z;asc=maybe", &ok);
    CHECK_FALSE(ok);
    CHECK(bad.mode == ViewMode::Details);
}

// ---- session -----------------------------------------------------------------------------------

TEST_CASE("session text round trip for every layout") {
    for (int k = 0; k <= static_cast<int>(LayoutKind::Grid4); ++k) {
        const auto kind = static_cast<LayoutKind>(k);
        Session s = make_session(kind);
        s.activePane = s.panes.size() - 1;
        for (std::size_t i = 0; i < s.splitters.size(); ++i) {
            s.splitters[i] = 0.2 + 0.1 * static_cast<double>(i);
        }
        s.window = {-5, 10, 1600, 900, true};
        auto& tab = s.panes[0].tabs[0];
        tab.path = "/home/user/\xE6\x97\xA5\xE6\x9C\xAC";
        tab.locked = true;
        tab.view.mode = ViewMode::Thumbnails;
        tab.view.sort.key = SortKey::Created;
        tab.filterMode = FilterMode::Regex;
        tab.filterText = "^a.*;=b\nc";
        TabState second;
        second.path = "/tmp";
        second.filterMode = FilterMode::Wildcard;
        second.filterText = "*.cpp";
        s.panes[0].tabs.push_back(second);
        s.panes[0].activeTab = 1;
        const auto parsed = load_layout(save_layout(s));
        CHECK(parsed.errors.empty());
        CHECK_FALSE(parsed.usedDefaults);
        CHECK(parsed.session == s);
        CHECK(parsed.session.panes.size() == static_cast<std::size_t>(pane_count(kind)));
    }
}

TEST_CASE("session loading repairs bad data instead of failing") {
    CHECK(load_layout("").usedDefaults);
    CHECK(load_layout("[layout]\nkind = hexagon\n").usedDefaults);
    const auto p = load_layout(
        "[layout]\nkind = two_vertical\nactive_pane = 9\nsplitters = 5.0\n[pane.0]\ntabs = 0\n[pane.1]\ntabs = 2\nactive_tab = 7\n"
        "[pane.1.tab.1]\nview = mode=bogus\nlocked = maybe\n[window]\nwidth = -4\n");
    CHECK_FALSE(p.usedDefaults);
    CHECK_FALSE(p.errors.empty());
    CHECK(p.session.panes.size() == 2);
    CHECK(p.session.activePane == 1);
    CHECK(p.session.splitters.size() == 1);
    CHECK(p.session.splitters[0] <= 0.95);
    CHECK(p.session.panes[0].tabs.size() >= 1);
    CHECK(p.session.panes[1].tabs.size() == 2);
    CHECK(p.session.panes[1].activeTab == 1);
    CHECK(p.session.window.width >= 200);
}

TEST_CASE("session layout facts and named layout files") {
    CHECK(pane_count(LayoutKind::Single) == 1);
    CHECK(pane_count(LayoutKind::ThreeBottomBig) == 3);
    CHECK(splitter_count(LayoutKind::Grid4) == 3);
    CHECK(default_splitters(LayoutKind::ThreeLeftBig)[0] > 0.5);
    CHECK(*parse_layout_kind(" Grid4 ") == LayoutKind::Grid4);
    qc_test::TempDir tmp;
    const auto path = tmp.path / "work.layout";
    auto s = make_session(LayoutKind::TwoHorizontal);
    s.panes[1].tabs[0].path = "/srv";
    REQUIRE_FALSE(write_file_atomic(path, save_layout(s)));
    CHECK(load_layout(*read_text_file(path)).session == s);
}

TEST_CASE("closed tabs stack is bounded and LIFO") {
    const auto closed = [](std::size_t pane, const char* path) {
        ClosedTabs::Closed c;
        c.pane = pane;
        c.tab.path = path;
        return c;
    };
    ClosedTabs c(2);
    c.push(closed(0, "/a"));
    c.push(closed(1, "/b"));
    c.push(closed(0, "/c"));
    CHECK(c.size() == 2);
    CHECK(c.pop()->tab.path == "/c");
    CHECK(c.pop()->tab.path == "/b");
    CHECK_FALSE(c.pop());
}

// ---- favorites ---------------------------------------------------------------------------------

namespace {
std::vector<std::string> child_names(const Favorites& f, const NodePath& p) {
    std::vector<std::string> out;
    for (const auto& c : f.find(p)->children) {
        out.push_back(c.name);
    }
    return out;
}
}  // namespace

TEST_CASE("favorites tree editing") {
    Favorites f;
    const auto work = *f.add_folder({}, "Work");
    const auto home = *f.add_item({}, "Home", "/home/me");
    CHECK(work == NodePath{0});
    CHECK(home == NodePath{1});
    f.add_item(work, "Project", "/src/p");
    f.add_item(work, "Docs", "/docs");
    f.add_item({}, "Tmp", "/tmp");
    CHECK_FALSE(f.add_item(home, "x", "/x"));  // items are not folders
    CHECK(child_names(f, {}) == std::vector<std::string>{"Work", "Home", "Tmp"});

    CHECK(f.reorder({2}, 0) == NodePath{0});
    CHECK(child_names(f, {}) == std::vector<std::string>{"Tmp", "Work", "Home"});

    // Move "Home" into Work at index 1 (Work is now at {1}).
    const auto moved = f.move({2}, {1}, 1);
    REQUIRE(moved);
    CHECK(*moved == NodePath{1, 1});
    CHECK(child_names(f, {1}) == std::vector<std::string>{"Project", "Home", "Docs"});
    CHECK(child_names(f, {}) == std::vector<std::string>{"Tmp", "Work"});

    CHECK_FALSE(f.move({1}, {1}, 0));        // folder into itself
    CHECK_FALSE(f.move({1}, {1, 0}, 0));     // ... or an item path that is not a folder
    const auto sub = *f.add_folder({1}, "Sub");
    CHECK_FALSE(f.move({1}, sub, 0));        // folder into its own descendant

    CHECK(f.rename({0}, "Temp"));
    CHECK_FALSE(f.rename({}, "root"));
    CHECK(f.remove({1, 0}));
    CHECK_FALSE(f.remove({7}));
    CHECK_FALSE(f.remove({}));
    CHECK(child_names(f, {1}) == std::vector<std::string>{"Home", "Docs", "Sub"});
}

TEST_CASE("favorites move within the same folder adjusts indices") {
    Favorites f;
    for (const auto* n : {"a", "b", "c", "d"}) {
        f.add_item({}, n, n);
    }
    REQUIRE(f.move({0}, {}, 3));  // a to before d (index counted before the removal)
    CHECK(child_names(f, {}) == std::vector<std::string>{"b", "c", "a", "d"});
    REQUIRE(f.move({3}, {}, 0));
    CHECK(child_names(f, {}) == std::vector<std::string>{"d", "b", "c", "a"});
}

TEST_CASE("recent locations are MRU, deduplicated and bounded") {
    Favorites f(3);
    for (const auto* p : {"/a", "/b", "/c", "/a", "/d"}) {
        f.visit(p);
    }
    CHECK(f.recent() == std::vector<std::string>{"/d", "/a", "/c"});
    f.visit("");
    CHECK(f.recent().size() == 3);
    f.set_recent_limit(1);
    CHECK(f.recent() == std::vector<std::string>{"/d"});
}

TEST_CASE("favorites text round trip and tolerant parsing") {
    Favorites f(5);
    const auto folder = *f.add_folder({}, "Dev\ttools");
    f.add_item(folder, "Spacey name ", "/path with spaces/\xC3\xA9");
    const auto inner = *f.add_folder(folder, "Inner");
    f.add_item(inner, "Deep", "/deep");
    f.add_item({}, "Top", "/top");
    f.visit("/r1");
    f.visit("/r2");
    const auto text = serialize_favorites(f);
    const auto parsed = deserialize_favorites(text);
    CHECK(parsed.errors.empty());
    CHECK(parsed.favorites == f);
    CHECK(parsed.favorites.recent_limit() == 5);

    const auto bad = deserialize_favorites("item\tonly name\nend\nfolder\tUnclosed\nitem\tx\t/x\nwhat\n");
    CHECK(bad.errors.size() == 3);
    CHECK(bad.favorites.find({0})->children.size() == 1);
}

// ---- command line ------------------------------------------------------------------------------

TEST_CASE("command line ignores the macOS process serial number") {
    const auto cl = parse_command_line({"-psn_0_12345", "/a"});
    CHECK(cl.errors.empty());
    CHECK(cl.paths == std::vector<std::string>{"/a"});
}

TEST_CASE("session: a window parked off screen is brought back, too many tabs are clamped") {
    auto s = make_session(LayoutKind::Single);
    s.window.x = s.window.y = -32000;
    normalize(s);
    CHECK(s.window.x > -30000);
    CHECK(s.window.y > -30000);
    const auto parsed = load_layout("[layout]\nkind=single\n[pane.0]\ntabs=300\n");
    CHECK(parsed.session.panes[0].tabs.size() == 200);
}

TEST_CASE("command line parsing") {
    const auto cl = parse_command_line({"/a", "--layout", "my.layout", "--portable", "-v", "/b", "--new-instance", "--safe-mode", "--self-test"});
    CHECK(cl.paths == std::vector<std::string>{"/a", "/b"});
    CHECK(cl.layoutFile == "my.layout");
    CHECK(cl.portable);
    CHECK(cl.version);
    CHECK(cl.newInstance);
    CHECK(cl.safeMode);
    CHECK(cl.selfTest);
    CHECK_FALSE(cl.help);
    CHECK(cl.errors.empty());

    CHECK(parse_command_line({"--layout=x.l"}).layoutFile == "x.l");
    CHECK(parse_command_line({"--help"}).help);
    CHECK(parse_command_line({"-h"}).help);
    CHECK(parse_command_line({"/?"}).help);
    CHECK(parse_command_line({}).paths.empty());

    const auto bad = parse_command_line({"--bogus", "--layout"});
    CHECK(bad.errors.size() == 2);
    CHECK_FALSE(bad.layoutFile);

    const auto dashes = parse_command_line({"--", "--portable", "-x", "-"});
    CHECK(dashes.paths == std::vector<std::string>{"--portable", "-x", "-"});
    CHECK_FALSE(dashes.portable);
    CHECK(std::string(command_line_help()).find("--layout") != std::string::npos);
    CHECK(parse_command_line({"relative dir/with space", "C:\\Users\\me"}).paths.size() == 2);
}

TEST_CASE("settings: shortcuts of the renamed configuration commands carry over to workspaces") {
    const auto parsed = qc::parse_settings("[meta]\nschema_version = 2\n[shortcuts]\nconfig.commit = Ctrl+Shift+S\nconfig.next = F12\nfile.copy-to = Ctrl+K\n");
    CHECK(parsed.settings.shortcuts.at("workspace.save") == "Ctrl+Shift+S");
    CHECK(parsed.settings.shortcuts.at("workspace.next") == "F12");
    CHECK(parsed.settings.shortcuts.at("file.copy-to") == "Ctrl+K");
    CHECK_FALSE(parsed.settings.shortcuts.contains("config.commit"));
}

TEST_CASE("terminals, icon size and the tab dock layout survive a save and load") {
    Session s = make_session(LayoutKind::TwoVertical);
    auto& tab = s.panes[0].tabs[0];
    tab.path = "/srv";
    tab.iconSize = 128;
    tab.terminalShown = true;
    tab.terminals = {{"wsl.exe -d Arch", "Arch"}, {"", ""}};
    s.panes[0].tabs.push_back(TabState{});
    s.panes[0].dock = "c1,r1";
    const auto back = load_layout(save_layout(s));
    CHECK(back.errors.empty());
    const auto& t = back.session.panes[0].tabs[0];
    CHECK(t.iconSize == 128);
    CHECK(t.terminalShown);
    REQUIRE(t.terminals.size() == 2);
    CHECK(t.terminals[0].shell == "wsl.exe -d Arch");
    CHECK(t.terminals[0].label == "Arch");
    CHECK(t.terminals[1].shell.empty());
    CHECK(back.session.panes[0].dock == s.panes[0].dock);
    CHECK(back.session.panes[1].dock.empty());
}

TEST_CASE("same_setup ignores terminals and icon zoom, but not how the tabs are docked") {
    Session a = make_session(LayoutKind::Single);
    a.panes[0].tabs.push_back(TabState{});
    a.panes[0].dock = "c1,r1";
    Session b = a;
    b.panes[0].tabs[0].terminals = {{"", ""}};
    b.panes[0].tabs[0].terminalShown = true;
    b.panes[0].tabs[0].iconSize = 64;
    CHECK(same_setup(a, b));
    b.panes[0].dock = "c2";  // both tabs in one strip instead of two
    CHECK_FALSE(same_setup(a, b));
}
