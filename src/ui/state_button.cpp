#include "state_button.hpp"
#include "icons.hpp"

#include "wx_all.hpp"

#include <algorithm>

namespace qc::ui {

StateButton::StateButton(wxWindow* parent, const wxString& cleanText, const wxString& dirtyText, const wxString& flashText,
                         const wxBitmapBundle& icon)
    : wxControl(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE), clean_(cleanText), dirty_(dirtyText),
      flashText_(flashText), icon_(icon), flashTimer_(this) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetCursor(wxCursor(wxCURSOR_HAND));
    Bind(wxEVT_PAINT, [this](wxPaintEvent&) { paint(); });
    Bind(wxEVT_ENTER_WINDOW, [this](wxMouseEvent&) { hover_ = true; Refresh(); });
    Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { hover_ = false; pressed_ = false; Refresh(); });
    Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
        if (state_ == State::Dirty) { pressed_ = true; CaptureMouse(); Refresh(); }
        e.Skip();
    });
    Bind(wxEVT_LEFT_UP, [this](wxMouseEvent& e) {
        if (HasCapture()) { ReleaseMouse(); }
        const bool click = pressed_ && GetClientRect().Contains(e.GetPosition());
        pressed_ = false;
        Refresh();
        if (click && onClick) { onClick(); }
    });
    Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) { pressed_ = false; Refresh(); });
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) { flashing_ = false; Refresh(); });
}

wxString StateButton::current_text() const {
    return flashing_ ? flashText_ : (state_ == State::Dirty ? dirty_ : clean_);
}

void StateButton::set_state(State s) {
    if (s == state_) { return; }
    state_ = s;
    pressed_ = false;
    Refresh();
}

void StateButton::flash() {
    flashing_ = true;
    flashTimer_.StartOnce(1400);
    Refresh();
}

wxSize StateButton::DoGetBestSize() const {
    wxClientDC dc(const_cast<StateButton*>(this));
    dc.SetFont(GetFont());
    int w = 0, h = 0;
    for (const auto& t : {clean_, dirty_, flashText_}) {
        const wxSize e = dc.GetTextExtent(t);
        w = std::max(w, e.x);
        h = std::max(h, e.y);
    }
    const int icon = FromDIP(16);
    return wxSize(FromDIP(10) + icon + FromDIP(6) + w + FromDIP(10), std::max(h, icon) + FromDIP(8));
}

const wxBitmap& StateButton::icon_for_state(int kind, int px, const wxColour& text) {
    if (const auto ink = icon_ink(); px != cachePx_ || ink != cacheInk_) {  // DPI or theme changed
        iconCache_ = {};
        cachePx_ = px;
        cacheInk_ = ink;
    }
    wxBitmap& slot = iconCache_[static_cast<std::size_t>(kind)];
    if (!slot.IsOk()) {
        wxBitmap bmp = plain_bitmap(icon_, px);
        if (bmp.IsOk() && kind > 0) {
            // The icon is drawn in the theme ink colour; recolour it to match the label on coloured fills.
            wxImage img = bmp.ConvertToImage();
            for (int y = 0; y < img.GetHeight(); ++y) {
                for (int x = 0; x < img.GetWidth(); ++x) {
                    img.SetRGB(x, y, text.Red(), text.Green(), text.Blue());
                }
            }
            bmp = wxBitmap(img);
        } else if (bmp.IsOk()) {
            bmp = bmp.ConvertToDisabled();
        }
        slot = bmp;
    }
    return slot;
}

void StateButton::paint() {
    wxAutoBufferedPaintDC dc(this);
    dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
    dc.Clear();
    const wxSize size = GetClientSize();
    wxColour fill, text;
    if (flashing_) {
        fill = wxColour(46, 160, 67);       // saved: green
        text = *wxWHITE;
    } else if (state_ == State::Dirty) {
        fill = pressed_ ? wxColour(200, 120, 0) : hover_ ? wxColour(255, 190, 60) : wxColour(245, 166, 35);  // unsaved: amber
        text = *wxBLACK;
    } else {
        fill = hover_ ? wxSystemSettings::GetColour(wxSYS_COLOUR_BTNFACE) : GetParent()->GetBackgroundColour();
        text = wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT);
    }
    dc.SetPen(state_ == State::Dirty || flashing_ ? wxPen(fill.ChangeLightness(80)) : *wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(fill));
    dc.DrawRoundedRectangle(wxRect(size).Deflate(1), FromDIP(4));
    const int offset = pressed_ ? 1 : 0;  // pressed buttons sit one pixel lower
    const int icon = FromDIP(16);
    const wxBitmap& bmp = icon_for_state(flashing_ ? 2 : state_ == State::Dirty ? 1 : 0, icon, text);
    int x = FromDIP(10);
    if (bmp.IsOk()) {
        dc.DrawBitmap(bmp, x, (size.y - icon) / 2 + offset, true);
    }
    x += icon + FromDIP(6);
    dc.SetFont(GetFont());
    dc.SetTextForeground(text);
    const wxString label = current_text();
    dc.DrawText(label, x, (size.y - dc.GetTextExtent(label).y) / 2 + offset);
}

}  // namespace qc::ui
