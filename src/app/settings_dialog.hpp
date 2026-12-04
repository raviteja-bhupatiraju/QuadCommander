#pragma once
#include <wx/dialog.h>
#include <wx/treebase.h>

#include "app_context.hpp"
#include "commands.hpp"
#include "qc/workspace_store.hpp"
#include "qc/platform/terminal_profiles.hpp"

class wxListCtrl;
class wxListView;
class wxCheckListBox;
class wxChoice;
class wxCheckBox;
class wxSpinCtrl;
class wxTextCtrl;
class wxColourPickerCtrl;
class wxTreeCtrl;
class wxListBox;

namespace qc::app {

class SettingsDialog : public wxDialog {
public:
    SettingsDialog(wxWindow* parent, AppContext& app, ui::CommandRegistry& commands);

private:
    wxWindow* general_page(wxWindow* parent);
    wxWindow* appearance_page(wxWindow* parent);
    wxWindow* columns_page(wxWindow* parent);
    wxWindow* terminal_page(wxWindow* parent);
    wxWindow* colors_page(wxWindow* parent);
    wxWindow* shortcuts_page(wxWindow* parent);
    void load_into_controls();
    void store_from_controls();
    void refresh_rules();
    void commit_rule_editor();
    void show_rule(int index);
    void refresh_shortcuts();
    void edit_shortcut(int row);
    void export_shortcuts();
    void import_shortcuts();
    void refresh_columns();

    AppContext& app_;
    ui::CommandRegistry& commands_;
    Settings work_;
    // general / appearance
    wxChoice *layout_, *startup_, *theme_, *verbosity_;
    wxCheckBox *hidden_, *remember_, *confirm_[3];
    wxSpinCtrl* font_;
    wxCheckBox* titleTabs_ = nullptr;
    wxChoice* terminalShellChoice_;  // system default, the discovered shells, custom
    wxTextCtrl* terminalShell_;      // the command line for "custom"
    wxTextCtrl* terminalFont_;
    wxChoice* terminalDock_;
    std::vector<ShellProfile> shells_;
    // columns
    wxCheckListBox* columnList_;
    // colour rules
    wxListCtrl* ruleList_;
    wxTextCtrl *ruleName_, *ruleExt_;
    wxChoice* ruleType_;
    wxCheckBox *useFg_, *useBg_;
    wxColourPickerCtrl *fg_, *bg_;
    int editingRule_ = -1;
    // shortcuts
    wxListView* shortcutList_;
    std::vector<std::string> shortcutIds_;
};

// Lists saved workspaces: open, rename, delete, export/import, choose the startup one.
class WorkspacesDialog : public wxDialog {
public:
    WorkspacesDialog(wxWindow* parent, WorkspaceStore& store, std::function<void(const std::string&)> onLoad,
                  std::function<void(const std::string& from, const std::string& to)> onRenamed = {});

private:
    void rebuild();
    std::optional<std::string> selected() const;
    WorkspaceStore& store_;
    std::function<void(const std::string&)> onLoad_;
    std::function<void(const std::string&, const std::string&)> onRenamed_;
    wxListBox* list_;
    std::vector<std::string> names_;
};

class FavoritesDialog : public wxDialog {
public:
    FavoritesDialog(wxWindow* parent, Favorites& favorites);

private:
    void rebuild();
    NodePath path_of(const wxTreeItemId& id) const;
    Favorites& fav_;
    wxTreeCtrl* tree_;
};

}  // namespace qc::app
