#include "qc/undo.hpp"

#include <algorithm>
#include <set>

#include "qc/path_util.hpp"

namespace qc {
namespace fs = std::filesystem;

namespace {
UndoResult refuse(std::error_code ec, std::string msg, const fs::path& p) { return {false, ec, std::move(msg), p}; }
std::error_code errc_of(std::errc e) { return std::make_error_code(e); }

// Same item as when recorded: same identity and kind; for files also same size and mtime.
bool unchanged(const FileStat& now, const FileStat& then) {
    if (now.is_dir() != then.is_dir() || now.is_symlink() != then.is_symlink()) {
        return false;
    }
    if (now.id != 0 && then.id != 0 && now.id != then.id) {
        return false;
    }
    return now.is_dir() || (now.size == then.size && now.mtime == then.mtime);
}

std::string count_label(const char* verb, std::size_t n) {
    return std::string(verb) + " " + std::to_string(n) + (n == 1 ? " item" : " items");
}
}  // namespace

UndoJournal::Item UndoJournal::snapshot(IFileSystem& fsys, const fs::path& from, const fs::path& path) const {
    const auto st = fsys.stat(path);
    return {from, path, st ? *st : FileStat{}};
}

void UndoJournal::push(Entry e) {
    entries_.push_back(std::move(e));
    while (entries_.size() > maxEntries_) {
        entries_.pop_front();
    }
}

void UndoJournal::record_rename(IFileSystem& fsys, const fs::path& from, const fs::path& to) {
    push({Type::Move, "Rename " + to_utf8(from.filename()), {snapshot(fsys, from, to)}});
}

void UndoJournal::record_move(IFileSystem& fsys, const std::vector<Move>& moves) {
    if (moves.empty()) {
        return;
    }
    Entry e{Type::Move, count_label("Move", moves.size()), {}};
    for (const auto& [from, to] : moves) {
        e.items.push_back(snapshot(fsys, from, to));
    }
    push(std::move(e));
}

void UndoJournal::record_batch_rename(IFileSystem& fsys, const std::vector<Move>& steps, std::size_t items) {
    if (steps.empty()) {
        return;
    }
    Entry e{Type::Move, count_label("Rename", items), {}};
    for (const auto& [from, to] : steps) {
        e.items.push_back(snapshot(fsys, from, to));
    }
    push(std::move(e));
}

void UndoJournal::record_new_folder(IFileSystem& fsys, const fs::path& folder) {
    push({Type::NewFolder, "New folder " + to_utf8(folder.filename()), {snapshot(fsys, {}, folder)}});
}

void UndoJournal::record_copy(IFileSystem& fsys, const std::vector<fs::path>& created) {
    if (created.empty()) {
        return;
    }
    Entry e{Type::Copy, count_label("Copy", created.size()), {}};
    for (const auto& p : created) {
        e.items.push_back(snapshot(fsys, {}, p));
    }
    push(std::move(e));
}

void UndoJournal::record_job(IFileSystem& fsys, OpKind kind, const JobSummary& summary) {
    if (kind == OpKind::Move) {
        std::vector<Move> moves;
        for (const auto& d : summary.completed) {
            if (d.kind == StepKind::Rename && d.sourceRemoved) {
                moves.emplace_back(d.src, d.dst);
            }
        }
        record_move(fsys, moves);
    } else if (kind == OpKind::Copy) {
        std::vector<fs::path> created;
        for (const auto& d : summary.completed) {
            if (!d.replaced) {  // removing an overwritten file would not bring the old one back
                created.push_back(d.dst);
            }
        }
        record_copy(fsys, created);
    }
}

std::string UndoJournal::next_label() const { return entries_.empty() ? std::string{} : entries_.back().label; }

UndoResult UndoJournal::undo(IFileSystem& fsys) {
    if (entries_.empty()) {
        return refuse(errc_of(std::errc::no_such_file_or_directory), "nothing to undo", {});
    }
    const auto& e = entries_.back();
    const auto result = e.type == Type::Move ? undo_moves(fsys, e) : undo_created(fsys, e);
    if (result.ok) {
        entries_.pop_back();
    }
    return result;
}

UndoResult UndoJournal::undo_moves(IFileSystem& fsys, const Entry& e) const {
    // Preflight the whole sequence first so a refusal changes nothing. The reverse renames are
    // simulated in order: `appeared`/`vacated` hold what the earlier undo steps will have done,
    // so chains through temporary names (batch rename swaps) check out.
    std::set<fs::path> appeared, vacated, missingDirs;
    const auto present = [&](const fs::path& p) {
        return appeared.contains(p) || (!vacated.contains(p) && fsys.stat(p).has_value());
    };
    for (auto it = e.items.rbegin(); it != e.items.rend(); ++it) {
        if (!appeared.erase(it->path)) {
            const auto now = vacated.contains(it->path) ? std::unexpected(errc_of(std::errc::no_such_file_or_directory))
                                                        : fsys.stat(it->path);
            if (!now || !unchanged(*now, it->snapshot)) {
                return refuse(now ? errc_of(std::errc::file_exists) : now.error(), "the moved item changed or is gone",
                              it->path);
            }
        }
        vacated.insert(it->path);
        // On a case-insensitive volume a case-only rename's original name finds the item itself.
        const auto same = [&] {
            const auto r = fsys.same_file(it->from, it->path);
            return !appeared.contains(it->from) && r && *r;
        };
        if (present(it->from) && !same()) {
            return refuse(errc_of(std::errc::file_exists), "the original location is occupied", it->from);
        }
        // A folder merged into another is removed after its contents moved: recreate it.
        for (auto dir = it->from.parent_path(); !present(dir) && !missingDirs.contains(dir); dir = dir.parent_path()) {
            if (dir == dir.parent_path()) {
                return refuse(errc_of(std::errc::no_such_file_or_directory), "the original folder is gone",
                              it->from.parent_path());
            }
            missingDirs.insert(dir);
        }
        const auto parent = it->from.parent_path();
        if (!appeared.contains(parent) && !missingDirs.contains(parent)) {
            if (const auto st = fsys.stat(parent); !st || !st->is_dir()) {
                return refuse(errc_of(std::errc::not_a_directory), "the original folder is gone", parent);
            }
        }
        vacated.erase(it->from);
        appeared.insert(it->from);
    }
    std::vector<fs::path> made;
    const auto remove_made = [&] {
        for (auto d = made.rbegin(); d != made.rend(); ++d) {
            (void)fsys.remove(*d);
        }
    };
    for (const auto& dir : missingDirs) {  // std::set order: parents before children
        if (const auto ec = fsys.make_dir(dir)) {
            remove_made();
            return refuse(ec, "cannot recreate the original folder: " + ec.message(), dir);
        }
        made.push_back(dir);
    }
    std::vector<const Item*> undone;
    for (auto it = e.items.rbegin(); it != e.items.rend(); ++it) {
        if (const auto ec = fsys.rename(it->path, it->from)) {
            for (auto d = undone.rbegin(); d != undone.rend(); ++d) {  // best-effort rollback
                (void)fsys.rename((*d)->from, (*d)->path);
            }
            remove_made();
            return refuse(ec, "rename failed: " + ec.message(), it->path);
        }
        undone.push_back(&*it);
    }
    return {true, {}, {}, {}};
}

UndoResult UndoJournal::undo_created(IFileSystem& fsys, const Entry& e) const {
    std::set<fs::path> mine;
    for (const auto& it : e.items) {
        mine.insert(it.path);
    }
    for (const auto& it : e.items) {
        const auto now = fsys.stat(it.path);
        if (!now || !unchanged(*now, it.snapshot)) {
            return refuse(now ? errc_of(std::errc::file_exists) : now.error(), "the created item changed or is gone", it.path);
        }
        if (now->is_dir()) {  // a folder that gained foreign content must stay
            const auto children = fsys.list_children(it.path);
            if (!children || !std::ranges::all_of(*children, [&](const fs::path& c) { return mine.contains(c); })) {
                return refuse(errc_of(std::errc::directory_not_empty), "the folder contains other items", it.path);
            }
        }
    }
    for (auto it = e.items.rbegin(); it != e.items.rend(); ++it) {
        if (const auto ec = fsys.remove(it->path)) {
            return refuse(ec, "remove failed: " + ec.message(), it->path);
        }
    }
    return {true, {}, {}, {}};
}

}  // namespace qc
