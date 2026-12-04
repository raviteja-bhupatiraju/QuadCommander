// A flat toolbar button with visible state: grey when there is nothing to do, amber when there is
// something to save, with hover/pressed feedback and a short green "saved" flash after a click.
// (Native toolbar tools can only be enabled or disabled, which is too subtle for a dirty state.)
#pragma once
#include <wx/bmpbndl.h>
#include <wx/control.h>
#include <wx/timer.h>

#include <array>
#include <functional>

namespace qc::ui {

class StateButton : public wxControl {
public:
    enum class State { Clean, Dirty };
    StateButton(wxWindow* parent, const wxString& cleanText, const wxString& dirtyText, const wxString& flashText,
                const wxBitmapBundle& icon);

    void set_state(State s);
    State state() const noexcept { return state_; }
    void flash();  // brief green confirmation, then back to the current state
    std::function<void()> onClick;

protected:
    wxSize DoGetBestSize() const override;

private:
    void paint();
    wxString current_text() const;
    const wxBitmap& icon_for_state(int kind, int px, const wxColour& text);  // cached per state, size and ink

    wxString clean_, dirty_, flashText_;
    wxBitmapBundle icon_;
    State state_ = State::Clean;
    bool hover_ = false, pressed_ = false, flashing_ = false;
    wxTimer flashTimer_;
    std::array<wxBitmap, 3> iconCache_;  // clean, dirty, flash
    int cachePx_ = 0;
    wxColour cacheInk_;
};

}  // namespace qc::ui
