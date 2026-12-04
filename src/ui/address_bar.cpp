#include "address_bar.hpp"
#include "wx_all.hpp"

#include <wx/button.h>
#include <wx/choicdlg.h>
#include <wx/menu.h>
#include <wx/sizer.h>
#include <wx/textcompleter.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <cstdlib>
#include <set>

#include "format.hpp"
#include "qc/natural.hpp"
#include "qc/path_util.hpp"

namespace qc::ui {
namespace fs = std::filesystem;

namespace {
std::string home_dir() {
    const char* h = std::getenv("HOME");
    if (!h) {
        h = std::getenv("USERPROFILE");
    }
    return h ? h : "";
}

std::string expand(const wxString& text) {
    return qc::expand_user_path(utf8_from_wx(text), home_dir(), [](std::string_view name)
                                    -> std::optional<std::string> {
        const char* v = std::getenv(std::string(name).c_str());
        if (!v) {
            return std::nullopt;
        }
        return std::string(v);
    });
}

bool by_name(const std::string& a, const std::string& b) { return qc::natural_compare(a, b, false) < 0; }
}  // namespace

// Completer: answers only from the worker-filled cache, so typing never touches the disk.
class PathCompleter : public wxTextCompleterSimple {
public:
    explicit PathCompleter(AddressBar& bar) : bar_(bar) {}
    void GetCompletions(const wxString& prefix, wxArrayString& res) override {
        const auto typed = expand(prefix);
        const auto p = qc::from_utf8(typed);
        const bool endsWithSep = !typed.empty() && (typed.back() == '/' || typed.back() == '\\');
        const auto dir = endsWithSep ? p : p.parent_path();
        const auto leaf = endsWithSep ? std::string() : qc::to_utf8(p.filename());
        bar_.request_completion_dir(dir);
        std::lock_guard lock(bar_.cache_->mu);
        const auto it = bar_.cache_->dirs.find(dir);
        if (it == bar_.cache_->dirs.end()) {
            return;
        }
        std::size_t count = 0;
        for (const auto& name : it->second) {
            if (name.size() >= leaf.size() &&
                std::equal(leaf.begin(), leaf.end(), name.begin(), [](char a, char b) {
                    return std::tolower(static_cast<unsigned char>(a)) ==
                           std::tolower(static_cast<unsigned char>(b));
                }) && count++ < 50) {
                res.Add(wx_from_utf8(qc::to_utf8(dir / qc::from_utf8(name))));
            }
        }
    }

private:
    AddressBar& bar_;
};

AddressBar::AddressBar(wxWindow* parent, ViewContext& ctx) : wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL | wxCLIP_CHILDREN), ctx_(ctx) {
    crumbs_ = new wxPanel(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL | wxCLIP_CHILDREN);
    crumbSizer_ = new wxBoxSizer(wxHORIZONTAL);
    crumbs_->SetSizer(crumbSizer_);
    edit_ = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize,
                           wxTE_PROCESS_ENTER);
    edit_->AutoComplete(new PathCompleter(*this));
    edit_->Hide();
    auto* sizer = new wxBoxSizer(wxHORIZONTAL);
    sizer->Add(crumbs_, 1, wxEXPAND);
    sizer->Add(edit_, 1, wxEXPAND);
    SetSizer(sizer);

    edit_->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { end_edit(true); });
    edit_->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) {
        CallAfter([this] { end_edit(false); });
        e.Skip();
    });
    edit_->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
        if (e.GetKeyCode() == WXK_ESCAPE) {
            end_edit(false);
        } else {
            e.Skip();
        }
    });
    crumbs_->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent&) { begin_edit(); });
    crumbs_->Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) {
        if (onGotFocus) {
            onGotFocus();
        }
        e.Skip();
    });
}

void AddressBar::set_path(const fs::path& p) {
    const bool same = p == path_ && !pool_.empty();
    path_ = p;
    if (edit_->IsShown()) {
        edit_->SetValue(wx_from_utf8(qc::to_utf8(p)));
    }
    if (!same) { rebuild_crumbs(); }  // called on every tab switch and refresh, usually with the same folder
}

// The crumbs are a small pool of native buttons that is relabelled, not destroyed and recreated:
// creating a window costs far more than changing a label, and this runs on every tab switch.
void AddressBar::rebuild_crumbs() {
    struct Item {
        wxString label;
        int minWidthDip;  // 0: the button's natural width
        std::function<void(wxButton*)> action;
    };
    std::vector<Item> items;
    const auto navigate_to = [this](fs::path target) {
        return [this, target = std::move(target)](wxButton*) { if (onNavigate) { onNavigate(target); } };
    };
    auto crumbs = qc::breadcrumbs(path_);
    constexpr std::size_t kMaxShown = 6;
    std::size_t first = 0;
    if (crumbs.size() > kMaxShown) {
        first = crumbs.size() - kMaxShown;
        items.push_back({wxString::FromUTF8("\xE2\x80\xA6"), 24, navigate_to(crumbs[first - 1].path)});
    }
    if (crumbs.empty() || path_.has_root_path()) {
        // Root crumb ("/" or "C:\") so the filesystem root is always reachable.
        if (const auto root = path_.root_path(); !root.empty()) {
            items.push_back({wx_from_utf8(qc::to_utf8(root)), 0, navigate_to(root)});
        }
    }
    for (std::size_t i = first; i < crumbs.size(); ++i) {
        const auto target = crumbs[i].path;
        if (i == 0 && target == path_.root_path()) { continue; }
        items.push_back({wx_from_utf8(crumbs[i].label), 0, navigate_to(target)});
        // children of `target`: the dropdown after a crumb
        items.push_back({wxString::FromUTF8("\xE2\x80\xBA"), 20, [this, target](wxButton* self) { show_siblings(target, self); }});
    }
    crumbs_->Freeze();
    crumbSizer_->Clear(false);  // the buttons stay alive in the pool
    while (pool_.size() < items.size()) {
        auto* b = new wxButton(crumbs_, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT | wxBORDER_NONE);
        const auto slot = pool_.size();
        b->Bind(wxEVT_BUTTON, [this, slot, b](wxCommandEvent&) {
            if (slot >= actions_.size() || !actions_[slot]) { return; }
            // A copy: the action navigates, which rebuilds the crumbs and replaces `actions_` while it runs.
            const auto action = actions_[slot];
            action(b);
        });
        pool_.push_back(b);
    }
    actions_.assign(pool_.size(), nullptr);
    for (std::size_t k = 0; k < pool_.size(); ++k) {
        auto* b = pool_[k];
        if (k >= items.size()) {
            b->Hide();
            continue;
        }
        if (b->GetLabel() != items[k].label) { b->SetLabel(items[k].label); }
        b->SetMinSize(items[k].minWidthDip ? wxSize(b->FromDIP(items[k].minWidthDip), -1) : wxDefaultSize);  // GTK warns on zero-content-width buttons
        actions_[k] = std::move(items[k].action);
        crumbSizer_->Add(b, 0, wxEXPAND);
        b->Show();
    }
    crumbSizer_->AddStretchSpacer(1);
    crumbs_->Layout();
    crumbs_->Thaw();
}

void AddressBar::show_siblings(const fs::path& folder, wxWindow* anchor) {
    // Subfolders of `folder`, listed on a worker; the menu pops up when the list arrives.
    auto names = std::make_shared<std::vector<std::string>>();
    auto fsys = ctx_.fs;
    auto interner = std::make_shared<StringInterner>();
    auto post = ctx_.post;
    const auto self = alive_.token();
    ctx_.pool->submit([=, this] {
        auto listing = std::make_shared<DirListing>(interner);
        fsys->list(folder, *interner, [&](EntryBatch&& b) { listing->append(std::move(b)); }, {}, 4096);
        for (std::size_t i = 0; i < listing->size(); ++i) {
            if ((*listing)[i].is_dir()) {
                names->emplace_back(listing->name(i));
            }
        }
        std::ranges::sort(*names, by_name);
        post([=, this] {
            if (self.expired()) {
                return;
            }
            constexpr std::size_t kMenuMax = 60;
            constexpr int kMore = 1 << 20;
            wxMenu menu;
            const std::size_t cap = std::min(names->size(), kMenuMax);
            for (std::size_t i = 0; i < cap; ++i) {
                wxString label = wx_from_utf8((*names)[i]);
                label.Replace("&", "&&");  // a name is not a mnemonic
                menu.Append(static_cast<int>(i) + 1, label);
            }
            if (names->empty()) {
                menu.Append(wxID_ANY, _("(no subfolders)"))->Enable(false);
            } else if (names->size() > cap) {
                menu.AppendSeparator();
                menu.Append(kMore, _("More..."));
            }
            int pick = anchor->GetPopupMenuSelectionFromUser(menu, 0, anchor->GetSize().y);
            if (pick == kMore) {  // the full list, in a searchable dialog
                wxArrayString all;
                for (const auto& n : *names) { all.Add(wx_from_utf8(n)); }
                pick = wxGetSingleChoiceIndex(_("Subfolder:"), wx_from_utf8(qc::to_utf8(folder)), all, anchor) + 1;
            }
            if (pick >= 1 && onNavigate) {
                onNavigate(folder / qc::from_utf8((*names)[static_cast<std::size_t>(pick) - 1]));
            }
        });
    });
}

void AddressBar::request_completion_dir(const fs::path& dir) {
    {
        std::lock_guard lock(cache_->mu);
        if (cache_->dirs.contains(dir)) {
            return;
        }
        cache_->dirs[dir] = {};  // placeholder so the request is made once
    }
    auto cache = cache_;
    auto fsys = ctx_.fs;
    ctx_.pool->submit([cache, fsys, dir] {
        auto interner = std::make_shared<StringInterner>();
        DirListing listing(interner);
        fsys->list(dir, *interner, [&](EntryBatch&& b) { listing.append(std::move(b)); }, {}, 4096);
        std::vector<std::string> names;
        for (std::size_t i = 0; i < listing.size(); ++i) {
            if (listing[i].is_dir()) {
                names.emplace_back(listing.name(i));
            }
        }
        std::ranges::sort(names, by_name);
        std::lock_guard lock(cache->mu);
        cache->dirs[dir] = std::move(names);
    });
}

void AddressBar::begin_edit() {
    {
        std::lock_guard lock(cache_->mu);
        cache_->dirs.clear();  // folders made since the last edit must complete too
    }
    crumbs_->Hide();
    edit_->Show();
    edit_->SetValue(wx_from_utf8(qc::to_utf8(path_)));
    Layout();
    edit_->SetFocus();
    edit_->SelectAll();
}

bool AddressBar::editing() const { return edit_->IsShown(); }

void AddressBar::end_edit(bool commit) {
    if (!edit_->IsShown()) {
        return;
    }
    const auto text = edit_->GetValue();
    edit_->Hide();
    crumbs_->Show();
    Layout();
    if (commit && !text.empty() && onNavigate) {
        onNavigate(qc::from_utf8(expand(text)));
    }
    if (onEditDone) { onEditDone(); }
}

}  // namespace qc::ui
