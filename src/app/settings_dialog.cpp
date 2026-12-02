#include "settings_dialog.hpp"
#include <fstream>
#include "wx_all.hpp"

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/checklst.h>
#include <wx/choice.h>
#include <wx/clrpicker.h>
#include <wx/filedlg.h>
#include <wx/listctrl.h>
#include <wx/msgdlg.h>
#include <wx/notebook.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/textdlg.h>
#include <wx/treectrl.h>

#include "format.hpp"
#include "terminal_panel.hpp"
#include "qc/path_util.hpp"

namespace qc::app {
namespace fs = std::filesystem;

namespace {
const char* kColumnIds[] = {"name", "size", "type", "modified", "created", "attributes", "extension"};
const char* kColumnTitles[] = {"Name", "Size", "Type", "Modified", "Created", "Attributes", "Extension"};

wxChoice* make_choice(wxWindow* parent, std::initializer_list<const char*> items) {
    auto* c = new wxChoice(parent, wxID_ANY);
    for (const auto* i : items) { c->Append(wxGetTranslation(i)); }
    return c;
}

void add_row(wxFlexGridSizer* grid, wxWindow* parent, const wxString& label, wxWindow* w) {
    grid->Add(new wxStaticText(parent, wxID_ANY, label), 0, wxALIGN_CENTER_VERTICAL);
    grid->Add(w, 1, wxEXPAND);
}

const LayoutKind kLayouts[] = {LayoutKind::Single, LayoutKind::TwoVertical, LayoutKind::TwoHorizontal, LayoutKind::ThreeLeftBig,
                               LayoutKind::ThreeRightBig, LayoutKind::ThreeTopBig, LayoutKind::ThreeBottomBig, LayoutKind::Grid4};

// Captures one key combination.
class KeyCaptureDialog : public wxDialog {
public:
    KeyCaptureDialog(wxWindow* parent, const wxString& command)
        : wxDialog(parent, wxID_ANY, _("Press the new shortcut")) {
        auto* s = new wxBoxSizer(wxVERTICAL);
        s->Add(new wxStaticText(this, wxID_ANY, wxString::Format(_("Shortcut for \"%s\":"), command)), 0, wxALL, 12);
        label_ = new wxStaticText(this, wxID_ANY, _("(press a key combination)"));
        s->Add(label_, 0, wxLEFT | wxRIGHT, 12);
        auto* clear = new wxButton(this, wxID_ANY, _("Remove shortcut"));
        clear->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { accel_.clear(); cleared_ = true; EndModal(wxID_OK); });
        s->Add(clear, 0, wxALL, 12);
        s->Add(CreateStdDialogButtonSizer(wxCANCEL), 0, wxEXPAND | wxALL, 8);
        SetSizerAndFit(s);
        Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
            const auto a = ui::ShortcutMap::from_key_event(e);
            if (e.GetKeyCode() == WXK_ESCAPE) { EndModal(wxID_CANCEL); return; }
            if (!a.empty()) {
                accel_ = a;
                label_->SetLabel(ui::wx_from_utf8(a));
                EndModal(wxID_OK);
            }
        });
    }
    std::string accel() const { return accel_; }
    bool cleared() const { return cleared_; }

private:
    wxStaticText* label_;
    std::string accel_;
    bool cleared_ = false;
};
}  // namespace

SettingsDialog::SettingsDialog(wxWindow* parent, AppContext& app, ui::CommandRegistry& commands)
    : wxDialog(parent, wxID_ANY, _("Settings"), wxDefaultPosition, wxSize(720, 560), wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
      app_(app), commands_(commands), work_(app.settings) {
    auto* book = new wxNotebook(this, wxID_ANY);
    book->AddPage(general_page(book), _("General"));
    book->AddPage(appearance_page(book), _("Appearance"));
    book->AddPage(columns_page(book), _("Columns"));
    book->AddPage(terminal_page(book), _("Terminal"));
    book->AddPage(colors_page(book), _("Color rules"));
    book->AddPage(shortcuts_page(book), _("Shortcuts"));

    auto* io = new wxBoxSizer(wxHORIZONTAL);
    auto* exp = new wxButton(this, wxID_ANY, _("Export settings..."));
    auto* imp = new wxButton(this, wxID_ANY, _("Import settings..."));
    io->Add(exp, 0, wxRIGHT, 6);
    io->Add(imp);
    auto* top = new wxBoxSizer(wxVERTICAL);
    top->Add(book, 1, wxEXPAND | wxALL, 8);
    top->Add(io, 0, wxLEFT | wxRIGHT, 8);
    top->Add(CreateStdDialogButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxALL, 8);
    SetSizer(top);
    load_into_controls();

    exp->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        store_from_controls();
        wxFileDialog d(this, _("Export settings"), "", "quadcommander-settings.ini", "*.ini", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if (d.ShowModal() == wxID_OK) {
            if (auto ec = write_file_atomic(qc::from_utf8(ui::utf8_from_wx(d.GetPath())), serialize_settings(work_))) {
                wxMessageBox(ui::wx_from_utf8(ec.message()), _("Export failed"), wxOK | wxICON_ERROR, this);
            }
        }
    });
    imp->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        wxFileDialog d(this, _("Import settings"), "", "", "*.ini|*.ini|All files|*", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (d.ShowModal() != wxID_OK) { return; }
        const auto parsed = load_settings_file(qc::from_utf8(ui::utf8_from_wx(d.GetPath())));
        if (parsed.usedDefaults) {
            wxMessageBox(_("That file could not be read as settings."), _("Import"), wxOK | wxICON_WARNING, this);
            return;
        }
        work_ = parsed.settings;
        load_into_controls();
    });
    Bind(wxEVT_BUTTON, [this](wxCommandEvent& e) {
        store_from_controls();
        const auto conflicts = [&] {
            ui::ShortcutMap probe;
            probe.reset(commands_, work_.shortcuts);
            return probe.conflicts();
        }();
        if (!conflicts.empty()) {
            wxString names;
            for (const auto& [a, b] : conflicts) { names += ui::wx_from_utf8(a + " / " + b) + "\n"; }
            if (wxMessageBox(_("These commands share a shortcut:\n") + names + _("\nSave anyway?"), _("Shortcut conflict"), wxYES_NO | wxICON_WARNING, this) != wxYES) {
                return;
            }
        }
        app_.settings = work_;
        e.Skip();
    }, wxID_OK);
    CentreOnParent();
}

wxWindow* SettingsDialog::general_page(wxWindow* parent) {
    auto* p = new wxPanel(parent);
    auto* grid = new wxFlexGridSizer(2, 8, 10);
    grid->AddGrowableCol(1);
    layout_ = make_choice(p, {"Single", "2 side by side", "2 stacked", "3: big left", "3: big right", "3: big top", "3: big bottom", "4: grid"});
    startup_ = make_choice(p, {"Restore last session", "Start with the default layout", "Reopen last layout file"});
    add_row(grid, p, _("Default layout:"), layout_);
    add_row(grid, p, _("On startup:"), startup_);
    hidden_ = new wxCheckBox(p, wxID_ANY, _("Show hidden files"));
    remember_ = new wxCheckBox(p, wxID_ANY, _("Remember view settings per folder"));
    auto* s = new wxBoxSizer(wxVERTICAL);
    s->Add(grid, 0, wxEXPAND | wxALL, 12);
    s->Add(hidden_, 0, wxLEFT | wxBOTTOM, 12);
    s->Add(remember_, 0, wxLEFT | wxBOTTOM, 12);
    s->Add(new wxStaticText(p, wxID_ANY, _("Ask for confirmation before:")), 0, wxLEFT | wxTOP, 12);
    const wxString labels[] = {_("moving to the trash"), _("deleting permanently"), _("overwriting files"), _("closing a locked tab"), _("quitting with running operations")};
    for (int i = 0; i < 5; ++i) {
        confirm_[i] = new wxCheckBox(p, wxID_ANY, labels[i]);
        s->Add(confirm_[i], 0, wxLEFT | wxTOP, 12);
    }
    p->SetSizer(s);
    return p;
}

wxWindow* SettingsDialog::appearance_page(wxWindow* parent) {
    auto* p = new wxPanel(parent);
    auto* grid = new wxFlexGridSizer(2, 8, 10);
    grid->AddGrowableCol(1);
    theme_ = make_choice(p, {"Light", "Dark", "Follow system"});
    font_ = new wxSpinCtrl(p, wxID_ANY, "10", wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 6, 48, 10);
    verbosity_ = make_choice(p, {"Errors only", "Warnings", "Info", "Debug"});
    add_row(grid, p, _("Theme (restart may be needed):"), theme_);
    add_row(grid, p, _("Font size (points):"), font_);
    add_row(grid, p, _("Log verbosity:"), verbosity_);
    titleTabs_ = new wxCheckBox(p, wxID_ANY, _("Menus and workspace tabs in the title bar (Windows; applies after a restart)"));
    auto* s = new wxBoxSizer(wxVERTICAL);
    s->Add(grid, 0, wxEXPAND | wxALL, 12);
    s->Add(titleTabs_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 12);
    p->SetSizer(s);
    return p;
}

wxWindow* SettingsDialog::terminal_page(wxWindow* parent) {
    auto* p = new wxPanel(parent);
    auto* grid = new wxFlexGridSizer(2, 8, 10);
    grid->AddGrowableCol(1);
    // Every shell Windows Terminal knows, plus WSL distributions, by name; or any command line.
    shells_ = ui::TerminalPanel::available_shells();
    const wxString detected = ui::wx_from_utf8(ui::TerminalPanel::system_default_shell());
    terminalShellChoice_ = new wxChoice(p, wxID_ANY);
    terminalShellChoice_->Append(wxString::Format(_("System default (%s)"), detected));
    for (const auto& sh : shells_) { terminalShellChoice_->Append(ui::wx_from_utf8(sh.name)); }
    terminalShellChoice_->Append(_("Custom command"));
    terminalShell_ = new wxTextCtrl(p, wxID_ANY);
    terminalShell_->SetHint(_("e.g. wsl.exe -d Ubuntu, or a full path with arguments"));
    terminalShellChoice_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        const int sel = terminalShellChoice_->GetSelection();
        const bool custom = sel == static_cast<int>(shells_.size()) + 1;
        terminalShell_->Enable(custom);
        if (sel >= 1 && static_cast<std::size_t>(sel) <= shells_.size()) {
            terminalShell_->ChangeValue(ui::wx_from_utf8(shells_[static_cast<std::size_t>(sel) - 1].command));
        } else if (sel == 0) {
            terminalShell_->ChangeValue("");
        }
    });
    terminalFont_ = new wxTextCtrl(p, wxID_ANY);
    terminalFont_->SetHint(_("empty = automatic: the Windows Terminal profile's font, an installed Nerd Font, Cascadia Mono"));
    terminalDock_ = make_choice(p, {"Bottom of the pane", "Right side of the pane"});
    add_row(grid, p, _("Shell:"), terminalShellChoice_);
    add_row(grid, p, _("Command:"), terminalShell_);
    add_row(grid, p, _("Font:"), terminalFont_);
    add_row(grid, p, _("Opens at:"), terminalDock_);
    auto* s = new wxBoxSizer(wxVERTICAL);
    s->Add(grid, 0, wxEXPAND | wxALL, 12);
    auto* note = new wxStaticText(p, wxID_ANY,
        _("The terminal opens inside the pane it is started from (F4), one set per folder tab; Ctrl+Alt+T adds a "
          "terminal tab, and the arrow beside \"+ New tab\" opens one with any other shell. The system default is the "
          "default profile of Windows Terminal ($SHELL on Linux and macOS). The font is the profile's Windows Terminal "
          "font when installed; Ctrl+wheel changes its size. Select with the mouse; Ctrl+C copies a selection, "
          "Ctrl+V pastes, right-click copies or pastes."));
    note->Wrap(FromDIP(520));
    s->Add(note, 0, wxLEFT | wxRIGHT, 12);
    p->SetSizer(s);
    return p;
}

wxWindow* SettingsDialog::columns_page(wxWindow* parent) {
    auto* p = new wxPanel(parent);
    columnList_ = new wxCheckListBox(p, wxID_ANY);
    auto* up = new wxButton(p, wxID_ANY, _("Move up"));
    auto* down = new wxButton(p, wxID_ANY, _("Move down"));
    const auto move = [this](int delta) {
        const int sel = columnList_->GetSelection();
        const int to = sel + delta;
        if (sel < 1 || to < 1 || to >= static_cast<int>(work_.columns.size())) { return; }  // Name stays first
        for (std::size_t i = 0; i < work_.columns.size(); ++i) {
            work_.columns[i].visible = columnList_->IsChecked(static_cast<unsigned>(i));
        }
        std::swap(work_.columns[static_cast<std::size_t>(sel)], work_.columns[static_cast<std::size_t>(to)]);
        refresh_columns();
        columnList_->SetSelection(to);
    };
    up->Bind(wxEVT_BUTTON, [move](wxCommandEvent&) { move(-1); });
    down->Bind(wxEVT_BUTTON, [move](wxCommandEvent&) { move(1); });
    auto* buttons = new wxBoxSizer(wxVERTICAL);
    buttons->Add(up, 0, wxBOTTOM, 6);
    buttons->Add(down);
    auto* s = new wxBoxSizer(wxHORIZONTAL);
    s->Add(columnList_, 1, wxEXPAND | wxALL, 12);
    s->Add(buttons, 0, wxTOP | wxRIGHT, 12);
    p->SetSizer(s);
    return p;
}

void SettingsDialog::refresh_columns() {
    // Every known column appears; columns missing from the settings are appended hidden.
    for (std::size_t i = 0; i < std::size(kColumnIds); ++i) {
        if (std::ranges::none_of(work_.columns, [&](const auto& c) { return c.id == kColumnIds[i]; })) {
            work_.columns.push_back({kColumnIds[i], 100, false});
        }
    }
    columnList_->Clear();
    for (const auto& c : work_.columns) {
        wxString title = c.id;
        for (std::size_t i = 0; i < std::size(kColumnIds); ++i) {
            if (c.id == kColumnIds[i]) { title = wxGetTranslation(kColumnTitles[i]); }
        }
        const auto idx = columnList_->Append(title);
        columnList_->Check(idx, c.visible);
    }
}

wxWindow* SettingsDialog::colors_page(wxWindow* parent) {
    auto* p = new wxPanel(parent);
    ruleList_ = new wxListCtrl(p, wxID_ANY, wxDefaultPosition, wxSize(-1, 150), wxLC_REPORT | wxLC_SINGLE_SEL);
    ruleList_->AppendColumn(_("Rule"), wxLIST_FORMAT_LEFT, 200);
    ruleList_->AppendColumn(_("Matches"), wxLIST_FORMAT_LEFT, 300);
    ruleName_ = new wxTextCtrl(p, wxID_ANY);
    ruleExt_ = new wxTextCtrl(p, wxID_ANY);
    ruleType_ = make_choice(p, {"Any", "Folder", "File", "Symbolic link", "Hidden", "Read-only", "Executable"});
    useFg_ = new wxCheckBox(p, wxID_ANY, _("Text colour"));
    useBg_ = new wxCheckBox(p, wxID_ANY, _("Background colour"));
    fg_ = new wxColourPickerCtrl(p, wxID_ANY, *wxBLACK);
    bg_ = new wxColourPickerCtrl(p, wxID_ANY, *wxWHITE);
    auto* grid = new wxFlexGridSizer(2, 6, 8);
    grid->AddGrowableCol(1);
    add_row(grid, p, _("Name:"), ruleName_);
    add_row(grid, p, _("Extensions (comma separated):"), ruleExt_);
    add_row(grid, p, _("Type:"), ruleType_);
    grid->Add(useFg_);
    grid->Add(fg_);
    grid->Add(useBg_);
    grid->Add(bg_);
    auto* add = new wxButton(p, wxID_ANY, _("Add"));
    auto* remove = new wxButton(p, wxID_ANY, _("Remove"));
    auto* up = new wxButton(p, wxID_ANY, _("Up"));
    auto* down = new wxButton(p, wxID_ANY, _("Down"));
    auto* row = new wxBoxSizer(wxHORIZONTAL);
    for (auto* b : {add, remove, up, down}) { row->Add(b, 0, wxRIGHT, 6); }
    auto* s = new wxBoxSizer(wxVERTICAL);
    s->Add(new wxStaticText(p, wxID_ANY, _("Rules are checked in order; the first match wins.")), 0, wxALL, 8);
    s->Add(ruleList_, 0, wxEXPAND | wxLEFT | wxRIGHT, 8);
    s->Add(row, 0, wxALL, 8);
    s->Add(grid, 0, wxEXPAND | wxALL, 8);
    p->SetSizer(s);

    ruleList_->Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent& e) {
        commit_rule_editor();
        show_rule(e.GetIndex());
    });
    add->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        commit_rule_editor();
        ColorRule r;
        r.name = "New rule";
        work_.colorRules.push_back(r);
        refresh_rules();
        ruleList_->SetItemState(static_cast<long>(work_.colorRules.size()) - 1, wxLIST_STATE_SELECTED, wxLIST_STATE_SELECTED);
    });
    remove->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (editingRule_ >= 0) {
            work_.colorRules.erase(work_.colorRules.begin() + editingRule_);
            editingRule_ = -1;
            refresh_rules();
        }
    });
    const auto move = [this](int delta) {
        commit_rule_editor();
        const int from = editingRule_, to = editingRule_ + delta;
        if (from < 0 || to < 0 || to >= static_cast<int>(work_.colorRules.size())) { return; }
        std::swap(work_.colorRules[static_cast<std::size_t>(from)], work_.colorRules[static_cast<std::size_t>(to)]);
        editingRule_ = -1;
        refresh_rules();
        ruleList_->SetItemState(to, wxLIST_STATE_SELECTED, wxLIST_STATE_SELECTED);
    };
    up->Bind(wxEVT_BUTTON, [move](wxCommandEvent&) { move(-1); });
    down->Bind(wxEVT_BUTTON, [move](wxCommandEvent&) { move(1); });
    return p;
}

void SettingsDialog::refresh_rules() {
    ruleList_->DeleteAllItems();
    for (std::size_t i = 0; i < work_.colorRules.size(); ++i) {
        const auto& r = work_.colorRules[i];
        const auto idx = ruleList_->InsertItem(static_cast<long>(i), ui::wx_from_utf8(r.name));
        wxString what;
        for (const auto& e : r.extensions) { what += (what.empty() ? "" : ", ") + ui::wx_from_utf8(e); }
        ruleList_->SetItem(idx, 1, what.empty() ? _("(by type/attributes)") : what);
        if (r.fg) { ruleList_->SetItemTextColour(idx, wxColour(r.fg->r, r.fg->g, r.fg->b)); }
        if (r.bg) { ruleList_->SetItemBackgroundColour(idx, wxColour(r.bg->r, r.bg->g, r.bg->b)); }
    }
}

void SettingsDialog::show_rule(int index) {
    editingRule_ = index;
    if (index < 0 || index >= static_cast<int>(work_.colorRules.size())) { return; }
    const auto& r = work_.colorRules[static_cast<std::size_t>(index)];
    ruleName_->SetValue(ui::wx_from_utf8(r.name));
    wxString ext;
    for (const auto& e : r.extensions) { ext += (ext.empty() ? "" : ",") + ui::wx_from_utf8(e); }
    ruleExt_->SetValue(ext);
    ruleType_->SetSelection(static_cast<int>(r.type));
    useFg_->SetValue(r.fg.has_value());
    useBg_->SetValue(r.bg.has_value());
    if (r.fg) { fg_->SetColour(wxColour(r.fg->r, r.fg->g, r.fg->b)); }
    if (r.bg) { bg_->SetColour(wxColour(r.bg->r, r.bg->g, r.bg->b)); }
}

void SettingsDialog::commit_rule_editor() {
    if (editingRule_ < 0 || editingRule_ >= static_cast<int>(work_.colorRules.size())) { return; }
    auto& r = work_.colorRules[static_cast<std::size_t>(editingRule_)];
    r.name = ui::utf8_from_wx(ruleName_->GetValue());
    r.extensions.clear();
    std::string cur;
    for (char c : ui::utf8_from_wx(ruleExt_->GetValue()) + ",") {
        if (c == ',' || c == ' ' || c == ';') {
            if (!cur.empty()) {
                if (cur[0] == '.') { cur.erase(0, 1); }
                r.extensions.push_back(to_lower_ascii(cur));
            }
            cur.clear();
        } else {
            cur += c;
        }
    }
    r.type = static_cast<RuleType>(std::max(0, ruleType_->GetSelection()));
    const auto col = [](const wxColour& c) { return Color{c.Red(), c.Green(), c.Blue(), 255}; };
    r.fg = useFg_->GetValue() ? std::optional<Color>(col(fg_->GetColour())) : std::nullopt;
    r.bg = useBg_->GetValue() ? std::optional<Color>(col(bg_->GetColour())) : std::nullopt;
    refresh_rules();
    ruleList_->SetItemState(editingRule_, wxLIST_STATE_SELECTED, 0);
}

wxWindow* SettingsDialog::shortcuts_page(wxWindow* parent) {
    auto* p = new wxPanel(parent);
    shortcutList_ = new wxListView(p, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL);
    shortcutList_->AppendColumn(_("Command"), wxLIST_FORMAT_LEFT, 320);
    shortcutList_->AppendColumn(_("Shortcut"), wxLIST_FORMAT_LEFT, 160);
    shortcutList_->AppendColumn(_("Default"), wxLIST_FORMAT_LEFT, 140);
    auto* change = new wxButton(p, wxID_ANY, _("Change..."));
    auto* reset = new wxButton(p, wxID_ANY, _("Reset to default"));
    auto* resetAll = new wxButton(p, wxID_ANY, _("Reset all..."));
    auto* exportBtn = new wxButton(p, wxID_ANY, _("Export..."));
    auto* importBtn = new wxButton(p, wxID_ANY, _("Import..."));
    auto* row = new wxBoxSizer(wxHORIZONTAL);
    row->Add(change, 0, wxRIGHT, 6);
    row->Add(reset, 0, wxRIGHT, 6);
    row->Add(resetAll, 0, wxRIGHT, 18);
    row->Add(exportBtn, 0, wxRIGHT, 6);
    row->Add(importBtn);
    auto* s = new wxBoxSizer(wxVERTICAL);
    s->Add(shortcutList_, 1, wxEXPAND | wxALL, 8);
    s->Add(row, 0, wxLEFT | wxBOTTOM, 8);
    p->SetSizer(s);
    change->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { edit_shortcut(static_cast<int>(shortcutList_->GetFirstSelected())); });
    shortcutList_->Bind(wxEVT_LIST_ITEM_ACTIVATED, [this](wxListEvent& e) { edit_shortcut(e.GetIndex()); });
    reset->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        const int row = static_cast<int>(shortcutList_->GetFirstSelected());
        if (row >= 0) {
            work_.shortcuts.erase(shortcutIds_[static_cast<std::size_t>(row)]);
            refresh_shortcuts();
        }
    });
    resetAll->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (wxMessageBox(_("Reset every shortcut to its default?"), _("Reset all shortcuts"), wxYES_NO | wxICON_QUESTION, this) == wxYES) {
            work_.shortcuts.clear();
            refresh_shortcuts();
        }
    });
    exportBtn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { export_shortcuts(); });
    importBtn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { import_shortcuts(); });
    return p;
}

// A shortcut profile is a plain text file: one "command-id = accelerator" line per customized
// command (an empty accelerator means "no shortcut"); '#' starts a comment.
void SettingsDialog::export_shortcuts() {
    wxFileDialog dlg(this, _("Export shortcuts"), "", "quadcommander-shortcuts.txt", _("Shortcut profiles (*.txt)|*.txt"),
                     wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
    if (dlg.ShowModal() != wxID_OK) { return; }
    std::ofstream out(std::filesystem::path(dlg.GetPath().ToStdWstring()));
    out << "# Quad Commander shortcut profile: command = shortcut (only changes from the defaults)\n";
    for (const auto& [id, accel] : work_.shortcuts) { out << id << " = " << accel << "\n"; }
    if (!out) { wxMessageBox(_("The file could not be written."), _("Export shortcuts"), wxOK | wxICON_ERROR, this); }
}

void SettingsDialog::import_shortcuts() {
    wxFileDialog dlg(this, _("Import shortcuts"), "", "", _("Shortcut profiles (*.txt)|*.txt|All files|*"), wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dlg.ShowModal() != wxID_OK) { return; }
    std::ifstream in(std::filesystem::path(dlg.GetPath().ToStdWstring()));
    std::map<std::string, std::string> imported;
    const auto trim = [](std::string t) {
        const auto b = t.find_first_not_of(" \t\r");
        const auto e = t.find_last_not_of(" \t\r");
        return b == std::string::npos ? std::string() : t.substr(b, e - b + 1);
    };
    for (std::string line; std::getline(in, line);) {
        const auto eq = line.find('=');
        const auto id = trim(line.substr(0, eq));
        if (eq == std::string::npos || id.empty() || id[0] == '#' || !commands_.find(id)) { continue; }  // unknown commands are skipped
        imported[id] = ui::ShortcutMap::normalize(trim(line.substr(eq + 1)));
    }
    if (imported.empty()) {
        wxMessageBox(_("No shortcuts were found in that file."), _("Import shortcuts"), wxOK | wxICON_INFORMATION, this);
        return;
    }
    work_.shortcuts = std::move(imported);  // a profile replaces the customizations; the dialog's own conflict check runs on Save
    refresh_shortcuts();
}

void SettingsDialog::refresh_shortcuts() {
    shortcutList_->DeleteAllItems();
    shortcutIds_.clear();
    ui::ShortcutMap probe;
    probe.reset(commands_, work_.shortcuts);
    for (const auto& id : commands_.ids()) {
        wxString label = commands_.find(id)->label;
        label.Replace("&", "");
        const auto idx = shortcutList_->InsertItem(static_cast<long>(shortcutIds_.size()), label);
        shortcutList_->SetItem(idx, 1, ui::wx_from_utf8(probe.shortcut_of(id)));
        shortcutList_->SetItem(idx, 2, ui::wx_from_utf8(commands_.find(id)->defaultShortcut));
        if (work_.shortcuts.count(id)) { shortcutList_->SetItemFont(idx, shortcutList_->GetFont().Bold()); }  // customized
        shortcutIds_.push_back(id);
    }
}

void SettingsDialog::edit_shortcut(int row) {
    if (row < 0) { return; }
    const auto& id = shortcutIds_[static_cast<std::size_t>(row)];
    wxString label = commands_.find(id)->label;
    label.Replace("&", "");
    KeyCaptureDialog dlg(this, label);
    if (dlg.ShowModal() != wxID_OK) { return; }
    const auto accel = dlg.accel();
    ui::ShortcutMap probe;
    probe.reset(commands_, work_.shortcuts);
    if (!accel.empty()) {
        if (const auto* other = probe.command_for(accel); other && *other != id) {
            wxString otherLabel = commands_.find(*other)->label;
            otherLabel.Replace("&", "");
            if (wxMessageBox(wxString::Format(_("%s is already used by \"%s\". Reassign it?"), ui::wx_from_utf8(accel), otherLabel),
                             _("Shortcut conflict"), wxYES_NO | wxICON_QUESTION, this) != wxYES) {
                return;
            }
            work_.shortcuts[*other] = "";  // unassign the previous owner
        }
    }
    work_.shortcuts[id] = accel;
    refresh_shortcuts();
}

void SettingsDialog::load_into_controls() {
    for (std::size_t i = 0; i < std::size(kLayouts); ++i) {
        if (kLayouts[i] == work_.defaultLayout) { layout_->SetSelection(static_cast<int>(i)); }
    }
    startup_->SetSelection(static_cast<int>(work_.startup));
    hidden_->SetValue(work_.general.showHidden);
    remember_->SetValue(work_.general.rememberFolderViews);
    const bool vals[] = {work_.confirm.deleteToTrash, work_.confirm.deletePermanent, work_.confirm.overwrite, work_.confirm.closeLockedTab,
                         work_.confirm.exitWithRunningOperations};
    for (int i = 0; i < 5; ++i) { confirm_[i]->SetValue(vals[i]); }
    theme_->SetSelection(static_cast<int>(work_.theme));
    font_->SetValue(work_.fontSize);
    titleTabs_->SetValue(work_.titleBarTabs);
    terminalShell_->ChangeValue(ui::wx_from_utf8(work_.terminal.shell));
    {
        int sel = static_cast<int>(shells_.size()) + 1;  // custom unless it is empty or a known shell
        if (work_.terminal.shell.empty()) {
            sel = 0;
        } else if (const auto* known = find_shell_profile(shells_, work_.terminal.shell)) {
            sel = static_cast<int>(known - shells_.data()) + 1;
        }
        terminalShellChoice_->SetSelection(sel);
        terminalShell_->Enable(sel == static_cast<int>(shells_.size()) + 1);
    }
    terminalDock_->SetSelection(work_.terminal.dockRight ? 1 : 0);
    terminalFont_->ChangeValue(ui::wx_from_utf8(work_.terminal.fontFace));
    verbosity_->SetSelection(static_cast<int>(work_.logVerbosity));
    refresh_columns();
    refresh_rules();
    refresh_shortcuts();
}

void SettingsDialog::store_from_controls() {
    commit_rule_editor();
    work_.defaultLayout = kLayouts[static_cast<std::size_t>(std::max(0, layout_->GetSelection()))];
    work_.startup = static_cast<StartupBehavior>(std::max(0, startup_->GetSelection()));
    work_.general.showHidden = hidden_->GetValue();
    work_.general.rememberFolderViews = remember_->GetValue();
    work_.confirm.deleteToTrash = confirm_[0]->GetValue();
    work_.confirm.deletePermanent = confirm_[1]->GetValue();
    work_.confirm.overwrite = confirm_[2]->GetValue();
    work_.confirm.closeLockedTab = confirm_[3]->GetValue();
    work_.confirm.exitWithRunningOperations = confirm_[4]->GetValue();
    work_.theme = static_cast<Theme>(std::max(0, theme_->GetSelection()));
    work_.fontSize = font_->GetValue();
    work_.titleBarTabs = titleTabs_->GetValue();
    work_.terminal.shell = ui::utf8_from_wx(terminalShell_->GetValue().Trim().Trim(false));
    work_.terminal.dockRight = terminalDock_->GetSelection() == 1;
    work_.terminal.fontFace = ui::utf8_from_wx(terminalFont_->GetValue().Trim().Trim(false));
    work_.logVerbosity = static_cast<LogLevel>(std::max(0, verbosity_->GetSelection()));
    for (std::size_t i = 0; i < work_.columns.size(); ++i) {
        work_.columns[i].visible = columnList_->IsChecked(static_cast<unsigned>(i));
    }
    work_.columns.front().visible = true;
}

// ---- saved workspaces ---------------------------------------------------------------------

WorkspacesDialog::WorkspacesDialog(wxWindow* parent, WorkspaceStore& store, std::function<void(const std::string&)> onLoad,
                             std::function<void(const std::string&, const std::string&)> onRenamed)
    : wxDialog(parent, wxID_ANY, _("Workspaces"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
      store_(store), onLoad_(std::move(onLoad)), onRenamed_(std::move(onRenamed)) {
    list_ = new wxListBox(this, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(360, 300)));
    const auto button = [&](const wxString& label) { return new wxButton(this, wxID_ANY, label); };
    auto* load = button(_("Load"));
    auto* rename = button(_("Rename..."));
    auto* remove = button(_("Delete"));
    auto* startup = button(_("Use at startup"));
    auto* last = button(_("Start from last session"));
    auto* exp = button(_("Export..."));
    auto* imp = button(_("Import..."));
    auto* col = new wxBoxSizer(wxVERTICAL);
    for (auto* b : {load, rename, remove, startup, last, exp, imp}) {
        b->SetMinSize(wxSize(FromDIP(190), -1));  // one common width keeps the column tidy
        col->Add(b, 0, wxEXPAND | wxBOTTOM, FromDIP(6));
    }
    auto* mid = new wxBoxSizer(wxHORIZONTAL);
    mid->Add(list_, 1, wxEXPAND | wxALL, FromDIP(10));
    mid->Add(col, 0, wxTOP | wxRIGHT | wxBOTTOM, FromDIP(10));
    auto* intro = new wxStaticText(this, wxID_ANY, _("A workspace keeps the layout, panes, tabs, folders and view settings. Double-click one to open it."));
    intro->Wrap(FromDIP(540));
    auto* top = new wxBoxSizer(wxVERTICAL);
    top->Add(intro, 0, wxLEFT | wxRIGHT | wxTOP, FromDIP(10));
    top->Add(mid, 1, wxEXPAND);
    top->Add(CreateStdDialogButtonSizer(wxCLOSE), 0, wxEXPAND | wxALL, FromDIP(10));
    SetSizerAndFit(top);
    SetMinSize(GetSize());  // never smaller than what fits
    SetEscapeId(wxID_CLOSE);
    rebuild();

    load->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (const auto n = selected()) { onLoad_(*n); EndModal(wxID_OK); }
    });
    list_->Bind(wxEVT_LISTBOX_DCLICK, [this](wxCommandEvent&) {
        if (const auto n = selected()) { onLoad_(*n); EndModal(wxID_OK); }
    });
    rename->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        const auto n = selected();
        if (!n) { return; }
        wxTextEntryDialog d(this, _("New name:"), _("Rename workspace"), ui::wx_from_utf8(*n));
        if (d.ShowModal() != wxID_OK) { return; }
        const auto to = WorkspaceStore::sanitize(ui::utf8_from_wx(d.GetValue()));
        if (auto ec = store_.rename(*n, to)) {
            wxMessageBox(ec == std::errc::file_exists ? _("A workspace with that name already exists.") : ui::wx_from_utf8(ec.message()),
                         _("Rename"), wxOK | wxICON_WARNING, this);
        } else if (onRenamed_) {
            onRenamed_(*n, to);
        }
        rebuild();
    });
    remove->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        const auto n = selected();
        if (n && wxMessageBox(wxString::Format(_("Delete workspace \"%s\"?"), ui::wx_from_utf8(*n)), _("Delete"), wxYES_NO | wxICON_QUESTION, this) == wxYES) {
            store_.remove(*n);
            rebuild();
        }
    });
    startup->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { if (const auto n = selected()) { store_.set_startup(*n); rebuild(); } });
    last->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { store_.set_startup(std::nullopt); rebuild(); });
    exp->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        const auto n = selected();
        if (!n) { return; }
        wxFileDialog d(this, _("Export workspace"), "", ui::wx_from_utf8(*n + ".qcl"), "*.qcl", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if (d.ShowModal() == wxID_OK) {
            if (auto ec = store_.export_to(*n, qc::from_utf8(ui::utf8_from_wx(d.GetPath())))) {
                wxMessageBox(ui::wx_from_utf8(ec.message()), _("Export failed"), wxOK | wxICON_ERROR, this);
            }
        }
    });
    imp->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        wxFileDialog d(this, _("Import workspace"), "", "", "*.qcl|*.qcl|All files|*", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (d.ShowModal() != wxID_OK) { return; }
        const auto file = qc::from_utf8(ui::utf8_from_wx(d.GetPath()));
        const auto result = store_.import_from(file, qc::to_utf8(file.stem()));
        if (!result) { wxMessageBox(ui::wx_from_utf8(result.error()), _("Import failed"), wxOK | wxICON_WARNING, this); }
        rebuild();
    });
    CentreOnParent();
}

void WorkspacesDialog::rebuild() {
    names_ = store_.list();
    list_->Clear();
    const auto active = store_.active();
    const auto startup = store_.startup();
    for (const auto& n : names_) {
        wxString label = ui::wx_from_utf8(n);
        if (active && *active == n) { label += _("   (active)"); }
        if (startup && *startup == n) { label += _("   (opens at startup)"); }
        list_->Append(label);
    }
}

std::optional<std::string> WorkspacesDialog::selected() const {
    const int i = list_->GetSelection();
    return i >= 0 && static_cast<std::size_t>(i) < names_.size() ? std::optional<std::string>(names_[static_cast<std::size_t>(i)]) : std::nullopt;
}

// ---- favorites manager --------------------------------------------------------------------

FavoritesDialog::FavoritesDialog(wxWindow* parent, Favorites& fav)
    : wxDialog(parent, wxID_ANY, _("Manage favorites"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
      fav_(fav) {
    tree_ = new wxTreeCtrl(this, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(380, 320)), wxTR_HAS_BUTTONS | wxTR_SINGLE | wxTR_HIDE_ROOT);
    auto* folder = new wxButton(this, wxID_ANY, _("New folder"));
    auto* rename = new wxButton(this, wxID_ANY, _("Rename"));
    auto* remove = new wxButton(this, wxID_ANY, _("Remove"));
    auto* up = new wxButton(this, wxID_ANY, _("Up"));
    auto* down = new wxButton(this, wxID_ANY, _("Down"));
    auto* col = new wxBoxSizer(wxVERTICAL);
    for (auto* b : {folder, rename, remove, up, down}) {
        b->SetMinSize(wxSize(FromDIP(120), -1));
        col->Add(b, 0, wxEXPAND | wxBOTTOM, FromDIP(6));
    }
    auto* mid = new wxBoxSizer(wxHORIZONTAL);
    mid->Add(tree_, 1, wxEXPAND | wxALL, FromDIP(10));
    mid->Add(col, 0, wxTOP | wxRIGHT, FromDIP(10));
    auto* top = new wxBoxSizer(wxVERTICAL);
    top->Add(mid, 1, wxEXPAND);
    top->Add(CreateStdDialogButtonSizer(wxOK), 0, wxEXPAND | wxALL, FromDIP(10));
    SetSizerAndFit(top);
    SetMinSize(GetSize());
    rebuild();
    const auto sel = [this]() -> std::optional<NodePath> {
        const auto id = tree_->GetSelection();
        return id.IsOk() ? std::optional<NodePath>(path_of(id)) : std::nullopt;
    };
    folder->Bind(wxEVT_BUTTON, [this, sel](wxCommandEvent&) {
        wxTextEntryDialog d(this, _("Folder name:"), _("New folder"));
        if (d.ShowModal() != wxID_OK) { return; }
        NodePath parent;
        if (const auto s = sel(); s && fav_.find(*s) && fav_.find(*s)->kind == FavNode::Kind::Folder) { parent = *s; }
        fav_.add_folder(parent, ui::utf8_from_wx(d.GetValue()));
        rebuild();
    });
    rename->Bind(wxEVT_BUTTON, [this, sel](wxCommandEvent&) {
        if (const auto s = sel()) {
            wxTextEntryDialog d(this, _("Name:"), _("Rename"), ui::wx_from_utf8(fav_.find(*s)->name));
            if (d.ShowModal() == wxID_OK) { fav_.rename(*s, ui::utf8_from_wx(d.GetValue())); rebuild(); }
        }
    });
    remove->Bind(wxEVT_BUTTON, [this, sel](wxCommandEvent&) { if (const auto s = sel()) { fav_.remove(*s); rebuild(); } });
    const auto shift = [this, sel](int d) {
        if (const auto s = sel(); s && !s->empty()) {
            const auto idx = static_cast<long>(s->back()) + d;
            if (idx >= 0) { fav_.reorder(*s, static_cast<std::size_t>(idx)); rebuild(); }
        }
    };
    up->Bind(wxEVT_BUTTON, [shift](wxCommandEvent&) { shift(-1); });
    down->Bind(wxEVT_BUTTON, [shift](wxCommandEvent&) { shift(1); });
    CentreOnParent();
}

namespace {
struct NodeData : wxTreeItemData {
    explicit NodeData(NodePath p) : path(std::move(p)) {}
    NodePath path;
};
}  // namespace

void FavoritesDialog::rebuild() {
    tree_->DeleteAllItems();
    const auto root = tree_->AddRoot("root");
    std::function<void(const FavNode&, const wxTreeItemId&, NodePath)> fill = [&](const FavNode& n, const wxTreeItemId& parent, NodePath at) {
        for (std::size_t i = 0; i < n.children.size(); ++i) {
            auto p = at;
            p.push_back(i);
            const auto& c = n.children[i];
            const auto id = tree_->AppendItem(parent, ui::wx_from_utf8(c.name + (c.kind == FavNode::Kind::Item ? "  -  " + c.path : "")), -1, -1, new NodeData(p));
            if (c.kind == FavNode::Kind::Folder) { fill(c, id, p); }
        }
    };
    fill(fav_.root(), root, {});
    tree_->ExpandAll();
}

NodePath FavoritesDialog::path_of(const wxTreeItemId& id) const {
    auto* d = dynamic_cast<NodeData*>(tree_->GetItemData(id));
    return d ? d->path : NodePath{};
}

}  // namespace qc::app
