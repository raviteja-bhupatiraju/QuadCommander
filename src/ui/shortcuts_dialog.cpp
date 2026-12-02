#include "shortcuts_dialog.hpp"

#include <wx/button.h>
#include <wx/display.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <algorithm>

#include "theme.hpp"

namespace qc::ui {
namespace {

constexpr int kColumns = 3;

// Groups whose label or keys contain `needle` (case-insensitive); empty groups are dropped.
std::vector<ShortcutGroup> matching(const std::vector<ShortcutGroup>& groups, const wxString& needle) {
    const wxString n = needle.Lower();
    std::vector<ShortcutGroup> out;
    for (const auto& g : groups) {
        ShortcutGroup kept{g.title, {}};
        for (const auto& e : g.entries) {
            if (n.empty() || e.label.Lower().Contains(n) || e.keys.Lower().Contains(n) || g.title.Lower().Contains(n)) {
                kept.entries.push_back(e);
            }
        }
        if (!kept.entries.empty()) {
            out.push_back(std::move(kept));
        }
    }
    return out;
}

// Splits groups, in order, into at most `cols` columns of roughly equal height (a heading counts
// as two rows). Reading order stays top to bottom, then left to right.
std::vector<std::vector<const ShortcutGroup*>> into_columns(const std::vector<ShortcutGroup>& groups, int cols) {
    std::size_t total = 0;
    for (const auto& g : groups) {
        total += g.entries.size() + 2;
    }
    const std::size_t target = (total + cols - 1) / static_cast<std::size_t>(cols);
    std::vector<std::vector<const ShortcutGroup*>> out(1);
    std::size_t rows = 0;
    for (const auto& g : groups) {
        const auto h = g.entries.size() + 2;
        // Start a new column when this group would overshoot by more than half of itself.
        if (!out.back().empty() && rows + h / 2 > target && static_cast<int>(out.size()) < cols) {
            out.emplace_back();
            rows = 0;
        }
        out.back().push_back(&g);
        rows += h;
    }
    return out;
}

}  // namespace

ShortcutsDialog::ShortcutsDialog(wxWindow* parent, std::vector<ShortcutGroup> groups)
    : wxDialog(parent, wxID_ANY, _("Keyboard shortcuts"), wxDefaultPosition, wxDefaultSize,
               wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
      groups_(std::move(groups)) {
    search_ = new wxTextCtrl(this, wxID_ANY);
    search_->SetHint(_("Find a command or key"));
    body_ = new wxScrolledWindow(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL);
    body_->SetScrollRate(0, FromDIP(12));
    body_->SetBackgroundColour(theme::window());

    auto* note = new wxStaticText(this, wxID_ANY, _("Every shortcut can be changed in Settings > Shortcuts."));
    note->SetForegroundColour(theme::muted_text());
    auto* bottom = new wxBoxSizer(wxHORIZONTAL);
    bottom->Add(note, 1, wxALIGN_CENTER_VERTICAL);
    bottom->Add(new wxButton(this, wxID_CLOSE), 0);
    SetEscapeId(wxID_CLOSE);
    SetAffirmativeId(wxID_CLOSE);

    auto* top = new wxBoxSizer(wxVERTICAL);
    top->Add(search_, 0, wxEXPAND | wxALL, FromDIP(10));
    top->Add(body_, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(10));
    top->Add(bottom, 0, wxEXPAND | wxALL, FromDIP(10));
    SetSizer(top);

    search_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { rebuild(); });
    rebuild();

    // Size to the full content, within 90% of the screen; the body scrolls beyond that.
    const wxRect screen = wxDisplay(wxDisplay::GetFromWindow(parent ? parent : this)).GetClientArea();
    const wxSize want = GetBestSize();
    SetSize(std::min(want.x, screen.width * 9 / 10), std::min(want.y, screen.height * 9 / 10));
    CentreOnParent();
    search_->SetFocus();
}

void ShortcutsDialog::rebuild() {
    body_->Freeze();
    body_->DestroyChildren();
    const auto shown = matching(groups_, search_->GetValue());
    auto* row = new wxBoxSizer(wxHORIZONTAL);
    if (shown.empty()) {
        auto* none = new wxStaticText(body_, wxID_ANY, _("No matching commands."));
        none->SetForegroundColour(theme::muted_text());
        row->Add(none, 0, wxALL, FromDIP(12));
    }
    const wxFont headFont = body_->GetFont().Bold();
    const wxFont keyFont = body_->GetFont().Bold();
    for (const auto& column : into_columns(shown, kColumns)) {
        auto* col = new wxBoxSizer(wxVERTICAL);
        for (const auto* g : column) {
            auto* head = new wxStaticText(body_, wxID_ANY, g->title);
            head->SetFont(headFont);
            head->SetForegroundColour(theme::accent());
            col->Add(head, 0, wxTOP | wxBOTTOM, FromDIP(4));
            auto* grid = new wxFlexGridSizer(2, FromDIP(4), FromDIP(18));
            grid->AddGrowableCol(0, 1);
            for (const auto& e : g->entries) {
                grid->Add(new wxStaticText(body_, wxID_ANY, e.label), 0, wxALIGN_CENTER_VERTICAL);
                auto* keys = new wxStaticText(body_, wxID_ANY, e.keys);
                keys->SetFont(keyFont);
                keys->SetForegroundColour(theme::blend(theme::text(), theme::window(), 0.2));
                grid->Add(keys, 0, wxALIGN_CENTER_VERTICAL | wxALIGN_RIGHT);
            }
            col->Add(grid, 0, wxEXPAND | wxBOTTOM, FromDIP(14));
        }
        row->Add(col, 1, wxALL, FromDIP(12));
    }
    body_->SetSizer(row, true);
    body_->FitInside();
    body_->SetVirtualSize(row->GetMinSize());
    body_->SetMinSize(wxSize(row->GetMinSize().x, std::min(row->GetMinSize().y, FromDIP(640))));
    body_->Thaw();
    body_->Layout();
}

}  // namespace qc::ui
