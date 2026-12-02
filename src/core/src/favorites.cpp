#include "qc/favorites.hpp"

#include <algorithm>
#include <utility>

#include "qc/text_codec.hpp"

namespace qc {
namespace {
constexpr std::string_view kTab = "\t";

bool is_prefix(const NodePath& prefix, const NodePath& p) {
    return prefix.size() <= p.size() && std::equal(prefix.begin(), prefix.end(), p.begin());
}

void write_node(std::string& out, const FavNode& n) {
    if (n.kind == FavNode::Kind::Folder) {
        out += "folder\t" + escape_field(n.name, kTab) + "\n";
        for (const auto& c : n.children) {
            write_node(out, c);
        }
        out += "end\n";
    } else {
        out += "item\t" + escape_field(n.name, kTab) + "\t" + escape_field(n.path, kTab) + "\n";
    }
}
}  // namespace

const FavNode* Favorites::find(const NodePath& p) const {
    const FavNode* n = &root_;
    for (const auto i : p) {
        if (n->kind != FavNode::Kind::Folder || i >= n->children.size()) {
            return nullptr;
        }
        n = &n->children[i];
    }
    return n;
}

FavNode* Favorites::find_mutable(const NodePath& p) { return const_cast<FavNode*>(std::as_const(*this).find(p)); }

std::optional<NodePath> Favorites::insert(const NodePath& parent, FavNode node, std::size_t index) {
    auto* folder = find_mutable(parent);
    if (!folder || folder->kind != FavNode::Kind::Folder) {
        return std::nullopt;
    }
    index = std::min(index, folder->children.size());
    folder->children.insert(folder->children.begin() + static_cast<std::ptrdiff_t>(index), std::move(node));
    auto path = parent;
    path.push_back(index);
    return path;
}

std::optional<NodePath> Favorites::add_folder(const NodePath& parent, std::string name) {
    FavNode n;
    n.kind = FavNode::Kind::Folder;
    n.name = std::move(name);
    return insert(parent, std::move(n), ~std::size_t{0});
}

std::optional<NodePath> Favorites::add_item(const NodePath& parent, std::string name, std::string path) {
    FavNode n;
    n.name = std::move(name);
    n.path = std::move(path);
    return insert(parent, std::move(n), ~std::size_t{0});
}

bool Favorites::rename(const NodePath& node, std::string name) {
    auto* n = node.empty() ? nullptr : find_mutable(node);  // the root has no name
    if (!n) {
        return false;
    }
    n->name = std::move(name);
    return true;
}

bool Favorites::remove(const NodePath& node) {
    if (node.empty() || !find(node)) {
        return false;
    }
    auto* parent = find_mutable(NodePath(node.begin(), node.end() - 1));
    parent->children.erase(parent->children.begin() + static_cast<std::ptrdiff_t>(node.back()));
    return true;
}

std::optional<NodePath> Favorites::move(const NodePath& node, const NodePath& newParent, std::size_t index) {
    const auto* src = node.empty() ? nullptr : find(node);
    const auto* dst = find(newParent);
    if (!src || !dst || dst->kind != FavNode::Kind::Folder || is_prefix(node, newParent)) {
        return std::nullopt;
    }
    // Removing `node` shifts later siblings; fix up the target path and index accordingly.
    const NodePath oldParent(node.begin(), node.end() - 1);
    auto target = newParent;
    if (is_prefix(oldParent, target) && target.size() > oldParent.size() && target[oldParent.size()] > node.back()) {
        --target[oldParent.size()];
    }
    if (target == oldParent && index > node.back()) {
        --index;
    }
    FavNode moved = *src;
    remove(node);
    return insert(target, std::move(moved), index);
}

std::optional<NodePath> Favorites::reorder(const NodePath& node, std::size_t newIndex) {
    if (node.empty() || !find(node)) {
        return std::nullopt;
    }
    const NodePath parent(node.begin(), node.end() - 1);
    const auto count = find(parent)->children.size();
    newIndex = std::min(newIndex, count - 1);
    FavNode moved = *find(node);
    remove(node);
    return insert(parent, std::move(moved), newIndex);
}

void Favorites::visit(std::string_view path) {
    if (path.empty()) {
        return;
    }
    std::erase(recent_, std::string(path));
    recent_.insert(recent_.begin(), std::string(path));
    if (recent_.size() > recentLimit_) {
        recent_.resize(recentLimit_);
    }
}

void Favorites::set_recent_limit(std::size_t n) {
    recentLimit_ = n;
    if (recent_.size() > n) {
        recent_.resize(n);
    }
}

std::string serialize_favorites(const Favorites& f) {
    std::string out = "# Quad Commander favorites v1\n";
    for (const auto& c : f.root().children) {
        write_node(out, c);
    }
    out += "limit\t" + std::to_string(f.recent_limit()) + "\n";
    for (const auto& r : f.recent()) {
        out += "recent\t" + escape_field(r, kTab) + "\n";
    }
    return out;
}

FavoritesParse deserialize_favorites(std::string_view text) {
    FavoritesParse out;
    NodePath cursor;  // the folder lines are currently added to
    std::vector<std::string> recents;  // in file order: most recent first
    std::size_t lineNo = 0;
    const auto fail = [&](const std::string& msg) { out.errors.push_back("line " + std::to_string(lineNo) + ": " + msg); };
    while (!text.empty()) {
        const auto nl = text.find('\n');
        auto line = text.substr(0, nl);
        text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
        ++lineNo;
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (line.empty() || line[0] == '#') {
            continue;
        }
        const auto f = split_escaped(line, '\t');
        const auto field = [&](std::size_t i) { return unescape_field(f[i]); };
        if (f[0] == "folder" && f.size() == 2) {
            if (const auto p = out.favorites.add_folder(cursor, field(1))) {
                cursor = *p;
            }
        } else if (f[0] == "end" && f.size() == 1) {
            if (cursor.empty()) {
                fail("unmatched end");
            } else {
                cursor.pop_back();
            }
        } else if (f[0] == "item" && f.size() == 3) {
            out.favorites.add_item(cursor, field(1), field(2));
        } else if (f[0] == "recent" && f.size() == 2) {
            recents.push_back(field(1));
        } else if (f[0] == "limit" && f.size() == 2) {
            if (const auto n = parse_int(f[1]); n && *n >= 0) {
                out.favorites.set_recent_limit(static_cast<std::size_t>(*n));
            } else {
                fail("bad recent limit");
            }
        } else {
            fail("unrecognized line");
        }
    }
    for (auto it = recents.rbegin(); it != recents.rend(); ++it) {  // visit() puts each in front
        out.favorites.visit(*it);
    }
    return out;
}

}  // namespace qc
