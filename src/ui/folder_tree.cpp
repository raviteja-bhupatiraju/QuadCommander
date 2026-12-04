#include "folder_tree.hpp"
#include "wx_all.hpp"
#ifdef __WXMSW__
#include <wx/msw/wrapcctl.h>
#endif

#include <wx/dnd.h>
#include <wx/timer.h>
#include <wx/weakref.h>

#include <algorithm>

#include "drop_util.hpp"
#include "format.hpp"
#include "qc/natural.hpp"
#include "qc/path_util.hpp"

namespace qc::ui {
namespace fs = std::filesystem;

struct FolderTree::Node : wxTreeItemData {
    explicit Node(fs::path p) : path(std::move(p)) {}
    fs::path path;
    bool loaded = false;
    bool loading = false;
};

class TreeDropTarget : public wxFileDropTarget {
public:
    explicit TreeDropTarget(FolderTree& t) : t_(t) {}
    bool OnDropFiles(wxCoord x, wxCoord y, const wxArrayString& names) override {
        int flags = 0;
        const auto item = t_.HitTest(wxPoint(x, y), flags);
        clear();
        auto* n = item.IsOk() ? t_.node(item) : nullptr;
        if (!n || !t_.onDropFiles) {
            return false;
        }
        std::vector<fs::path> paths;
        for (const auto& s : names) {
            paths.push_back(qc::from_utf8(utf8_from_wx(s)));
        }
        t_.onDropFiles(paths, n->path, drop_is_move());
        return true;
    }
    wxDragResult OnDragOver(wxCoord x, wxCoord y, wxDragResult def) override {
        int flags = 0;
        const auto item = t_.HitTest(wxPoint(x, y), flags);
        if (item != last_) {
            if (last_.IsOk()) {
                t_.SetItemDropHighlight(last_, false);
            }
            last_ = item;
            if (item.IsOk()) {
                t_.SetItemDropHighlight(item, true);
                // Spring-loaded folder: hovering expands it after a short delay.
                springTimer_.Start(700, wxTIMER_ONE_SHOT);
                springItem_ = item;
            }
        }
        return item.IsOk() ? drop_effect(def) : wxDragNone;
    }
    void OnLeave() override { clear(); }

private:
    void clear() {
        springTimer_.Stop();
        if (last_.IsOk()) {
            t_.SetItemDropHighlight(last_, false);
        }
        last_ = wxTreeItemId();
    }
    struct SpringTimer : wxTimer {
        TreeDropTarget* owner = nullptr;
        void Notify() override {
            if (owner->springItem_.IsOk() && owner->springItem_ == owner->last_) {
                owner->t_.Expand(owner->springItem_);
            }
        }
    };
    FolderTree& t_;
    wxTreeItemId last_, springItem_;
    SpringTimer springTimer_;

public:
    void init() { springTimer_.owner = this; }
};

FolderTree::FolderTree(wxWindow* parent, ViewContext& ctx)
    : wxTreeCtrl(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                 wxTR_HAS_BUTTONS | wxTR_NO_LINES | wxTR_TWIST_BUTTONS | wxTR_FULL_ROW_HIGHLIGHT | wxTR_HIDE_ROOT |
                     wxTR_SINGLE | wxBORDER_NONE),
      ctx_(ctx) {
    SetImageList(ctx_.icons->list());
#ifdef __WXMSW__
    // The native tree leaves ghost rows when items are added during a scroll: the system's own
    // buffered painting fixes that without the cost of a composited (WS_EX_COMPOSITED) window.
    TreeView_SetExtendedStyle(GetHWND(), TVS_EX_DOUBLEBUFFER, TVS_EX_DOUBLEBUFFER);
#endif
    AddRoot("root");
    Bind(wxEVT_TREE_ITEM_EXPANDING, [this](wxTreeEvent& e) {
        load_children(e.GetItem());
        e.Skip();
    });
    Bind(wxEVT_TREE_SEL_CHANGED, [this](wxTreeEvent& e) {
        if (!suppressSelect_ && onSelect) {
            if (auto* n = node(e.GetItem())) {
                onSelect(n->path);
            }
        }
        e.Skip();
    });
    Bind(wxEVT_TREE_ITEM_MIDDLE_CLICK, [this](wxTreeEvent& e) {
        if (auto* n = node(e.GetItem()); n && onOpenInNewTab) {
            onOpenInNewTab(n->path);
        }
    });
    Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) {
        if (onGotFocus) {
            onGotFocus();
        }
        e.Skip();
    });
    auto* target = new TreeDropTarget(*this);
    target->init();
    SetDropTarget(target);
}

FolderTree::Node* FolderTree::node(const wxTreeItemId& id) const {
    return id.IsOk() ? dynamic_cast<Node*>(GetItemData(id)) : nullptr;
}

wxTreeItemId FolderTree::add_node(const wxTreeItemId& parent, const wxString& label, const fs::path& p) {
    const auto id = AppendItem(parent, label, IconCache::Folder, IconCache::Folder, new Node(p));
    AppendItem(id, wxString::FromUTF8("\xE2\x80\xA6"));  // placeholder child so the arrow shows
    return id;
}

void FolderTree::set_roots(const std::vector<Root>& roots) {
    Freeze();
    suppressSelect_ = true;  // deleting the selected item must not navigate the active pane
    ++token_;  // listings still on their way belong to items that are gone
    DeleteChildren(GetRootItem());
    for (const auto& r : roots) {
        add_node(GetRootItem(), r.label, r.path);
    }
    suppressSelect_ = false;
    Thaw();
    Refresh();
}

void FolderTree::refresh_folder(const std::filesystem::path& dir) {
    const auto target = dir.lexically_normal();
    std::function<bool(const wxTreeItemId&)> visit = [&](const wxTreeItemId& parent) {
        wxTreeItemIdValue cookie;
        for (auto child = GetFirstChild(parent, cookie); child.IsOk(); child = GetNextChild(parent, cookie)) {
            auto* n = node(child);
            if (!n) { continue; }
            if (n->path.lexically_normal() == target) {
                if (n->loaded) {  // only folders already listed are stale; the others list on first expand
                    n->loaded = false;
                    load_children(child);  // replaces the children when the listing arrives: no flash meanwhile
                }
                return true;
            }
            if (n->loaded && target.string().starts_with(n->path.lexically_normal().string()) && visit(child)) { return true; }
        }
        return false;
    };
    visit(GetRootItem());
}

void FolderTree::load_children(const wxTreeItemId& id) {
    auto* n = node(id);
    if (!n || n->loaded || n->loading) {
        return;
    }
    n->loading = true;
    const auto dir = n->path;
    const auto fsys = ctx_.fs;
    const auto post = ctx_.post;
    const auto weak = alive_.token();
    const bool showHidden = ctx_.showHidden;
    const auto token = token_;
    ctx_.pool->submit([=, this] {
        auto interner = std::make_shared<StringInterner>();
        DirListing listing(interner);
        fsys->list(dir, *interner, [&](EntryBatch&& b) { listing.append(std::move(b)); }, {}, 4096);
        auto names = std::make_shared<std::vector<std::string>>();
        for (std::size_t i = 0; i < listing.size(); ++i) {
            if (listing[i].is_dir() && (showHidden || !(listing[i].flags & kHidden))) {
                names->emplace_back(listing.name(i));
            }
        }
        std::ranges::sort(*names, [](const std::string& a, const std::string& b) {
            return qc::natural_compare(a, b, false) < 0;
        });
        post([=, this] {
            if (weak.expired() || token != token_ || !id.IsOk()) {
                return;
            }
            auto* nn = node(id);
            if (!nn) {
                return;
            }
            // Hundreds of nodes arrive at once from a worker: batch them so the native control repaints
            // once, in its final state, instead of leaving stale rows behind.
            Freeze();
            DeleteChildren(id);
            for (const auto& name : *names) {
                add_node(id, wx_from_utf8(name), dir / qc::from_utf8(name));
            }
            nn->loaded = true;
            nn->loading = false;
            Thaw();
            Refresh();
            Update();
            continue_reveal();
        });
    });
}

void FolderTree::reveal(const fs::path& p) {
    revealTarget_ = p;
    continue_reveal();
}

void FolderTree::continue_reveal() {
    if (revealTarget_.empty()) {
        return;
    }
    // Walk down from a root whose path is an ancestor of the target.
    wxTreeItemId cur;
    wxTreeItemIdValue cookie;
    for (auto c = GetFirstChild(GetRootItem(), cookie); c.IsOk(); c = GetNextChild(GetRootItem(), cookie)) {
        if (auto* n = node(c); n && qc::is_same_or_descendant(n->path, revealTarget_)) {
            if (!cur.IsOk() || node(cur)->path.native().size() < n->path.native().size()) {
                cur = c;  // prefer the deepest matching root (e.g. Home over /)
            }
        }
    }
    while (cur.IsOk()) {
        auto* n = node(cur);
        if (n->path.lexically_normal() == revealTarget_.lexically_normal()) {
            suppressSelect_ = true;
            SelectItem(cur);
            EnsureVisible(cur);
            suppressSelect_ = false;
            revealTarget_.clear();
            return;
        }
        if (!n->loaded) {
            Expand(cur);  // triggers load_children; we resume when it arrives
            load_children(cur);
            return;
        }
        wxTreeItemId next;
        wxTreeItemIdValue ck;
        for (auto c = GetFirstChild(cur, ck); c.IsOk(); c = GetNextChild(cur, ck)) {
            if (auto* cn = node(c); cn && qc::is_same_or_descendant(cn->path, revealTarget_)) {
                next = c;
                break;
            }
        }
        if (!next.IsOk()) {
            revealTarget_.clear();  // not under the tree (hidden or vanished)
            return;
        }
        if (!IsExpanded(cur)) {
            Expand(cur);
        }
        cur = next;
    }
}

}  // namespace qc::ui
