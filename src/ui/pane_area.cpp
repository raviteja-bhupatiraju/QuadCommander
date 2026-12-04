#include "perf.hpp"
#include <chrono>
#include <wx/utils.h>
#include "pane_area.hpp"
#include "wx_all.hpp"

#include <wx/sizer.h>
#include <wx/utils.h>
#include "flat_splitter.hpp"
#include <wx/splitter.h>

#include <algorithm>

namespace qc::ui {

// A splitter that remembers its sash as a ratio, so window resizes keep the proportions.
class RatioSplitter : public FlatSplitter {
public:
    RatioSplitter(wxWindow* parent, bool vertical, double ratio)
        : FlatSplitter(parent),
          vertical_(vertical), ratio_(ratio) {
        SetMinimumPaneSize(FromDIP(60));
        // Gravity = the ratio: when the window is resized, wxWidgets' own layout already puts the
        // sash where the ratio wants it, so one layout pass per size event is enough. apply() only
        // corrects rounding, once things have settled.
        SetSashGravity(ratio_);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
            e.Skip();
            if (!applyQueued_) {
                applyQueued_ = true;
                CallAfter([this] { applyQueued_ = false; apply(); });
            }
        });
        // CHANGING is sent only while the user drags the sash; CHANGED follows after the mouse is
        // released. Layout-time sash moves send neither from the user, so they never alter the ratio.
        Bind(wxEVT_SPLITTER_SASH_POS_CHANGING, [this](wxSplitterEvent& e) {
            if (!applying_ && applied_) {
                // Mouse moves arrive faster than the panes can be laid out; handling each one builds a
                // backlog and the sash trails the mouse. While the button is down at most one layout
                // per frame is done: a vetoed move is followed by the next one, to the mouse's current
                // position.
                const auto now = std::chrono::steady_clock::now();
                if (wxGetMouseState().LeftIsDown() && now - lastLayout_ < std::chrono::milliseconds(16)) {
                    e.Veto();
                    return;
                }
                lastLayout_ = now;
                userDrag_ = true;
                const int total = vertical_ ? GetClientSize().x : GetClientSize().y;
                if (total > 0) { ratio_ = std::clamp(static_cast<double>(e.GetSashPosition()) / total, 0.05, 0.95); }  // live
            }
            e.Skip();
        });
        Bind(wxEVT_SPLITTER_SASH_POS_CHANGED, [this](wxSplitterEvent& e) {
            const int total = vertical_ ? GetClientSize().x : GetClientSize().y;
            if (userDrag_ && total > 0) {
                ratio_ = std::clamp(static_cast<double>(e.GetSashPosition()) / total, 0.05, 0.95);
                SetSashGravity(ratio_);
            }
            userDrag_ = false;
            e.Skip();
        });
        Bind(wxEVT_SPLITTER_DOUBLECLICKED, [this](wxSplitterEvent& e) {
            e.Veto();  // the default would unsplit; here it equalizes
            set_ratio(0.5);
        });
    }
    double ratio() const { return ratio_; }
    void set_ratio(double r) { ratio_ = std::clamp(r, 0.05, 0.95); SetSashGravity(ratio_); apply(); }
    void apply() {
        perf::Scope perfScope("splitter.apply");
        const int total = vertical_ ? GetClientSize().x : GetClientSize().y;
        if (total <= 0 || !IsSplit()) {
            return;
        }
        const int wanted = static_cast<int>(total * ratio_);
        if (wanted == GetSashPosition()) { return; }  // the size event already laid the panes out
        applying_ = true;
        SetSashPosition(wanted);
        applying_ = false;
        applied_ = true;
    }

private:
    bool vertical_;
    double ratio_;
    std::chrono::steady_clock::time_point lastLayout_{};
    bool applying_ = false;
    bool applyQueued_ = false;
    bool applied_ = false;
    bool userDrag_ = false;
};

PaneArea::PaneArea(wxWindow* parent) : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL | wxCLIP_CHILDREN) { SetSizer(new wxBoxSizer(wxVERTICAL)); }

RatioSplitter* PaneArea::split(wxWindow* parent, bool vertical, wxWindow* a, wxWindow* b, double ratio) {
    auto* s = new RatioSplitter(parent, vertical, ratio);
    a->Reparent(s);
    b->Reparent(s);
    a->Show();
    b->Show();
    if (vertical) {
        s->SplitVertically(a, b);
    } else {
        s->SplitHorizontally(a, b);
    }
    splitters_.push_back(s);
    return s;
}

wxWindow* PaneArea::build(LayoutKind kind, const std::vector<wxWindow*>& p, const std::vector<double>& f) {
    const auto fr = [&](std::size_t i) { return i < f.size() ? f[i] : 0.5; };
    // Splitters are created bottom-up on `this` first; the final nesting is fixed by Reparent.
    switch (kind) {
    case LayoutKind::Single:
        p[0]->Reparent(this);
        p[0]->Show();
        return p[0];
    case LayoutKind::TwoVertical:
        return split(this, true, p[0], p[1], fr(0));
    case LayoutKind::TwoHorizontal:
        return split(this, false, p[0], p[1], fr(0));
    case LayoutKind::ThreeLeftBig:
    case LayoutKind::ThreeRightBig:
    case LayoutKind::ThreeTopBig:
    case LayoutKind::ThreeBottomBig: {
        const bool big_first = kind == LayoutKind::ThreeLeftBig || kind == LayoutKind::ThreeTopBig;
        const bool sideBySide = kind == LayoutKind::ThreeLeftBig || kind == LayoutKind::ThreeRightBig;
        // Panes 1 and 2 share the small half; pane 0 is the big one.
        auto* outer = new RatioSplitter(this, sideBySide, fr(0));
        auto* inner = new RatioSplitter(outer, !sideBySide, fr(1));
        splitters_.push_back(outer);
        splitters_.push_back(inner);
        p[1]->Reparent(inner);
        p[2]->Reparent(inner);
        p[0]->Reparent(outer);
        for (auto* w : p) { w->Show(); }
        if (sideBySide) { inner->SplitHorizontally(p[1], p[2]); } else { inner->SplitVertically(p[1], p[2]); }
        const auto splitOuter = [&](wxWindow* a, wxWindow* b) {
            if (sideBySide) { outer->SplitVertically(a, b); } else { outer->SplitHorizontally(a, b); }
        };
        if (big_first) { splitOuter(p[0], inner); } else { splitOuter(inner, p[0]); }
        return outer;
    }
    case LayoutKind::Grid4: {
        auto* cols = new RatioSplitter(this, true, fr(0));
        auto* left = new RatioSplitter(cols, false, fr(1));
        auto* right = new RatioSplitter(cols, false, fr(2));
        splitters_ = {cols, left, right};
        p[0]->Reparent(left);
        p[2]->Reparent(left);
        p[1]->Reparent(right);
        p[3]->Reparent(right);
        for (auto* w : p) { w->Show(); }
        left->SplitHorizontally(p[0], p[2]);
        right->SplitHorizontally(p[1], p[3]);
        cols->SplitVertically(left, right);
        return cols;
    }
    }
    return nullptr;
}

void PaneArea::set_layout(LayoutKind kind, const std::vector<wxWindow*>& panes,
                          const std::vector<double>& fractions) {
    const std::size_t need = static_cast<std::size_t>(pane_count(kind));
    // Park every pane on this panel first so destroying the old tree never destroys a pane.
    for (auto* p : panes) {
        p->Reparent(this);
        p->Hide();
    }
    if (root_ && !std::ranges::count(panes, root_)) {
        root_->Destroy();
    } else if (root_) {
        GetSizer()->Detach(root_);
    }
    GetSizer()->Clear(false);
    splitters_.clear();
    root_ = nullptr;
    kind_ = kind;
    std::vector<wxWindow*> used(panes.begin(), panes.begin() + static_cast<std::ptrdiff_t>(std::min(need, panes.size())));
    if (used.size() < need) {
        return;
    }
    root_ = build(kind, used, fractions);
    GetSizer()->Add(root_, 1, wxEXPAND);
    Layout();
    for (auto* s : splitters_) {
        s->apply();
    }
}

std::vector<double> PaneArea::fractions() const {
    std::vector<double> out;
    for (auto* s : splitters_) {
        out.push_back(s->ratio());
    }
    return out;
}

void PaneArea::set_fractions(const std::vector<double>& f) {
    for (std::size_t i = 0; i < splitters_.size() && i < f.size(); ++i) {
        splitters_[i]->set_ratio(f[i]);
    }
}

void PaneArea::equalize() {
    for (auto* s : splitters_) {
        s->set_ratio(0.5);
    }
}

}  // namespace qc::ui
