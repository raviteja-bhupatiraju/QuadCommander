// The window's own title bar (Windows, "menus and workspace tabs in the title bar"): menu
// names, the workspace tabs, the window title in the free space, and minimize / maximize /
// close. The free space stays the system caption: the frame reports it as such, so dragging,
// double-click to maximize, snapping and the system menu work as usual.
#pragma once
#include <wx/panel.h>

#include <functional>
#include <optional>
#include <vector>

namespace qc::ui {

class WorkspaceTabs;

class TitleBar : public wxPanel {
public:
    enum class Part { Caption, Control, Minimize, Maximize, Close };

    explicit TitleBar(wxWindow* parent);

    void set_menus(std::vector<wxString> labels);  // "&File" style labels
    void set_title(const wxString& title);
    void set_maximized(bool maximized);
    void set_window_active(bool active);
    WorkspaceTabs* tabs() const noexcept { return tabs_; }
    void relayout();  // after the tabs changed width

    Part hit_test(wxPoint client) const;
    // Where the menu `i` drops down (screen coordinates).
    wxPoint menu_anchor(std::size_t i) const;

    std::function<void(std::size_t)> onMenu;
    std::function<void()> onMinimize, onMaximize, onClose;

#ifdef __WXMSW__
    WXLRESULT MSWWindowProc(WXUINT msg, WXWPARAM wParam, WXLPARAM lParam) override;
#endif

private:
    void paint();
    std::optional<std::size_t> menu_at(wxPoint p) const;
    std::optional<Part> button_at(wxPoint p) const;
    int bar_height() const;

    std::vector<wxString> menus_;
    std::vector<wxRect> menuRects_;
    std::vector<int> menuTextW_;  // measured label widths (cached: relayout runs on every resize)
    wxFont menuFont_;
    wxRect minRect_, maxRect_, closeRect_, titleRect_;
    wxString title_;
    WorkspaceTabs* tabs_;
    bool maximized_ = false, windowActive_ = true;
    std::optional<std::size_t> hoverMenu_;
    std::optional<Part> hoverButton_, pressedButton_;
};

// A panel between the frame and the title bar: Windows asks the window under the mouse what a
// point is, and passes the question down only while each answers "transparent". This one lets the
// title bar's caption points through to the frame, which reports them as its caption.
class CaptionPassPanel : public wxPanel {
public:
    CaptionPassPanel(wxWindow* parent, std::function<bool(wxPoint screen)> isCaption)
        : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL | wxCLIP_CHILDREN), isCaption_(std::move(isCaption)) {}
#ifdef __WXMSW__
    WXLRESULT MSWWindowProc(WXUINT msg, WXWPARAM wParam, WXLPARAM lParam) override;
#endif

private:
    std::function<bool(wxPoint)> isCaption_;
};

}  // namespace qc::ui
