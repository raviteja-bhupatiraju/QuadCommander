// Favorites tree (folders and items) and the bounded most-recently-used locations list.
#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace qc {

struct FavNode {
    enum class Kind { Folder, Item };
    Kind kind = Kind::Item;
    std::string name;
    std::string path;  // UTF-8 location (items only)
    std::vector<FavNode> children;  // folders only
    bool operator==(const FavNode&) const = default;
};

// Addresses a node by child indices from the root; the empty path is the root folder itself.
using NodePath = std::vector<std::size_t>;

class Favorites {
public:
    explicit Favorites(std::size_t recentLimit = 20) : recentLimit_(recentLimit) { root_.kind = FavNode::Kind::Folder; }

    const FavNode& root() const noexcept { return root_; }
    const FavNode* find(const NodePath& p) const;

    // Adds at the end of `parent` (a folder); nullopt if `parent` is not a folder.
    std::optional<NodePath> add_folder(const NodePath& parent, std::string name);
    std::optional<NodePath> add_item(const NodePath& parent, std::string name, std::string path);
    bool rename(const NodePath& node, std::string name);
    bool remove(const NodePath& node);
    // Moves `node` into folder `newParent` at `index` (clamped). `newParent` is interpreted before
    // the move. Refuses moving a folder into itself or its own descendants. Returns the new path.
    std::optional<NodePath> move(const NodePath& node, const NodePath& newParent, std::size_t index);
    // Reorders within the node's own parent.
    std::optional<NodePath> reorder(const NodePath& node, std::size_t newIndex);

    // Recent locations, most recent first, no duplicates, at most the limit.
    void visit(std::string_view path);
    const std::vector<std::string>& recent() const noexcept { return recent_; }
    void clear_recent() { recent_.clear(); }
    void set_recent_limit(std::size_t n);
    std::size_t recent_limit() const noexcept { return recentLimit_; }

    bool operator==(const Favorites&) const = default;

private:
    FavNode* find_mutable(const NodePath& p);
    std::optional<NodePath> insert(const NodePath& parent, FavNode node, std::size_t index);

    FavNode root_;
    std::vector<std::string> recent_;
    std::size_t recentLimit_;
};

std::string serialize_favorites(const Favorites& f);

struct FavoritesParse {
    Favorites favorites;
    std::vector<std::string> errors;
};
// Never throws; malformed lines are skipped and reported.
FavoritesParse deserialize_favorites(std::string_view text);

}  // namespace qc
