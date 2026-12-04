#include "terminal_dock.hpp"

#include <wx/aui/auibook.h>
#include <wx/aui/tabart.h>

#include "format.hpp"
#include "icons.hpp"
#include "sash_grab.hpp"
#include "qc/path_util.hpp"
#include "tab_art.hpp"
#include "terminal_panel.hpp"
#include "wx_all.hpp"

namespace qc::ui {

TerminalDock::TerminalDock(wxWindow* parent) : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL | wxCLIP_CHILDREN) {
    auto* header = new wxPanel(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL | wxCLIP_CHILDREN);
    auto* title = new wxStaticText(header, wxID_ANY, _("Terminal"));
    auto* add = new wxButton(header, wxID_ANY, _("+ New tab"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT | wxBORDER_NONE);
    auto* pick = new wxBitmapButton(header, wxID_ANY, icon_bundle("chevron-down", icon_ink()), wxDefaultPosition, wxDefaultSize,
                                    wxBU_EXACTFIT | wxBORDER_NONE);
    pick->SetToolTip(_("New tab with another shell: PowerShell, Command Prompt, a WSL distribution, ..."));
    auto* hide = new wxButton(header, wxID_ANY, wxString::FromUTF8("\xC3\x97"), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT | wxBORDER_NONE);
    add->SetToolTip(_("Open another terminal in this folder tab (Ctrl+Alt+T)"));
    hide->SetToolTip(_("Hide the terminal (F4); shells keep running"));
    auto* hs = new wxBoxSizer(wxHORIZONTAL);
    hs->Add(title, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
    hs->AddStretchSpacer(1);
    hs->Add(add, 0, wxEXPAND);
    hs->Add(pick, 0, wxEXPAND | wxRIGHT, FromDIP(6));
    hs->Add(hide, 0, wxEXPAND);
    header->SetSizer(hs);

    tabs_ = new wxAuiNotebook(this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                              wxAUI_NB_TOP | wxAUI_NB_TAB_MOVE | wxAUI_NB_CLOSE_ON_ALL_TABS | wxAUI_NB_SCROLL_BUTTONS |
                                  wxAUI_NB_MIDDLE_CLICK_CLOSE);  // like the folder tabs
    tabs_->SetArtProvider(new FlatTabArt([this] { return TerminalPanel::console_has_keyboard() && IsDescendant(wxWindow::FindFocus()); }));
    auto* sizer = new wxBoxSizer(wxVERTICAL);
    sizer->AddSpacer(FromDIP(3));  // gutter: grab zone for the divider between the panes and the terminal
    sizer->Add(header, 0, wxEXPAND);
    sizer->Add(tabs_, 1, wxEXPAND);
    SetSizer(sizer);

    forward_sash_events(this);
    add->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { if (onNewTab) { onNewTab(); } });
    pick->Bind(wxEVT_BUTTON, [this, pick](wxCommandEvent&) {
        if (onShellMenu) { onShellMenu(pick->ClientToScreen(wxPoint(0, pick->GetSize().y))); }
    });
    hide->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { if (onHide) { onHide(); } });
    tabs_->Bind(wxEVT_AUINOTEBOOK_PAGE_CHANGED, [this](wxAuiNotebookEvent& e) { e.Skip(); focus_current(); });
    tabs_->Bind(wxEVT_AUINOTEBOOK_PAGE_CLOSE, [this](wxAuiNotebookEvent& e) {
        e.Skip();  // the page (and its console process) is destroyed after this handler
        CallAfter([this] { on_page_closed(); });
    });
}

bool TerminalDock::add_terminal(const std::filesystem::path& dir, const std::string& shell, const wxString& label,
                                const std::string& fontFace) {
    auto* term = new TerminalPanel(tabs_);
    term->set_label(label);
    term->onToggleKey = [this] { if (onToggleKey) { onToggleKey(); } };
    term->onExited = [this, term] {
        // The shell ended on its own (e.g. "exit"): close its tab, like Konsole does.
        const int idx = tabs_->GetPageIndex(term);
        if (idx >= 0) { tabs_->DeletePage(static_cast<std::size_t>(idx)); on_page_closed(); }
    };
    std::string name = qc::to_utf8(dir.filename());
    if (name.empty()) { name = qc::to_utf8(dir); }
    const wxString title = (label.empty() ? wxString() : label + wxString::FromUTF8(" \xC2\xB7 ")) + wx_from_utf8(name);
    const wxString suffix = wxString::Format(" #%d", ++serial_);
    // The program's own window title (the shell's prompt sets one) names the tab once it has one.
    term->onTitle = [this, term, title, suffix](const std::string& programTitle) {
        const int idx = tabs_->GetPageIndex(term);
        if (idx >= 0) { tabs_->SetPageText(static_cast<std::size_t>(idx), (programTitle.empty() ? title : wx_from_utf8(programTitle).Left(32)) + suffix); }
    };
    tabs_->AddPage(term, title + suffix, true, icon_bundle("terminal", icon_ink()));
    // Give the page its real size before the console is put into it.
    Layout();
    tabs_->SendSizeEvent();
    if (!term->start(dir, shell, fontFace)) {
        tabs_->DeletePage(static_cast<std::size_t>(tabs_->GetPageIndex(term)));
        return false;
    }
    focus_current();
    return true;
}

int TerminalDock::count() const { return static_cast<int>(tabs_->GetPageCount()); }

std::vector<qc::TerminalState> TerminalDock::specs() const {
    std::vector<qc::TerminalState> out;
    for (std::size_t i = 0; i < tabs_->GetPageCount(); ++i) {
        if (const auto* t = dynamic_cast<const TerminalPanel*>(tabs_->GetPage(i))) {
            out.push_back({t->launch_command(), utf8_from_wx(t->label())});
        }
    }
    return out;
}

void TerminalDock::focus_current() {
    const int sel = tabs_->GetSelection();
    if (sel >= 0) {
        if (auto* t = dynamic_cast<TerminalPanel*>(tabs_->GetPage(static_cast<std::size_t>(sel)))) {
            t->refresh();  // a console coming back from a hidden tab does not always repaint by itself
            t->focus_terminal();
        }
    }
}

void TerminalDock::on_page_closed() {
    if (count() == 0 && onEmpty) { onEmpty(); }
}

}  // namespace qc::ui
