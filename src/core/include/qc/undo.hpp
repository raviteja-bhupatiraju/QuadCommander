// Bounded undo history for reversible operations: rename, move (a cross-device move is undone by copy, verify and delete), new folder and
// items created by a copy. Undo is conservative: it refuses, changing nothing, when anything
// involved was modified or is in the way since the operation.
#pragma once
#include <deque>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "qc/filesystem.hpp"
#include "qc/ops.hpp"

namespace qc {

struct UndoResult {
    bool ok = false;
    std::error_code ec;
    std::string message;
    std::filesystem::path offending;  // the path that blocked the undo
};

class UndoJournal {
public:
    explicit UndoJournal(std::size_t maxEntries = 100) : maxEntries_(maxEntries) {}

    using Move = std::pair<std::filesystem::path, std::filesystem::path>;  // {original, new location}

    // Each record_* snapshots the new items through `fs` so undo can detect later changes.
    void record_rename(IFileSystem& fs, const std::filesystem::path& from, const std::filesystem::path& to);
    void record_move(IFileSystem& fs, const std::vector<Move>& moves);
    // A batch rename as one entry; `steps` in execution order (temporary names included),
    // `items` = how many items were renamed (for the label).
    void record_batch_rename(IFileSystem& fs, const std::vector<Move>& steps, std::size_t items);
    void record_new_folder(IFileSystem& fs, const std::filesystem::path& folder);
    // Items a copy created, in creation order (folders before their contents).
    void record_copy(IFileSystem& fs, const std::vector<std::filesystem::path>& created);
    // Derives the entry from a finished job: same-volume moves and copies are recorded;
    // deletes and cross-volume moves are not reversible and are ignored.
    void record_job(IFileSystem& fs, OpKind kind, const JobSummary& summary);

    bool can_undo() const noexcept { return !entries_.empty(); }
    std::size_t size() const noexcept { return entries_.size(); }
    std::string next_label() const;  // e.g. "Move 3 items"; empty when there is nothing to undo
    // Undoes the most recent entry; on success it is removed from the journal.
    UndoResult undo(IFileSystem& fs);
    void clear() { entries_.clear(); }

private:
    struct Item {
        std::filesystem::path from;  // original location (moves); unused for created items
        std::filesystem::path path;  // current location
        FileStat snapshot;
    };
    enum class Type { Move, NewFolder, Copy };
    struct Entry {
        Type type = Type::Move;
        std::string label;
        std::vector<Item> items;
    };

    void push(Entry e);
    Item snapshot(IFileSystem& fs, const std::filesystem::path& from, const std::filesystem::path& path) const;
    UndoResult undo_moves(IFileSystem& fs, const Entry& e) const;
    UndoResult undo_created(IFileSystem& fs, const Entry& e) const;

    std::size_t maxEntries_;
    std::deque<Entry> entries_;
};

}  // namespace qc
