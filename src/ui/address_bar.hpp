// Address bar: clickable breadcrumbs with sibling-folder dropdowns, switching to an editable
// text field (Ctrl+L or a click on empty space) with off-thread autocomplete.
#pragma once
#include "alive.hpp"
#include <vector>
#include <wx/panel.h>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>

#include "view_context.hpp"

class wxTextCtrl;
class wxButton;
class wxBoxSizer;

namespace qc::ui {

class AddressBar : public wxPanel {
public:
    AddressBar(wxWindow* parent, ViewContext& ctx);
    void set_path(const std::filesystem::path& p);
    void begin_edit();
    bool editing() const;
    std::function<void(const std::filesystem::path&)> onNavigate;
    std::function<void()> onGotFocus;
    std::function<void()> onEditDone;  // Enter or Escape ended editing: the pane puts the keyboard back on the list

private:
    Alive alive_;  // for work that finishes on a worker thread
    void rebuild_crumbs();
    void end_edit(bool commit);
    void show_siblings(const std::filesystem::path& crumb, wxWindow* anchor);
    void request_completion_dir(const std::filesystem::path& dir);

    ViewContext& ctx_;
    std::filesystem::path path_;
    wxPanel* crumbs_;
    wxBoxSizer* crumbSizer_;
    std::vector<wxButton*> pool_;                       // the crumb buttons, reused
    std::vector<std::function<void(wxButton*)>> actions_;  // what each pooled button does now
    wxTextCtrl* edit_;
    // Subfolder names per directory, filled by worker threads and read by the completer.
    struct DirCache {
        std::mutex mu;
        std::map<std::filesystem::path, std::vector<std::string>> dirs;
    };
    std::shared_ptr<DirCache> cache_ = std::make_shared<DirCache>();
    friend class PathCompleter;
};

}  // namespace qc::ui
