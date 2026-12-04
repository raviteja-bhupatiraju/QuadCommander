#include "qc/session.hpp"

#include <cmath>
#include <algorithm>
#include <array>

#include "qc/text_codec.hpp"

namespace qc {
namespace {
constexpr int kSessionVersion = 1;
constexpr std::array<std::string_view, 8> kLayoutNames{"single", "two_vertical", "two_horizontal", "three_left_big",
                                                       "three_right_big", "three_top_big", "three_bottom_big", "grid4"};
constexpr double kMinFraction = 0.05, kMaxFraction = 0.95;
constexpr std::size_t kMaxTabsPerPane = 200;

std::string pane_section(std::size_t pane) { return "pane." + std::to_string(pane); }
std::string tab_section(std::size_t pane, std::size_t tab) { return pane_section(pane) + ".tab." + std::to_string(tab); }
}  // namespace

std::string_view to_string(LayoutKind k) { return kLayoutNames[static_cast<std::size_t>(k)]; }

std::optional<LayoutKind> parse_layout_kind(std::string_view s) {
    const auto it = std::ranges::find(kLayoutNames, to_lower_ascii(trim(s)));
    return it == kLayoutNames.end() ? std::nullopt : std::optional(static_cast<LayoutKind>(it - kLayoutNames.begin()));
}

int pane_count(LayoutKind k) {
    switch (k) {
    case LayoutKind::Single: return 1;
    case LayoutKind::TwoVertical:
    case LayoutKind::TwoHorizontal: return 2;
    case LayoutKind::Grid4: return 4;
    default: return 3;
    }
}

std::optional<LayoutAfterClose> layout_without(LayoutKind k, int closed) {
    using K = LayoutKind;
    if (closed < 0 || closed >= pane_count(k)) {
        return std::nullopt;
    }
    const auto c = static_cast<std::size_t>(closed);
    // Positions (see PaneArea::build): Grid4 0 TL, 1 TR, 2 BL, 3 BR. Three*: 0 is the big pane,
    // 1 and 2 share the other half, 1 first (top or left).
    switch (k) {
    case K::Single:
        return std::nullopt;
    case K::TwoVertical:
    case K::TwoHorizontal:
        return LayoutAfterClose{K::Single, {closed == 0 ? 1 : 0}};
    case K::ThreeLeftBig: {  // 0 left | 1 top-right, 2 bottom-right
        static const LayoutAfterClose r[] = {{K::TwoHorizontal, {1, 2}}, {K::TwoVertical, {0, 2}}, {K::TwoVertical, {0, 1}}};
        return r[c];
    }
    case K::ThreeRightBig: {  // 1 top-left, 2 bottom-left | 0 right
        static const LayoutAfterClose r[] = {{K::TwoHorizontal, {1, 2}}, {K::TwoVertical, {2, 0}}, {K::TwoVertical, {1, 0}}};
        return r[c];
    }
    case K::ThreeTopBig: {  // 0 top / 1 bottom-left, 2 bottom-right
        static const LayoutAfterClose r[] = {{K::TwoVertical, {1, 2}}, {K::TwoHorizontal, {0, 2}}, {K::TwoHorizontal, {0, 1}}};
        return r[c];
    }
    case K::ThreeBottomBig: {  // 1 top-left, 2 top-right / 0 bottom
        static const LayoutAfterClose r[] = {{K::TwoVertical, {1, 2}}, {K::TwoHorizontal, {2, 0}}, {K::TwoHorizontal, {1, 0}}};
        return r[c];
    }
    case K::Grid4: {  // the pane below/above the closed one takes its whole column
        static const LayoutAfterClose r[] = {{K::ThreeLeftBig, {2, 1, 3}}, {K::ThreeRightBig, {3, 0, 2}},
                                             {K::ThreeLeftBig, {0, 1, 3}}, {K::ThreeRightBig, {1, 0, 2}}};
        return r[c];
    }
    }
    return std::nullopt;
}

bool same_setup(const Session& a, const Session& b) {
    const auto key = [](Session s) {
        s.window = {};
        s.panels.treeWidth = 0;
        s.panels.terminalHeight = 0;
        s.activePane = 0;
        for (auto& p : s.panes) {
            p.activeTab = 0;
            for (auto& t : p.tabs) {  // moving a terminal or zooming icons is not editing the setup
                t.terminals.clear();
                t.terminalShown = false;
                t.iconSize = 0;
            }
        }
        s.splitters.clear();  // compared separately, with a tolerance
        return s;
    };
    if (key(a) != key(b) || a.splitters.size() != b.splitters.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.splitters.size(); ++i) {
        if (std::abs(a.splitters[i] - b.splitters[i]) >= 0.01) {  // a sash restored to the nearest pixel
            return false;
        }
    }
    return true;
}

int splitter_count(LayoutKind k) {
    switch (k) {
    case LayoutKind::Single: return 0;
    case LayoutKind::TwoVertical:
    case LayoutKind::TwoHorizontal: return 1;
    case LayoutKind::Grid4: return 3;
    default: return 2;
    }
}

std::vector<double> default_splitters(LayoutKind k) {
    std::vector<double> v(static_cast<std::size_t>(splitter_count(k)), 0.5);
    const bool bigFirst = k == LayoutKind::ThreeLeftBig || k == LayoutKind::ThreeTopBig;
    const bool bigLast = k == LayoutKind::ThreeRightBig || k == LayoutKind::ThreeBottomBig;
    if (!v.empty() && (bigFirst || bigLast)) {
        v[0] = bigFirst ? 0.6 : 0.4;
    }
    return v;
}

Session make_session(LayoutKind layout) {
    Session s;
    s.layout = layout;
    s.panes.assign(static_cast<std::size_t>(pane_count(layout)), PaneState{});
    s.splitters = default_splitters(layout);
    return s;
}

void normalize(Session& s) {
    s.panes.resize(static_cast<std::size_t>(pane_count(s.layout)));
    for (auto& p : s.panes) {
        if (p.tabs.empty()) {
            p.tabs.emplace_back();
        }
        p.activeTab = std::min(p.activeTab, p.tabs.size() - 1);
    }
    s.activePane = std::min(s.activePane, s.panes.size() - 1);
    const auto defaults = default_splitters(s.layout);
    const auto have = s.splitters.size();
    s.splitters.resize(defaults.size());
    for (std::size_t i = have; i < defaults.size(); ++i) { s.splitters[i] = defaults[i]; }  // a short list is completed, not zero-filled
    for (std::size_t i = 0; i < defaults.size(); ++i) {
        // NaN fails both comparisons of clamp, so test it explicitly.
        s.splitters[i] = s.splitters[i] == s.splitters[i] ? std::clamp(s.splitters[i], kMinFraction, kMaxFraction) : defaults[i];
    }
    s.panels.treeWidth = std::clamp(s.panels.treeWidth, 80, 1500);
    s.panels.terminalHeight = std::clamp(s.panels.terminalHeight, 80, 2000);
    if (s.window.x <= -30000 || s.window.y <= -30000) {  // Windows parks a minimized window near -32000: unreachable when restored
        s.window.x = WindowGeometry{}.x;
        s.window.y = WindowGeometry{}.y;
    }
    s.window.width = std::max(s.window.width, 200);
    s.window.height = std::max(s.window.height, 150);
}

std::string save_layout(const Session& session) {
    Session s = session;
    normalize(s);
    IniDoc doc;
    doc.set("meta", "schema_version", std::to_string(kSessionVersion));
    doc.set("layout", "kind", std::string(to_string(s.layout)));
    doc.set("layout", "active_pane", std::to_string(s.activePane));
    std::string splits;
    for (const auto f : s.splitters) {
        splits += (splits.empty() ? "" : ",") + double_text(f);
    }
    doc.set("layout", "splitters", splits);
    doc.set("window", "x", std::to_string(s.window.x));
    doc.set("window", "y", std::to_string(s.window.y));
    doc.set("window", "width", std::to_string(s.window.width));
    doc.set("window", "height", std::to_string(s.window.height));
    doc.set("window", "maximized", bool_text(s.window.maximized));
    doc.set("panels", "show_tree", bool_text(s.panels.showTree));
    doc.set("panels", "tree_width", std::to_string(s.panels.treeWidth));
    doc.set("panels", "show_preview", bool_text(s.panels.showPreview));
    doc.set("panels", "terminal_height", std::to_string(s.panels.terminalHeight));
    for (std::size_t p = 0; p < s.panes.size(); ++p) {
        const auto& pane = s.panes[p];
        doc.set(pane_section(p), "active_tab", std::to_string(pane.activeTab));
        doc.set(pane_section(p), "tabs", std::to_string(pane.tabs.size()));
        if (!pane.dock.empty()) { doc.set(pane_section(p), "dock", pane.dock); }
        for (std::size_t t = 0; t < pane.tabs.size(); ++t) {
            const auto& tab = pane.tabs[t];
            const auto sec = tab_section(p, t);
            doc.set(sec, "path", tab.path);
            doc.set(sec, "locked", bool_text(tab.locked));
            doc.set(sec, "view", encode_view_prefs(tab.view));
            doc.set(sec, "filter_mode", std::string(to_string(tab.filterMode)));
            doc.set(sec, "filter", tab.filterText);
            if (tab.iconSize > 0) { doc.set(sec, "icon_size", std::to_string(tab.iconSize)); }
            if (!tab.terminals.empty()) {
                doc.set(sec, "terminals", std::to_string(tab.terminals.size()));
                doc.set(sec, "terminal_shown", bool_text(tab.terminalShown));
                for (std::size_t k = 0; k < tab.terminals.size(); ++k) {
                    doc.set(sec, "terminal." + std::to_string(k) + ".shell", tab.terminals[k].shell);
                    doc.set(sec, "terminal." + std::to_string(k) + ".label", tab.terminals[k].label);
                }
            }
        }
    }
    return write_ini(doc);
}

namespace {
class Reader {
public:
    Reader(const IniDoc& d, std::vector<std::string>& errs) : doc_(d), errors_(errs) {}

    std::string text(std::string_view sec, std::string_view key, std::string def) const {
        const auto v = doc_.get(sec, key);
        return v ? std::string(*v) : std::move(def);
    }
    template <class T>
    void number(std::string_view sec, std::string_view key, T& dst, std::int64_t lo, std::int64_t hi) {
        if (const auto v = doc_.get(sec, key)) {
            const auto n = parse_int(*v);
            if (n && *n >= lo && *n <= hi) {
                dst = static_cast<T>(*n);
            } else {
                bad(sec, key);
            }
        }
    }
    void flag(std::string_view sec, std::string_view key, bool& dst) {
        if (const auto v = doc_.get(sec, key)) {
            if (const auto b = parse_bool(*v)) {
                dst = *b;
            } else {
                bad(sec, key);
            }
        }
    }
    void bad(std::string_view sec, std::string_view key) {
        errors_.push_back("invalid value for [" + std::string(sec) + "] " + std::string(key));
    }

private:
    const IniDoc& doc_;
    std::vector<std::string>& errors_;
};

void read_tab(Reader& r, const IniDoc& doc, const std::string& sec, TabState& tab) {
    tab.path = r.text(sec, "path", "");
    r.flag(sec, "locked", tab.locked);
    if (const auto v = doc.get(sec, "view")) {
        bool ok = true;
        tab.view = decode_view_prefs(*v, &ok);
        if (!ok) {
            r.bad(sec, "view");
        }
    }
    if (const auto v = doc.get(sec, "filter_mode")) {
        if (const auto m = parse_filter_mode(*v)) {
            tab.filterMode = *m;
        } else {
            r.bad(sec, "filter_mode");
        }
    }
    tab.filterText = r.text(sec, "filter", "");
    r.number(sec, "icon_size", tab.iconSize, 0, 1024);
    std::size_t terminals = 0;
    r.number(sec, "terminals", terminals, 0, 1'000'000);
    terminals = std::min<std::size_t>(terminals, 16);
    for (std::size_t k = 0; k < terminals; ++k) {
        const auto key = "terminal." + std::to_string(k);
        tab.terminals.push_back({r.text(sec, key + ".shell", ""), r.text(sec, key + ".label", "")});
    }
    r.flag(sec, "terminal_shown", tab.terminalShown);
}
}  // namespace

SessionParse load_layout(std::string_view text) {
    SessionParse out;
    std::vector<std::string> iniErrors;
    const auto doc = parse_ini(text, &iniErrors);
    out.errors = iniErrors;
    const auto layoutName = doc.get("layout", "kind");
    const auto kind = layoutName ? parse_layout_kind(*layoutName) : std::nullopt;
    if (!kind) {
        out.errors.push_back("missing or unknown layout kind; using the default layout");
        out.session = make_session(LayoutKind::Grid4);
        out.usedDefaults = true;
        return out;
    }
    Reader r(doc, out.errors);
    Session& s = out.session;
    s = make_session(*kind);
    r.number("layout", "active_pane", s.activePane, 0, 1000);
    if (const auto v = doc.get("layout", "splitters")) {
        s.splitters.clear();
        for (const auto part : split_escaped(*v, ',')) {
            if (trim(*v).empty()) {
                break;  // a layout without splitters
            }
            const auto f = parse_double(part);
            if (!f) {
                r.bad("layout", "splitters");
                break;
            }
            s.splitters.push_back(*f);
        }
    }
    r.number("window", "x", s.window.x, -100000, 100000);
    r.number("window", "y", s.window.y, -100000, 100000);
    r.number("window", "width", s.window.width, 1, 100000);
    r.number("window", "height", s.window.height, 1, 100000);
    r.flag("window", "maximized", s.window.maximized);
    r.flag("panels", "show_tree", s.panels.showTree);
    r.number("panels", "tree_width", s.panels.treeWidth, 1, 100000);
    r.flag("panels", "show_preview", s.panels.showPreview);
    r.number("panels", "terminal_height", s.panels.terminalHeight, 1, 100000);
    for (std::size_t p = 0; p < s.panes.size(); ++p) {
        auto& pane = s.panes[p];
        std::size_t tabs = 1;
        r.number(pane_section(p), "tabs", tabs, 1, 1'000'000);
        tabs = std::min(tabs, kMaxTabsPerPane);  // too many: keep the first ones rather than dropping them all
        r.number(pane_section(p), "active_tab", pane.activeTab, 0, 1000);
        pane.dock = r.text(pane_section(p), "dock", "");
        pane.tabs.assign(tabs, TabState{});
        for (std::size_t t = 0; t < tabs; ++t) {
            read_tab(r, doc, tab_section(p, t), pane.tabs[t]);
        }
    }
    normalize(s);
    return out;
}

void ClosedTabs::push(Closed c) {
    stack_.push_back(std::move(c));
    if (stack_.size() > limit_) {
        stack_.erase(stack_.begin());
    }
}

std::optional<ClosedTabs::Closed> ClosedTabs::pop() {
    if (stack_.empty()) {
        return std::nullopt;
    }
    auto c = std::move(stack_.back());
    stack_.pop_back();
    return c;
}

}  // namespace qc
