// A Konsole-style terminal dock: a header (new tab, hide) above a tab strip of terminals. Each folder
// tab of the file manager owns one dock, so switching folder tabs switches terminal sets.
#pragma once
#include <wx/panel.h>

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "qc/session.hpp"

class wxAuiNotebook;
class wxAuiNotebookEvent;

namespace qc::ui {

class TerminalDock : public wxPanel {
public:
    explicit TerminalDock(wxWindow* parent);

    // Adds a terminal tab running `shell` (empty = system default) in `dir`, titled with `label`
    // (the shell's name) when given. False if it could not start.
    bool add_terminal(const std::filesystem::path& dir, const std::string& shell, const wxString& label = {},
                      const std::string& fontFace = {});
    int count() const;
    std::vector<qc::TerminalState> specs() const;  // what to start again to get these terminals back
    void focus_current();

    std::function<void()> onNewTab;      // header "+" button: the default shell
    std::function<void(wxPoint screen)> onShellMenu;  // header "v" button: pick a shell for a new tab
    std::function<void()> onHide;        // header "x" button
    std::function<void()> onEmpty;       // the last terminal ended or was closed
    std::function<void()> onToggleKey;   // F4 pressed while a console had the focus

private:
    void on_page_closed();
    wxAuiNotebook* tabs_;
    int serial_ = 0;
};

}  // namespace qc::ui
