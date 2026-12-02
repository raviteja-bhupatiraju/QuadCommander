// Drag-and-drop policy shared by every drop target (like Q-Dir): a drop COPIES by default;
// holding Shift MOVES. The platform's own default (move within a drive) is deliberately ignored.
#pragma once
#include <wx/dnd.h>
#include <wx/utils.h>

namespace qc::ui {

inline bool drop_is_move() { return wxGetKeyState(WXK_SHIFT); }

// The effect to show on the cursor while hovering a valid target.
inline wxDragResult drop_effect(wxDragResult platformDefault) {
    if (platformDefault == wxDragNone) {
        return wxDragNone;
    }
    return drop_is_move() ? wxDragMove : wxDragCopy;
}

}  // namespace qc::ui
