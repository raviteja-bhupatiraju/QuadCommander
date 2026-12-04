// Tabs of the open workspaces: one per open setup, a dot on the ones with
// unsaved changes, a close cross on the active and the hovered tab, and a "+" to open another.
// Small enough for the toolbar or the window's title bar; in the title bar the empty parts are
// left to the system so the window can still be dragged by them (see is_interactive).
#pragma once
#include <wx/control.h>

#include <functional>
#include <optional>
#include <vector>

namespace qc::ui {

class WorkspaceTabs : public wxControl {
public:
    struct Item {
        wxString label;
        wxString tooltip;
        bool dirty = false;
        mutable int textWidth = -1;  // measured label width; reset with the font (measuring is slow, layout runs on every resize)
    };

    explicit WorkspaceTabs(wxWindow* parent);

    void set_items(std::vector<Item> items, std::size_t active);
    std::size_t count() const noexcept { return items_.size(); }
    // Whether a tab or a button is at `client` (else that spot belongs to the window caption).
    bool is_interactive(wxPoint client) const;
    // Room for every tab at its natural width plus the "+" button.
    int natural_width() const;

    std::function<void(std::size_t)> onSelect;
    std::function<void(std::size_t)> onClose;
    std::function<void(wxPoint screen)> onAdd;                   // the "+" button
    std::function<void(std::size_t, wxPoint screen)> onMenu;     // right-click on a tab
    std::function<void(std::size_t from, std::size_t to)> onMove;  // a tab was dragged to another place

#ifdef __WXMSW__
    // In the title bar the empty parts belong to the window caption.
    WXLRESULT MSWWindowProc(WXUINT msg, WXWPARAM wParam, WXLPARAM lParam) override;
#endif

protected:
    wxSize DoGetBestClientSize() const override;

private:
    struct Slot {
        wxRect tab, close;
    };
    void layout();
    std::optional<std::size_t> tab_at(wxPoint p) const;
    void paint();
    int tab_height() const;
    int natural_tab_width(const Item& item) const;

    std::vector<Item> items_;
    std::size_t active_ = 0;
    std::vector<Slot> slots_;
    wxRect plus_;
    std::optional<std::size_t> hover_;
    bool hoverClose_ = false, hoverPlus_ = false;
    std::optional<std::size_t> pressed_;  // a tab under a pressed button (drag to reorder)
};

}  // namespace qc::ui
