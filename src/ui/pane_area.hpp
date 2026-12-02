// Arranges 1-4 panes with nested wxSplitterWindows (chosen over wxAuiManager: sash ratios are
// simple to persist and double-click-to-equalize is one event; see docs/DECISIONS.md).
#pragma once
#include <wx/panel.h>

#include <vector>

#include "qc/session.hpp"

class wxSplitterWindow;

namespace qc::ui {

class RatioSplitter;

class PaneArea : public wxPanel {
public:
    explicit PaneArea(wxWindow* parent);
    // `panes` are re-parented into the new splitter tree; panes beyond the layout's count are hidden.
    void set_layout(LayoutKind kind, const std::vector<wxWindow*>& panes, const std::vector<double>& fractions);
    std::vector<double> fractions() const;
    void equalize();
    void set_fractions(const std::vector<double>& f);  // re-applies saved splitter positions
    LayoutKind kind() const noexcept { return kind_; }

private:
    wxWindow* build(LayoutKind kind, const std::vector<wxWindow*>& p, const std::vector<double>& f);
    RatioSplitter* split(wxWindow* parent, bool vertical, wxWindow* a, wxWindow* b, double ratio);

    LayoutKind kind_ = LayoutKind::Single;
    wxWindow* root_ = nullptr;
    std::vector<RatioSplitter*> splitters_;  // in session order
};

}  // namespace qc::ui
