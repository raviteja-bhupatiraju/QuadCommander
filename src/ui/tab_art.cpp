#include "tab_art.hpp"

#include <wx/aui/auibook.h>
#include <wx/dc.h>
#include <wx/graphics.h>

#include <memory>

#include "icons.hpp"
#include "theme.hpp"

namespace qc::ui {
namespace {

struct Metrics {
    int padX, padY, icon, gap, close, bar;
};

Metrics metrics(const wxWindow* w) {
    return {w->FromDIP(10), w->FromDIP(6), w->FromDIP(16), w->FromDIP(6), w->FromDIP(14), w->FromDIP(2)};
}

bool shows_close(int closeButtonState) { return closeButtonState != wxAUI_BUTTON_STATE_HIDDEN; }

}  // namespace

void FlatTabArt::DrawBorder(wxDC& dc, wxWindow*, const wxRect& rect) {
    dc.SetPen(wxPen(theme::border()));
    dc.SetBrush(*wxTRANSPARENT_BRUSH);
    dc.DrawRectangle(rect);
}

void FlatTabArt::DrawBackground(wxDC& dc, wxWindow*, const wxRect& rect) {
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(theme::face()));
    dc.DrawRectangle(rect.x, rect.y, rect.width, rect.height + 1);
    dc.SetPen(wxPen(theme::border()));
    dc.DrawLine(rect.x, rect.GetBottom(), rect.GetRight() + 1, rect.GetBottom());
}

wxSize FlatTabArt::GetTabSize(TabMeasureDC& dc, wxWindow* wnd, const wxString& caption, const wxBitmapBundle& bitmap,
                              bool active, int closeButtonState, int* xExtent) {
    const auto m = metrics(wnd);
    dc.SetFont(active ? m_selectedFont : m_normalFont);
    const wxString measured = caption.empty() ? wxString("Xg") : caption;
    auto cached = extents_.find(measured);
    if (cached == extents_.end()) {
        wxCoord w = 0, h = 0;
        dc.GetTextExtent(measured, &w, &h);
        if (extents_.size() > 256) { extents_.clear(); }
        cached = extents_.emplace(measured, wxSize(w, h)).first;
    }
    wxCoord tw = caption.empty() ? 0 : cached->second.x, th = cached->second.y;
    int w = m.padX + tw + m.padX;
    if (bitmap.IsOk()) {
        w += m.icon + m.gap;
    }
    if (shows_close(closeButtonState)) {
        w += m.gap + m.close - m.padX / 2;  // the cross sits closer to the edge than the text
    }
    const int h = std::max(th, m.icon) + 2 * m.padY + m.bar;
    if (xExtent) {
        *xExtent = w;
    }
    return {w, h};
}

void FlatTabArt::DrawTab(wxDC& dc, wxWindow* wnd, const wxAuiNotebookPage& page, const wxRect& inRect,
                         int closeButtonState, wxRect* outTabRect, wxRect* outButtonRect, int* xExtent) {
    const auto m = metrics(wnd);
    int extent = 0;
    const wxSize size = GetTabSize(dc, wnd, page.caption, page.bitmap, page.active, closeButtonState, &extent);
    const wxRect tab(inRect.x, inRect.y, size.x, inRect.height);

    if (page.active) {
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(theme::window()));
        dc.DrawRectangle(tab.x, tab.y, tab.width, tab.height + 1);  // covers the strip's bottom line
        dc.SetPen(wxPen(theme::border()));
        dc.DrawLine(tab.x, tab.y, tab.x, tab.GetBottom() + 1);
        dc.DrawLine(tab.GetRight(), tab.y, tab.GetRight(), tab.GetBottom() + 1);
        const bool hot = ownerActive_ && ownerActive_();
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(hot ? theme::accent() : theme::blend(theme::border(), theme::text(), 0.25)));
        dc.DrawRectangle(tab.x, tab.y, tab.width, m.bar);
    } else if (page.hover) {
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(theme::hover()));
        dc.DrawRectangle(tab.x + 1, tab.y + m.bar, tab.width - 2, tab.height - m.bar - 1);
    }

    int x = tab.x + m.padX;
    const int midY = tab.y + m.bar + (tab.height - m.bar) / 2;
    if (page.bitmap.IsOk()) {
        const wxBitmap bmp = plain_bitmap(page.bitmap, m.icon);
        dc.DrawBitmap(bmp, x, midY - bmp.GetLogicalHeight() / 2, true);
        x += m.icon + m.gap;
    }
    dc.SetFont(page.active ? m_selectedFont : m_normalFont);
    dc.SetTextForeground(page.active ? theme::text() : theme::muted_text());
    const int closeX = tab.GetRight() - m.padX / 2 - m.close;
    const int textRight = shows_close(closeButtonState) ? closeX - m.gap : tab.GetRight() - m.padX;
    dc.SetClippingRegion(x, tab.y, std::max(0, textRight - x), tab.height);
    dc.DrawText(page.caption, x, midY - dc.GetCharHeight() / 2);
    dc.DestroyClippingRegion();

    *outButtonRect = wxRect();
    if (shows_close(closeButtonState) && (page.active || page.hover)) {
        const wxRect btn(closeX, midY - m.close / 2, m.close, m.close);
        std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::CreateFromUnknownDC(dc));
        if (gc) {
            if (closeButtonState == wxAUI_BUTTON_STATE_HOVER || closeButtonState == wxAUI_BUTTON_STATE_PRESSED) {
                gc->SetPen(*wxTRANSPARENT_PEN);
                gc->SetBrush(wxBrush(theme::blend(theme::window(), theme::text(), 0.14)));
                gc->DrawRoundedRectangle(btn.x, btn.y, btn.width, btn.height, wnd->FromDIP(3));
            }
            const double inset = btn.width * 0.3;
            gc->SetPen(wxPen(page.active ? theme::text() : theme::muted_text(), wnd->FromDIP(1) * 1.4));
            gc->StrokeLine(btn.x + inset, btn.y + inset, btn.GetRight() + 1 - inset, btn.GetBottom() + 1 - inset);
            gc->StrokeLine(btn.GetRight() + 1 - inset, btn.y + inset, btn.x + inset, btn.GetBottom() + 1 - inset);
        }
        *outButtonRect = btn;
    }
    if (hint_ != DropHint::None && page.window == hintPage_) {
        dc.SetPen(*wxTRANSPARENT_PEN);
        if (hint_ == DropHint::Into) {
            dc.SetBrush(*wxTRANSPARENT_BRUSH);
            dc.SetPen(wxPen(theme::accent(), m.bar));
            dc.DrawRectangle(tab.x + m.bar / 2, tab.y + m.bar / 2, tab.width - m.bar, tab.height - m.bar);
        } else {
            const int w = wnd->FromDIP(3);
            const int x0 = hint_ == DropHint::Before ? tab.x - w / 2 : tab.GetRight() - w / 2;
            dc.SetBrush(wxBrush(theme::accent()));
            dc.DrawRectangle(std::max(x0, 0), tab.y, w, tab.height);
        }
    }
    *outTabRect = tab;
    *xExtent = extent;
}

}  // namespace qc::ui
