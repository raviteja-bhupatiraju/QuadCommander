// Flat notebook tabs: the selected tab merges into the page and carries an accent bar (in the
// accent colour while its pane is the active one), others are plain text on the face colour.
// The close cross shows on the selected and the hovered tab only.
#pragma once
#include <map>
#include <wx/aui/tabart.h>

#include <functional>

namespace qc::ui {

// wxWidgets 3.3 measures tabs on a wxReadOnlyDC; 3.2 used a plain wxDC.
#if wxCHECK_VERSION(3, 3, 0)
using TabMeasureDC = wxReadOnlyDC;
#else
using TabMeasureDC = wxDC;
#endif

class FlatTabArt : public wxAuiGenericTabArt {
public:
    // Same weight for every tab: the selected one stands out by colour, and widths never jump.
    explicit FlatTabArt(std::function<bool()> ownerActive) : ownerActive_(std::move(ownerActive)) {
        m_selectedFont = m_normalFont;
    }
    void SetNormalFont(const wxFont& font) override {
        m_normalFont = m_selectedFont = font;
        extents_.clear();
    }
    void SetSelectedFont(const wxFont&) override {}  // the notebook asks for bold; keep one weight

    wxAuiTabArt* Clone() override { return new FlatTabArt(*this); }
    void DrawBorder(wxDC& dc, wxWindow* wnd, const wxRect& rect) override;
    void DrawBackground(wxDC& dc, wxWindow* wnd, const wxRect& rect) override;
    void DrawTab(wxDC& dc, wxWindow* wnd, const wxAuiNotebookPage& page, const wxRect& inRect, int closeButtonState,
                 wxRect* outTabRect, wxRect* outButtonRect, int* xExtent) override;
    wxSize GetTabSize(TabMeasureDC& dc, wxWindow* wnd, const wxString& caption, const wxBitmapBundle& bitmap,
                      bool active, int closeButtonState, int* xExtent) override;
#if wxCHECK_VERSION(3, 3, 0)
    // 3.3's generic art draws through these; the wxAuiTabArt versions forward to DrawTab/GetTabSize.
    int DrawPageTab(wxDC& dc, wxWindow* wnd, wxAuiNotebookPage& page, const wxRect& rect) override {
        return wxAuiTabArt::DrawPageTab(dc, wnd, page, rect);
    }
    wxSize GetPageTabSize(TabMeasureDC& dc, wxWindow* wnd, const wxAuiNotebookPage& page,
                          int* xExtent = nullptr) override {
        return wxAuiTabArt::GetPageTabSize(dc, wnd, page, xExtent);
    }
#endif
    int GetIndentSize() override { return 0; }

    // Feedback while something is dragged over the strip: a bar beside `page` (a new tab opens
    // there) or a tinted `page` (the drop goes into that tab's folder).
    enum class DropHint { None, Before, After, Into };
    void set_drop_hint(const wxWindow* page, DropHint hint) {
        hintPage_ = page;
        hint_ = hint;
    }

private:
    std::function<bool()> ownerActive_;
    const wxWindow* hintPage_ = nullptr;
    DropHint hint_ = DropHint::None;

private:
    std::map<wxString, wxSize> extents_;  // label -> text size: measuring text is the costly part of every tab layout
};

}  // namespace qc::ui
