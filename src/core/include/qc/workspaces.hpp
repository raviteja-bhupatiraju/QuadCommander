// Open workspaces: several setups open at once, shown as tabs. The active one is live in the
// window; the others keep their own panes (the frame's business) and a captured session, unsaved
// changes included, so switching never loses anything. Pure model.
#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "qc/session.hpp"

namespace qc {

struct Workspace {
    std::uint64_t id = 0;               // stable while the app runs (not saved); set by Workspaces
    std::optional<std::string> name;    // the name it is saved under; none = an unsaved workspace
    Session setup;                      // parked setup; stale for the active workspace while it is live
    bool dirty = false;                 // differs from its saved file
    bool operator==(const Workspace&) const = default;
};

class Workspaces {
public:
    Workspaces() : list_(1) { list_[0].id = ++nextId_; }  // always at least one: an unsaved workspace

    std::size_t size() const noexcept { return list_.size(); }
    std::size_t active() const noexcept { return active_; }
    const Workspace& at(std::size_t i) const { return list_.at(i); }
    Workspace& at(std::size_t i) { return list_.at(i); }
    Workspace& current() { return list_[active_]; }
    const Workspace& current() const { return list_[active_]; }

    std::optional<std::size_t> find(const std::string& name) const;
    std::optional<std::size_t> find_id(std::uint64_t id) const;
    // Adds after the active workspace (like a new browser tab); returns its index. Does not activate.
    std::size_t add(Workspace w);
    // Never removes the last one. The active index follows the workspace that stays in front.
    bool remove(std::size_t i);
    void set_active(std::size_t i);
    void move(std::size_t from, std::size_t to);

    // Open workspaces whose saved file no longer exists become unsaved workspaces (they keep their
    // setup).
    void forget_missing(const std::vector<std::string>& existing);
    // A saved workspace was renamed: its open tab follows.
    void rename(const std::string& from, const std::string& to);

    // Text form for keeping the open workspaces across restarts. Never throws; unusable text
    // gives a single unsaved workspace.
    std::string save() const;
    static Workspaces load(std::string_view text);

private:
    std::uint64_t nextId_ = 0;
    std::vector<Workspace> list_;
    std::size_t active_ = 0;
};

}  // namespace qc
