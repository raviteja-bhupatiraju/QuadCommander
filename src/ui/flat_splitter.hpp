// A splitter with a flat, hairline sash instead of the platform's chunky 3D handle.
#pragma once
#include <wx/splitter.h>
#include <wx/utils.h>

#include <chrono>
#include <wx/dcclient.h>
#include <wx/settings.h>

namespace qc::ui {

class FlatSplitter : public wxSplitterWindow {
public:
    explicit FlatSplitter(wxWindow* parent)
        : wxSplitterWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxSP_LIVE_UPDATE | wxSP_NOBORDER | wxCLIP_CHILDREN) {}

    // Mouse moves arrive faster than heavy panes can be laid out; handling each builds a backlog and the
    // sash trails the pointer. With this on, a drag lays out at most once per ~16 ms: a vetoed move is
    // followed by the next one, to the pointer's current position.
    void throttle_drag() {
        Bind(wxEVT_SPLITTER_SASH_POS_CHANGING, [this](wxSplitterEvent& e) {
            const auto now = std::chrono::steady_clock::now();
            if (wxGetMouseState().LeftIsDown() && now - lastDragLayout_ < std::chrono::milliseconds(16)) {
                e.Veto();
                return;
            }
            lastDragLayout_ = now;
            e.Skip();
        });
    }

    // Wider than the drawn sash: panes leave a gutter beside it (see sash_grab.hpp) and presses there count.
    bool SashHitTest(int x, int y) override {
        if (!IsSplit()) { return false; }
        const int tolerance = FromDIP(3);
        const int pos = GetSashPosition();
        const int size = GetSashSize();
        const int along = GetSplitMode() == wxSPLIT_VERTICAL ? x : y;
        return along >= pos - tolerance && along <= pos + size + tolerance;
    }

    void DrawSash(wxDC& dc) override {
        if (!IsSplit()) {
            return;
        }
        const bool vertical = GetSplitMode() == wxSPLIT_VERTICAL;
        const int pos = GetSashPosition();
        const int size = GetSashSize();
        const wxSize client = GetClientSize();
        const wxColour face = wxSystemSettings::GetColour(wxSYS_COLOUR_BTNFACE);
        const wxColour line = wxSystemSettings::GetColour(wxSYS_COLOUR_BTNSHADOW);
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(face));
        wxRect r = vertical ? wxRect(pos, 0, size, client.y) : wxRect(0, pos, client.x, size);
        dc.DrawRectangle(r);
        dc.SetPen(wxPen(line));
        if (vertical) {
            dc.DrawLine(r.x + size / 2, 0, r.x + size / 2, client.y);
        } else {
            dc.DrawLine(0, r.y + size / 2, client.x, r.y + size / 2);
        }
    }

private:
    std::chrono::steady_clock::time_point lastDragLayout_{};
};

}  // namespace qc::ui
