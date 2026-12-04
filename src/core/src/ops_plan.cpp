#include <algorithm>
#include <set>

#include "qc/ops.hpp"
#include "qc/path_util.hpp"

namespace qc {
namespace fs = std::filesystem;
using Code = PlanIssue::Code;
using Severity = PlanIssue::Severity;

bool Plan::has_errors() const {
    return std::ranges::any_of(issues, [](const PlanIssue& i) { return i.severity == Severity::Error; });
}

bool is_finished(JobState s) {
    return s == JobState::Completed || s == JobState::CompletedWithErrors || s == JobState::Cancelled;
}

fs::path unique_name(IFileSystem& fsys, const fs::path& dst, bool isDir) {
    constexpr int kMaxTries = 10000;
    const auto dir = dst.parent_path();
    const auto name = dst.filename();
    const auto ext = isDir ? fs::path() : name.extension();
    const auto stem = isDir ? name.string() : name.stem().string();
    for (int n = 2; n < kMaxTries; ++n) {
        auto candidate = dir / (stem + " (" + std::to_string(n) + ")" + ext.string());
        if (!fsys.stat(candidate)) {
            return candidate;
        }
    }
    return dst;
}

namespace {

struct Tally {
    std::int64_t bytes = 0;
    std::uint64_t files = 0;
};

class Planner {
public:
    Planner(IFileSystem& fsys, OpKind kind, const OpOptions& opt, const CancelToken& cancel)
        : fs_(fsys), opt_(opt), cancel_(cancel) {
        plan_.kind = kind;
    }

    Plan build(std::span<const fs::path> sources, const fs::path& destDir) {
        plan_.sources.assign(sources.begin(), sources.end());
        plan_.destDir = destDir;
        const bool deleting = plan_.kind == OpKind::Delete || plan_.kind == OpKind::DeletePermanent;
        if (!deleting && !check_destination(destDir)) {
            return finish();
        }
        for (std::size_t i = 0; i < sources.size() && !cancel_.cancelled(); ++i) {
            group_ = i;
            plan_source(sources[i], destDir);
        }
        if (!deleting) {
            check_space(destDir);
        }
        return finish();
    }

private:
    void issue(Severity sev, Code code, const fs::path& p, std::string msg, std::error_code ec = {}) {
        plan_.issues.push_back({sev, code, p, ec, std::move(msg)});
    }

    Plan finish() {
        for (const auto& s : plan_.steps) {
            plan_.totalBytes += static_cast<std::uint64_t>(s.size);
            plan_.totalFiles += s.files;
        }
        std::ranges::sort(volumes_);
        volumes_.erase(std::ranges::unique(volumes_).begin(), volumes_.end());
        plan_.volumes = std::move(volumes_);
        return std::move(plan_);
    }

    void note_volume(const fs::path& p) {
        if (const auto v = fs_.volume_id(p)) {
            volumes_.push_back(*v);
        }
    }

    bool check_destination(const fs::path& destDir) {
        const auto st = fs_.stat(destDir);
        if (!st || !st->is_dir()) {
            issue(Severity::Error, Code::DestinationInvalid, destDir, "destination is not a folder",
                  st ? std::make_error_code(std::errc::not_a_directory) : st.error());
            return false;
        }
        note_volume(destDir);
        return true;
    }

    void add(Step s) {
        s.group = group_;
        plan_.steps.push_back(std::move(s));
    }

    // ---- per-source dispatch ----

    void plan_source(const fs::path& src, const fs::path& destDir) {
        const auto st = fs_.stat(src);
        if (!st) {
            issue(Severity::Error, Code::SourceMissing, src, "source does not exist", st.error());
            return;
        }
        note_volume(src.parent_path());
        switch (plan_.kind) {
        case OpKind::Delete:
            add({.kind = StepKind::Trash, .src = src, .size = st->is_dir() ? 0 : st->size, .files = 1});
            return;
        case OpKind::DeletePermanent:
            delete_tree(src, *st);
            return;
        case OpKind::Copy:
        case OpKind::Move:
            break;
        }
        auto dst = destDir / src.filename();
        if (!check_transfer(src, *st, destDir, dst)) {
            return;
        }
        if (plan_.kind == OpKind::Copy) {
            copy_item(src, dst, *st, false);
        } else if (same_volume(src, destDir)) {
            rename_item(src, dst, *st);
        } else {
            copy_item(src, dst, *st, true);
        }
    }

    // Folder-into-itself and self-overwrite checks. Returns false when the source is rejected.
    // A copy into its own folder is not an error: `dst` becomes a free "name (2)" sibling.
    bool check_transfer(const fs::path& src, const FileStat& st, const fs::path& destDir, fs::path& dst) {
        if (st.is_dir() && !st.is_symlink() && destination_within(src, destDir)) {
            const bool self = is_self(src, destDir);
            issue(Severity::Error, self ? Code::IntoSelf : Code::IntoDescendant, src,
                  self ? "cannot place a folder into itself" : "cannot place a folder into one of its subfolders");
            return false;
        }
        if (plan_.kind == OpKind::Copy && is_self(src.parent_path(), destDir)) {
            dst = unique_name(fs_, dst, st.is_dir() && !st.is_symlink());
            return true;
        }
        if (is_self(src, dst)) {
            issue(Severity::Error, Code::SelfOverwrite, src, "source and destination are the same file");
            return false;
        }
        return true;
    }

    bool is_self(const fs::path& a, const fs::path& b) {
        if (a.lexically_normal() == b.lexically_normal()) {
            return true;
        }
        const auto same = fs_.same_file(a, b);
        return same && *same;
    }

    // True if `destDir` is `src` or lies below it, by name or by file identity. A destination
    // that is itself a symlink is also checked through its target.
    bool destination_within(const fs::path& src, const fs::path& destDir) {
        std::vector<fs::path> starts{destDir.lexically_normal()};
        if (const auto resolved = resolve_link(fs_, destDir); resolved && resolved->lexically_normal() != starts[0]) {
            starts.push_back(resolved->lexically_normal());
        }
        return std::ranges::any_of(starts, [&](const fs::path& start) { return ancestry_contains(src, start); });
    }

    bool ancestry_contains(const fs::path& src, fs::path cur) {
        if (is_same_or_descendant(src.lexically_normal(), cur)) {
            return true;
        }
        for (;; cur = cur.parent_path()) {
            const auto same = fs_.same_file(src, cur);
            if (same && *same) {
                return true;
            }
            if (cur == cur.parent_path() || cur.empty()) {
                return false;
            }
        }
    }

    bool same_volume(const fs::path& src, const fs::path& destDir) {
        const auto a = fs_.volume_id(src.parent_path());
        const auto b = fs_.volume_id(destDir);
        return a && b && *a == *b;  // unknown: assume different so a copy-and-verify move is used
    }

    // ---- copy ----

    std::string identity(const fs::path& p, const FileStat& st) {
        if (st.id != 0) {
            const auto vol = fs_.volume_id(p);
            return std::to_string(vol ? *vol : 0) + ":" + std::to_string(st.id);
        }
        return "path:" + p.lexically_normal().generic_string();
    }

    void copy_item(const fs::path& src, const fs::path& dst, const FileStat& st, bool move) {
        if (cancel_.cancelled()) {
            return;
        }
        if (st.is_symlink()) {
            copy_symlink(src, dst, move);
        } else if (st.is_dir()) {
            copy_dir(src, src, dst, st, move);
        } else {
            add({.kind = StepKind::CopyFile, .src = src, .dst = dst, .size = st.size, .files = 1, .moveSource = move});
        }
    }

    void copy_symlink(const fs::path& src, const fs::path& dst, bool move) {
        const Step asLink{.kind = StepKind::CopySymlink, .src = src, .dst = dst, .files = 1, .moveSource = move};
        if (move || opt_.symlinks == SymlinkPolicy::Link) {
            add(asLink);
            return;
        }
        const auto target = resolve_link(fs_, src);
        const auto tst = target ? fs_.stat(*target) : std::unexpected(target.error());
        if (!tst) {
            issue(Severity::Warning, Code::BrokenSymlink, src, "symlink target is missing; copied as a link", tst.error());
            add(asLink);
        } else if (tst->is_dir()) {
            copy_dir(*target, src, dst, *tst, false);
        } else {
            add({.kind = StepKind::CopyFile, .src = src, .dst = dst, .size = tst->size, .files = 1});
        }
    }

    // `listPath` is where the children are read from (the resolved target for followed links),
    // `origin` the path the user named (reported on cycles).
    void copy_dir(const fs::path& listPath, const fs::path& origin, const fs::path& dst,
                  const FileStat& st, bool move) {
        const auto key = identity(listPath, st);
        if (std::ranges::find(ancestors_, key) != ancestors_.end()) {
            issue(Severity::Warning, Code::SymlinkCycle, origin, "symlink cycle; skipped");
            return;
        }
        ancestors_.push_back(key);
        add({.kind = StepKind::MakeDir, .src = origin, .dst = dst});
        const auto children = fs_.list_children(listPath);
        if (!children) {
            issue(Severity::Warning, Code::ListFailed, listPath, "cannot read folder", children.error());
        } else {
            for (const auto& child : *children) {
                const auto cst = fs_.stat(child);
                if (cst) {
                    copy_item(child, dst / child.filename(), *cst, move);
                }
            }
        }
        add({.kind = StepKind::FinishDir, .src = origin, .dst = dst, .mtime = st.mtime, .mode = st.mode});
        if (move) {
            add({.kind = StepKind::RemoveDir, .src = origin});
        }
        ancestors_.pop_back();
    }

    // ---- same-volume move ----

    Tally tally(const fs::path& p, const FileStat& st) {
        if (st.is_symlink() || !st.is_dir()) {
            return {st.is_symlink() ? 0 : st.size, 1};
        }
        Tally t;
        if (cancel_.cancelled()) {
            return t;
        }
        if (const auto children = fs_.list_children(p)) {
            for (const auto& c : *children) {
                if (const auto cst = fs_.stat(c)) {
                    const auto sub = tally(c, *cst);
                    t.bytes += sub.bytes;
                    t.files += sub.files;
                }
            }
        }
        return t;
    }

    void rename_item(const fs::path& src, const fs::path& dst, const FileStat& st) {
        const auto dstSt = fs_.stat(dst);
        const bool merge = dstSt && st.is_dir() && !st.is_symlink() && dstSt->is_dir() && !dstSt->is_symlink();
        if (!merge) {
            const auto t = tally(src, st);
            add({.kind = StepKind::Rename, .src = src, .dst = dst, .size = t.bytes, .files = t.files});
            return;
        }
        // Folder onto an existing folder: a rename cannot merge, so move the children one by one.
        if (const auto children = fs_.list_children(src)) {
            for (const auto& c : *children) {
                if (const auto cst = fs_.stat(c)) {
                    rename_item(c, dst / c.filename(), *cst);
                }
            }
        } else {
            issue(Severity::Warning, Code::ListFailed, src, "cannot read folder", children.error());
        }
        add({.kind = StepKind::RemoveDir, .src = src});
    }

    // ---- delete ----

    void delete_tree(const fs::path& p, const FileStat& st) {
        if (cancel_.cancelled()) {
            return;
        }
        // Symlinks (even to folders) are removed as links; their targets are never entered.
        if (st.is_symlink() || !st.is_dir()) {
            add({.kind = StepKind::RemoveFile, .src = p, .size = st.is_symlink() ? 0 : st.size, .files = 1});
            return;
        }
        if (const auto children = fs_.list_children(p)) {
            for (const auto& c : *children) {
                if (const auto cst = fs_.stat(c)) {
                    delete_tree(c, *cst);
                }
            }
        } else {
            issue(Severity::Warning, Code::ListFailed, p, "cannot read folder", children.error());
        }
        add({.kind = StepKind::RemoveDir, .src = p});
    }

    // ---- space ----

    void check_space(const fs::path& destDir) {
        std::uint64_t needed = 0;
        for (const auto& s : plan_.steps) {
            if (s.kind == StepKind::CopyFile) {  // renames and links need no data space
                needed += static_cast<std::uint64_t>(s.size);
            }
        }
        if (!opt_.checkSpace || needed == 0) {
            return;
        }
        const auto freeBytes = fs_.free_space(destDir);
        if (freeBytes && *freeBytes < needed) {
            issue(Severity::Error, Code::InsufficientSpace, destDir,
                  "not enough free space: " + std::to_string(needed) + " bytes needed, " +
                      std::to_string(*freeBytes) + " available");
        }
    }

    IFileSystem& fs_;
    OpOptions opt_;
    CancelToken cancel_;
    Plan plan_;
    std::size_t group_ = 0;
    std::vector<std::string> ancestors_;
    std::vector<std::uint64_t> volumes_;
};

}  // namespace

Plan make_plan(IFileSystem& fsys, OpKind kind, std::span<const fs::path> sources, const fs::path& destDir,
               const OpOptions& options, const CancelToken& cancel) {
    return Planner(fsys, kind, options, cancel).build(sources, destDir);
}

}  // namespace qc
