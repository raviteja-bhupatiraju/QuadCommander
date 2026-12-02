// The restorable window state: layout, panes with tabs, splitters, geometry. Named layout files
// use the same text format (save_layout / load_layout).
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "qc/filter.hpp"
#include "qc/view_prefs.hpp"

namespace qc {

enum class LayoutKind {
    Single, TwoVertical, TwoHorizontal, ThreeLeftBig, ThreeRightBig, ThreeTopBig, ThreeBottomBig, Grid4
};

std::string_view to_string(LayoutKind k);
std::optional<LayoutKind> parse_layout_kind(std::string_view s);
int pane_count(LayoutKind k);

// The layout left when pane `closed` of `k` goes away: the remaining panes keep their places as
// far as the smaller layout allows (a neighbour takes over the freed space). `order` lists the old
// pane indices in the new layout's pane order. Nothing for a single pane.
struct LayoutAfterClose {
    LayoutKind kind;
    std::vector<int> order;
};
std::optional<LayoutAfterClose> layout_without(LayoutKind k, int closed);
// Splitters a layout needs; each fraction is the first part's share of its parent (0..1).
// Two*: [main]. Three*: [big vs rest, split of the rest]. Grid4: [columns, left rows, right rows].
int splitter_count(LayoutKind k);
std::vector<double> default_splitters(LayoutKind k);

// A terminal of a folder tab: what to start again after a restart (the shell's own state is not kept).
struct TerminalState {
    std::string shell;  // command line; empty = the default shell
    std::string label;  // the shell's name as shown on the tab
    bool operator==(const TerminalState&) const = default;
};

struct TabState {
    std::string path;  // UTF-8; empty = the default start folder
    bool locked = false;
    ViewPrefs view;
    FilterMode filterMode = FilterMode::Substring;
    std::string filterText;
    int iconSize = 0;  // icon and thumbnail size in pixels; 0 = the default
    std::vector<TerminalState> terminals;  // restarted in the tab's folder
    bool terminalShown = false;            // the terminal area was open
    bool operator==(const TabState&) const = default;
};

struct PaneState {
    std::vector<TabState> tabs{TabState{}};
    std::size_t activeTab = 0;
    // How the tabs are split into strips inside the pane (docked side by side). `tabs` are listed
    // strip by strip; this says how many tabs each strip has and where it is docked, e.g. "c2,r1":
    // a centre strip with two tabs, then a strip docked to the right with one. Empty = one strip.
    std::string dock;
    bool operator==(const PaneState&) const = default;
};

struct WindowGeometry {
    int x = 100, y = 100, width = 1280, height = 800;
    bool maximized = false;
    bool operator==(const WindowGeometry&) const = default;
};

// Side panels around the panes. Sizes are in device-independent pixels.
struct PanelState {
    bool showTree = true;
    int treeWidth = 200;
    bool showPreview = false;
    int terminalHeight = 260;  // used the next time the terminal panel opens
    bool operator==(const PanelState&) const = default;
};

struct Session {
    LayoutKind layout = LayoutKind::Grid4;
    std::vector<PaneState> panes = std::vector<PaneState>(4);
    std::size_t activePane = 0;
    std::vector<double> splitters = default_splitters(LayoutKind::Grid4);
    WindowGeometry window;
    PanelState panels;
    bool operator==(const Session&) const = default;
};

// True if two setups are the same as workspaces: layout, panes, tabs, folders, views, filters,
// visible panels and splitters (within 1%). Not compared: window geometry, panel sizes in pixels,
// and which pane and tab have the focus (moving around is not editing).
bool same_setup(const Session& a, const Session& b);

// A valid session for `layout`: one default pane per slot, default splitters.
Session make_session(LayoutKind layout);
// Repairs counts and ranges in place (panes, tabs, active indices, splitter fractions).
void normalize(Session& s);

struct SessionParse {
    Session session;
    std::vector<std::string> errors;
    bool usedDefaults = false;  // the text was unusable; `session` is a fresh default
};

std::string save_layout(const Session& s);
// Never throws; bad fields fall back to defaults and are reported in `errors`.
SessionParse load_layout(std::string_view text);

// "Reopen closed tab": a bounded stack of recently closed tabs, most recent popped first.
class ClosedTabs {
public:
    struct Closed {
        std::size_t pane = 0;
        std::size_t index = 0;  // where the tab sat in its pane
        TabState tab;
    };
    explicit ClosedTabs(std::size_t limit = 20) : limit_(limit) {}

    void push(Closed c);
    std::optional<Closed> pop();
    std::size_t size() const noexcept { return stack_.size(); }
    bool empty() const noexcept { return stack_.empty(); }

private:
    std::size_t limit_;
    std::vector<Closed> stack_;
};

}  // namespace qc
