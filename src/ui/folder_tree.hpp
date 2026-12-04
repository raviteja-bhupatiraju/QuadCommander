// Lazy folder tree: children are listed on a worker only when a node is expanded; the disk is
// never pre-scanned. One instance can be shared (follows the active pane) or one per pane.
#pragma once
#include "alive.hpp"
#include <wx/treectrl.h>

#include <filesystem>
#include <functional>

#include "view_context.hpp"

namespace qc::ui {

class FolderTree : public wxTreeCtrl {
public:
    struct Root {
        wxString label;
        std::filesystem::path path;
    };
    FolderTree(wxWindow* parent, ViewContext& ctx);
    void set_roots(const std::vector<Root>& roots);
    // Expands the chain down to `p` (loading levels as needed) and selects it, without firing onSelect.
    void reveal(const std::filesystem::path& p);

    std::function<void(const std::filesystem::path&)> onSelect;
    std::function<void(const std::filesystem::path&)> onOpenInNewTab;
    std::function<void(const std::vector<std::filesystem::path>&, const std::filesystem::path&, bool move)>
        onDropFiles;
    std::function<void()> onGotFocus;

private:
    Alive alive_;
    struct Node;
    Node* node(const wxTreeItemId& id) const;
    wxTreeItemId add_node(const wxTreeItemId& parent, const wxString& label,
                          const std::filesystem::path& p);
    void load_children(const wxTreeItemId& id);
public:
    // The folder's subfolders were listed before: list them again (a folder was made, renamed or deleted).
    void refresh_folder(const std::filesystem::path& dir);
private:
    void continue_reveal();

    ViewContext& ctx_;
    std::filesystem::path revealTarget_;
    bool suppressSelect_ = false;
    std::uint64_t token_ = 0;
    friend class TreeDropTarget;
};

}  // namespace qc::ui
