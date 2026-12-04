// Widgets that own a callback which is running (a view, a terminal dock) must not be deleted from
// inside it: that frees the running closure and, on Windows, destroys a native control during its own
// notification. They are hidden at once and deleted once the handler has returned.
#pragma once
#include <wx/app.h>
#include <wx/weakref.h>
#include <wx/window.h>

namespace qc::ui {

inline void destroy_later(wxWindow* w) {
    if (!w) { return; }
    w->Hide();
    wxWeakRef<wxWindow> ref(w);  // the parent may delete it first
    wxTheApp->CallAfter([ref] { if (ref) { ref->Destroy(); } });
}

}  // namespace qc::ui
