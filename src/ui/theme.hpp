// Colours of the app chrome, derived from the system palette so light and dark themes both work.
#pragma once
#include <wx/colour.h>
#include <wx/settings.h>

namespace qc::ui::theme {

// `a` moved towards `b` by `t` (0 = a, 1 = b).
inline wxColour blend(const wxColour& a, const wxColour& b, double t) {
    const auto mix = [t](unsigned char x, unsigned char y) {
        return static_cast<unsigned char>(x + (y - x) * t + 0.5);
    };
    return {mix(a.Red(), b.Red()), mix(a.Green(), b.Green()), mix(a.Blue(), b.Blue())};
}

inline wxColour face() { return wxSystemSettings::GetColour(wxSYS_COLOUR_BTNFACE); }
inline wxColour window() { return wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOW); }
inline wxColour text() { return wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT); }
// The system selection colour: the Windows accent colour, the GTK theme's selection blue.
inline wxColour accent() { return wxSystemSettings::GetColour(wxSYS_COLOUR_HIGHLIGHT); }
// Hairlines between areas: a little text colour in the face colour.
inline wxColour border() { return blend(face(), text(), 0.16); }
// Secondary text (status lines, inactive tabs).
inline wxColour muted_text() { return blend(text(), face(), 0.38); }
// Unsaved changes (the Save button and the dot on a workspace tab).
inline wxColour unsaved() { return {245, 166, 35}; }
// Background of a hovered, unselected tab or button.
inline wxColour hover() { return blend(face(), text(), 0.07); }

}  // namespace qc::ui::theme
