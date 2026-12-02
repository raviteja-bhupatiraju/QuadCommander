// Keyboard shortcut reference (F1): commands grouped by area, laid out in columns, filterable.
#pragma once
#include <wx/dialog.h>

#include <vector>

class wxScrolledWindow;
class wxTextCtrl;

namespace qc::ui {

struct ShortcutEntry {
    wxString label;
    wxString keys;
};
struct ShortcutGroup {
    wxString title;
    std::vector<ShortcutEntry> entries;
};

class ShortcutsDialog : public wxDialog {
public:
    ShortcutsDialog(wxWindow* parent, std::vector<ShortcutGroup> groups);

private:
    void rebuild();
    std::vector<ShortcutGroup> groups_;
    wxTextCtrl* search_;
    wxScrolledWindow* body_;
};

}  // namespace qc::ui
