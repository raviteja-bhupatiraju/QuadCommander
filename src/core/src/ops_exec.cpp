#include <algorithm>
#include <cmath>
#include <random>
#include <ranges>
#include <set>

#include "qc/log.hpp"
#include "qc/ops.hpp"
#include "qc/path_util.hpp"

namespace qc {
namespace fs = std::filesystem;

namespace {
using Clock = std::chrono::steady_clock;

constexpr auto kProgressInterval = std::chrono::milliseconds(50);
// FAT stores mtimes with 2 s resolution; a copy there reads back slightly different.
constexpr std::int64_t kMtimeToleranceUs = 2'000'000;
constexpr std::uint32_t kOwnerWrite = 0200;

std::error_code errc_of(std::errc e) { return std::make_error_code(e); }

std::atomic<std::uint64_t> g_jobCounter{0};

// Part of every temporary name: two running instances copying into one folder must not share one.
std::uint32_t process_tag() {
    static const std::uint32_t tag = std::random_device{}();
    return tag;
}

enum class Kind { Done, Skipped, Failed, Cancelled, Deferred /* neither success nor failure */ };
struct Outcome {
    Kind kind = Kind::Done;
    std::error_code ec;
    std::string message;
};
Outcome done() { return {}; }
Outcome skipped() { return {Kind::Skipped, {}, {}}; }
Outcome failed(std::error_code ec, std::string msg = {}) {
    if (msg.empty()) {
        msg = ec.message();
    }
    return {Kind::Failed, ec, std::move(msg)};
}

bool in_set(const std::set<fs::path>& dirs, const fs::path& p) {
    return std::ranges::any_of(dirs, [&](const fs::path& d) { return is_same_or_descendant(d, p); });
}
}  // namespace

Plan retry_plan(const Plan& original, const JobSummary& summary) {
    Plan p;
    p.kind = original.kind;
    p.destDir = original.destDir;
    p.sources = original.sources;
    p.volumes = original.volumes;
    p.createdDirs = summary.createdDirs;
    p.redirects = summary.redirects;
    auto idx = summary.retryIndices;
    const auto& steps = original.steps;
    const auto encloses = [&](const Step& dir, const Step& s) {
        return dir.kind == StepKind::FinishDir && s.kind != StepKind::FinishDir && dir.group == s.group &&
               !s.dst.empty() && is_same_or_descendant(dir.dst, s.dst);
    };
    for (const auto i : summary.retryIndices | std::views::filter([&](std::size_t k) { return k < steps.size(); })) {
        for (std::size_t j = 0; j < steps.size(); ++j) {
            if (encloses(steps[j], steps[i])) {
                idx.push_back(j);
            }
        }
    }
    std::ranges::sort(idx);
    idx.erase(std::ranges::unique(idx).begin(), idx.end());
    for (const auto i : idx) {
        if (i < original.steps.size()) {
            p.steps.push_back(original.steps[i]);
            p.totalBytes += static_cast<std::uint64_t>(original.steps[i].size);
            p.totalFiles += original.steps[i].files;
        }
    }
    return p;
}

FileOpJob::FileOpJob(std::shared_ptr<IFileSystem> fsys, Plan plan, OpOptions options,
                     std::shared_ptr<IConflictResolver> resolver, ProgressFn onProgress)
    : fs_(std::move(fsys)), plan_(std::move(plan)), options_(options), resolver_(std::move(resolver)),
      onProgress_(std::move(onProgress)) {
    progress_.bytesTotal = plan_.totalBytes;
    progress_.filesTotal = plan_.totalFiles;
}

void FileOpJob::cancel() {
    cancelSource_.cancel();
    std::lock_guard lock(mu_);  // pairs with the wait predicate so a paused job wakes up
    cv_.notify_all();
}

void FileOpJob::pause() {
    std::lock_guard lock(mu_);
    paused_ = true;
}

void FileOpJob::resume() {
    {
        std::lock_guard lock(mu_);
        paused_ = false;
    }
    cv_.notify_all();
}

void FileOpJob::skip_current() { skipRequested_.store(true); }

bool FileOpJob::paused() const {
    std::lock_guard lock(mu_);
    return paused_;
}

Progress FileOpJob::progress() const {
    std::lock_guard lock(mu_);
    return progress_;
}

// Executes the plan on the calling thread.
class FileOpJob::Runner {
public:
    explicit Runner(FileOpJob& job) : job_(job), fs_(*job.fs_), start_(Clock::now()), lastEmit_(start_), lastSample_(start_) {
        dirtyGroups_.assign(group_count(), false);
        createdDirs_ = job.plan_.createdDirs;
        redirects_ = job.plan_.redirects;
        tag_ = ++g_jobCounter;
    }

    JobSummary run() {
        summary_.kind = job_.plan_.kind;
        set_state(JobState::Running);
        const auto& steps = job_.plan_.steps;
        bool cancelled = false;
        for (std::size_t i = 0; i < steps.size(); ++i) {
            if (!wait_if_paused()) {
                cancelled = true;
                break;
            }
            index_ = i;
            const auto out = guarded_step(steps[i]);
            account(steps[i], out);
            if (out.kind == Kind::Cancelled) {
                cancelled = true;
                break;
            }
        }
        summary_.elapsedSeconds = std::chrono::duration<double>(Clock::now() - start_).count();
        summary_.bytesDone = bytesMoved_;
        summary_.createdDirs = createdDirs_;
        summary_.redirects = redirects_;
        summary_.state = cancelled ? JobState::Cancelled
                         : summary_.failed > 0 ? JobState::CompletedWithErrors : JobState::Completed;
        set_state(summary_.state);
        return std::move(summary_);
    }

private:
    std::size_t group_count() const {
        std::size_t n = 0;
        for (const auto& s : job_.plan_.steps) {
            n = std::max(n, s.group + 1);
        }
        return n;
    }

    // ---- progress and control ----

    void set_state(JobState s) {
        {
            std::lock_guard lock(job_.mu_);
            job_.progress_.state = s;
            fill_progress_locked();
        }
        emit(true);
    }

    void fill_progress_locked() {
        auto& p = job_.progress_;
        p.bytesDone = std::min<std::uint64_t>(bytesDone_, p.bytesTotal);
        p.filesDone = filesDone_;
        p.failed = summary_.failed;
        p.skipped = summary_.skipped;
        p.current = current_;
        p.bytesPerSecond = speed_;
        p.etaSeconds = speed_ > 1.0 && p.bytesTotal >= p.bytesDone
                           ? static_cast<double>(p.bytesTotal - p.bytesDone) / speed_ : -1;
    }

    void emit(bool force) {
        const auto now = Clock::now();
        if (!force && now - lastEmit_ < kProgressInterval) {
            return;
        }
        update_speed(now);
        lastEmit_ = now;
        Progress snapshot;
        {
            std::lock_guard lock(job_.mu_);
            fill_progress_locked();
            snapshot = job_.progress_;
        }
        if (job_.onProgress_) {
            job_.onProgress_(snapshot);
        }
    }

    // Exponential moving average over sample windows of at least 100 ms.
    void update_speed(Clock::time_point now) {
        const double dt = std::chrono::duration<double>(now - lastSample_).count();
        if (dt < 0.1) {
            return;
        }
        const double instant = static_cast<double>(bytesDone_ - lastSampleBytes_) / dt;
        speed_ = speed_ == 0 ? instant : 0.3 * instant + 0.7 * speed_;
        lastSample_ = now;
        lastSampleBytes_ = bytesDone_;
    }

    // Blocks while paused. Returns false if the job was cancelled.
    bool wait_if_paused() {
        std::unique_lock lock(job_.mu_);
        if (job_.paused_ && !job_.cancelSource_.token().cancelled()) {
            job_.progress_.state = JobState::Paused;
            lock.unlock();
            emit(true);
            lock.lock();
            job_.cv_.wait(lock, [&] { return !job_.paused_ || job_.cancelSource_.token().cancelled(); });
            job_.progress_.state = JobState::Running;
            lock.unlock();
            lastSample_ = Clock::now();  // do not count the pause as slow transfer
            lastSampleBytes_ = bytesDone_;
            emit(true);
            return !job_.cancelSource_.token().cancelled();
        }
        return !job_.cancelSource_.token().cancelled();
    }

    CancelToken job_token() const { return job_.cancelSource_.token(); }

    void count_bytes(std::uint64_t n) {
        bytesDone_ += n;
        bytesMoved_ += n;
        emit(false);
    }

    // ---- bookkeeping per step ----

    void account(const Step& s, const Outcome& out) {
        switch (out.kind) {
        case Kind::Done:
            ++summary_.succeeded;
            break;
        case Kind::Skipped:
            ++summary_.skipped;
            mark_dirty(s);
            break;
        case Kind::Failed:
            ++summary_.failed;
            summary_.errors.push_back({index_, s, out.ec, out.message});
            summary_.retryIndices.push_back(index_);
            mark_dirty(s);
            log(LogLevel::Warn, "file operation failed on " + to_utf8(s.src) + ": " + out.message);
            break;
        case Kind::Cancelled:
            mark_dirty(s);
            break;
        case Kind::Deferred:
            break;
        }
        // Whatever the outcome (but a cancel), this step's bytes are no longer pending.
        const auto accounted = std::min<std::uint64_t>(stepBytes_, static_cast<std::uint64_t>(s.size));
        if (out.kind != Kind::Cancelled) {
            bytesDone_ += static_cast<std::uint64_t>(s.size) - accounted;
        }
        stepBytes_ = 0;
        filesDone_ += s.files;
        emit(false);
    }

    void mark_dirty(const Step& s) {
        if (s.group < dirtyGroups_.size()) {
            dirtyGroups_[s.group] = true;
        }
    }

    bool group_dirty(const Step& s) const { return s.group < dirtyGroups_.size() && dirtyGroups_[s.group]; }

    // ---- step execution ----

    // Worker boundary: no exception may escape a job.
    Outcome guarded_step(const Step& s) {
        try {
            current_ = s.src;
            emit(false);
            if (s.kind != StepKind::RemoveDir && in_set(skippedDirs_, s.dst.empty() ? s.src : s.dst)) {
                if (in_set(failedDirs_, s.dst)) {
                    summary_.retryIndices.push_back(index_);  // blocked by a failed parent folder
                }
                return s.files > 0 ? skipped() : Outcome{Kind::Deferred, {}, {}};
            }
            return execute(s);
        } catch (const std::exception& e) {
            return failed(errc_of(std::errc::io_error), std::string("internal error: ") + e.what());
        } catch (...) {
            return failed(errc_of(std::errc::io_error), "internal error");
        }
    }

    Outcome execute(const Step& s) {
        switch (s.kind) {
        case StepKind::MakeDir: return make_dir(s);
        case StepKind::CopyFile:
        case StepKind::CopySymlink: return copy_item(s);
        case StepKind::Rename: return rename_item(s);
        case StepKind::FinishDir: return finish_dir(s);
        case StepKind::RemoveFile: return remove_item(s, false);
        case StepKind::RemoveDir: return remove_item(s, true);
        case StepKind::Trash: {
            const auto ec = fs_.trash(s.src);
            return ec ? failed(ec) : record_done(s, s.src, false);
        }
        }
        return done();
    }

    Outcome record_done(const Step& s, const fs::path& dst, bool sourceRemoved, bool replaced = false) {
        summary_.completed.push_back({s.kind, s.src, dst, sourceRemoved, replaced});
        return done();
    }

    // Applies folder renames decided earlier by conflict resolution.
    fs::path redirected(const fs::path& dst) const {
        for (const auto& [from, to] : redirects_) {
            if (is_same_or_descendant(from, dst)) {
                return to / dst.lexically_relative(from);
            }
        }
        return dst;
    }

    // ---- conflicts ----

    struct Choice {
        enum class Act { Proceed, Skip, Cancel, Fail } act = Act::Proceed;
        fs::path dst;
        bool overwrite = false;
        std::error_code ec;
    };

    Choice resolve_conflict(const fs::path& src, const FileStat& srcSt, const fs::path& dst, const FileStat& dstSt) {
        const auto same = fs_.same_file(src, dst);
        const bool sameFile = same && *same;
        ConflictDecision decision;
        if (remembered_) {
            decision.action = *remembered_;
        } else if (job_.resolver_) {
            decision = job_.resolver_->resolve({src, dst, srcSt, dstSt, sameFile});
            if (decision.applyToAll) {
                remembered_ = decision.action;
            }
        }
        const bool srcIsDir = srcSt.is_dir() && !srcSt.is_symlink();
        const bool dstIsDir = dstSt.is_dir() && !dstSt.is_symlink();
        const auto overwrite = [&]() -> Choice {
            if (sameFile) {
                return {Choice::Act::Fail, dst, false, errc_of(std::errc::device_or_resource_busy)};
            }
            if (srcIsDir != dstIsDir) {
                return {Choice::Act::Fail, dst, false,
                        errc_of(dstIsDir ? std::errc::is_a_directory : std::errc::not_a_directory)};
            }
            return {Choice::Act::Proceed, dst, true, {}};
        };
        switch (decision.action) {
        case Resolution::Cancel:
            job_.cancelSource_.cancel();
            return {Choice::Act::Cancel, dst, false, {}};
        case Resolution::Skip: return {Choice::Act::Skip, dst, false, {}};
        case Resolution::Rename: return {Choice::Act::Proceed, unique_name(fs_, dst, srcIsDir), false, {}};
        case Resolution::Overwrite: return overwrite();
        case Resolution::KeepNewer: return srcSt.mtime > dstSt.mtime ? overwrite() : Choice{Choice::Act::Skip, dst, false, {}};
        case Resolution::KeepLarger: return srcSt.size > dstSt.size ? overwrite() : Choice{Choice::Act::Skip, dst, false, {}};
        }
        return {Choice::Act::Skip, dst, false, {}};
    }

    Outcome from_choice(const Choice& c) const {
        switch (c.act) {
        case Choice::Act::Skip: return skipped();
        case Choice::Act::Cancel: return {Kind::Cancelled, {}, "cancelled"};
        case Choice::Act::Fail: return failed(c.ec);
        case Choice::Act::Proceed: break;
        }
        return done();
    }

    // ---- folders ----

    Outcome make_dir(const Step& s) {
        const auto dst = redirected(s.dst);
        const auto existing = fs_.stat(dst);
        if (existing && existing->is_dir()) {
            return done();  // merge into the existing folder
        }
        auto target = dst;
        if (existing) {  // a non-folder is in the way
            const auto srcSt = fs_.stat(s.src);
            const auto c = resolve_conflict(s.src, srcSt ? *srcSt : FileStat{.flags = kDir}, dst, *existing);
            if (c.act != Choice::Act::Proceed || c.overwrite) {
                skippedDirs_.insert(s.dst);
                if (c.act == Choice::Act::Proceed) {  // "overwrite" a file with a folder: not possible
                    failedDirs_.insert(s.dst);
                    return failed(errc_of(std::errc::not_a_directory));
                }
                if (c.act == Choice::Act::Fail) {
                    failedDirs_.insert(s.dst);
                }
                return from_choice(c);
            }
            target = c.dst;
            redirects_.emplace_back(s.dst, target);
        }
        if (const auto ec = fs_.make_dir(target)) {
            skippedDirs_.insert(s.dst);
            failedDirs_.insert(s.dst);
            return failed(ec);
        }
        createdDirs_.insert(target);
        return record_done(s, target, false);
    }

    Outcome finish_dir(const Step& s) {
        const auto dst = redirected(s.dst);
        if (!createdDirs_.contains(dst)) {
            return done();  // never touch the attributes of a folder that already existed
        }
        // Best effort: a failure to stamp times/permissions must not fail the copy itself.
        if (s.mtime != 0) {
            (void)fs_.set_times(dst, s.mtime);
        }
        if (s.mode != 0) {
            (void)fs_.set_permissions(dst, s.mode);
        }
        return done();
    }

    Outcome remove_item(const Step& s, bool dir) {
        if (dir && group_dirty(s)) {
            summary_.retryIndices.push_back(index_);  // children were not all handled: keep the folder
            return {Kind::Deferred, {}, {}};
        }
        auto ec = fs_.remove(s.src);
        if (ec == std::errc::permission_denied && job_.options_.clearReadOnlyOnDelete) {
            ec = retry_removal_writable(s.src);
        }
        if (ec == std::errc::no_such_file_or_directory) {
            return done();  // already gone: removal is idempotent
        }
        return ec ? failed(ec) : record_done(s, {}, true);
    }

    std::error_code retry_removal_writable(const fs::path& p) {
        if (const auto st = fs_.stat(p); st && !st->is_symlink()) {
            (void)fs_.set_permissions(p, st->mode | kOwnerWrite);
            return fs_.remove(p);
        }
        return errc_of(std::errc::permission_denied);
    }

    // ---- files ----

    fs::path temp_name(const fs::path& dst) {
        return dst.parent_path() /
               (".qc-" + std::to_string(process_tag()) + "-" + std::to_string(tag_) + "-" + std::to_string(++tempCounter_) + ".part");
    }

    Outcome rename_item(const Step& s) {
        const auto srcSt = fs_.stat(s.src);
        if (!srcSt) {
            return failed(srcSt.error());
        }
        auto dst = redirected(s.dst);
        if (const auto dstSt = fs_.stat(dst)) {
            const auto c = resolve_conflict(s.src, *srcSt, dst, *dstSt);
            if (c.act != Choice::Act::Proceed) {
                return from_choice(c);
            }
            dst = c.dst;
            make_replaceable(dst, c.overwrite, *dstSt);
        }
        const auto ec = fs_.rename(s.src, dst);
        if (ec == std::errc::cross_device_link) {  // the planner trusts volume ids, which bind mounts share
            const auto out = move_tree(s, s.src, dst, *srcSt);
            return out.kind == Kind::Done ? record_done(s, dst, true) : out;
        }
        if (ec) {
            return failed(ec);
        }
        count_bytes(static_cast<std::uint64_t>(s.size));
        stepBytes_ = static_cast<std::uint64_t>(s.size);
        return record_done(s, dst, true);
    }

    // Move by copy, verify and delete when rename cannot cross volumes. A folder is created, filled
    // child by child, stamped, and removed from the source only if everything in it moved.
    Outcome move_tree(const Step& s, const fs::path& src, const fs::path& dst, const FileStat& st) {
        if (st.is_symlink() || !st.is_dir()) {
            Step t = s;
            t.kind = st.is_symlink() ? StepKind::CopySymlink : StepKind::CopyFile;
            t.src = src;
            t.moveSource = true;
            const auto out = transfer(t, st, dst, false, {});
            if (out.kind != Kind::Done) {
                return out;
            }
            const auto ec = remove_source(src);
            return ec ? failed(ec, "copied, but the source could not be removed: " + ec.message()) : done();
        }
        if (const auto ec = fs_.make_dir(dst)) {
            return failed(ec);
        }
        const auto children = fs_.list_children(src);
        if (!children) {
            return failed(children.error());
        }
        Outcome result;
        for (const auto& child : *children) {
            const auto cst = fs_.stat(child);
            const auto out = cst ? move_tree(s, child, dst / child.filename(), *cst) : failed(cst.error());
            if (out.kind == Kind::Cancelled) {
                return out;
            }
            if (out.kind != Kind::Done && result.kind == Kind::Done) {
                result = out;
            }
        }
        if (result.kind != Kind::Done) {
            return result;
        }
        if (st.mtime != 0) {
            (void)fs_.set_times(dst, st.mtime);
        }
        if (st.mode != 0) {
            (void)fs_.set_permissions(dst, st.mode);
        }
        const auto ec = remove_source(src);
        return ec ? failed(ec, "copied, but the source folder could not be removed: " + ec.message()) : done();
    }

    // Windows cannot replace a read-only file; elsewhere this is a harmless no-op.
    void make_replaceable(const fs::path& dst, bool overwrite, const FileStat& dstSt) {
        if (overwrite && (dstSt.flags & kReadOnly) && job_.options_.clearReadOnlyOnDelete) {
            (void)fs_.set_permissions(dst, dstSt.mode | kOwnerWrite);
        }
    }

    // Copy (and optionally move) of one file or symlink: build the new item under a temporary
    // name, verify it, then rename it into place so the destination is never half-written.
    Outcome copy_item(const Step& s) {
        auto srcSt = fs_.stat(s.src);
        if (!srcSt) {
            return failed(srcSt.error());
        }
        if (s.kind == StepKind::CopyFile && srcSt->is_symlink()) {
            srcSt->mode = target_mode(s.src);
        }
        auto dst = redirected(s.dst);
        bool overwrite = false;
        FileStat dstSt;
        if (const auto existing = fs_.stat(dst)) {
            dstSt = *existing;
            const auto c = resolve_conflict(s.src, *srcSt, dst, *existing);
            if (c.act != Choice::Act::Proceed) {
                return from_choice(c);
            }
            dst = c.dst;
            overwrite = c.overwrite;
        }
        if (const auto out = transfer(s, *srcSt, dst, overwrite, dstSt); out.kind != Kind::Done) {
            return out;
        }
        if (!s.moveSource) {
            return record_done(s, dst, false, overwrite);
        }
        return finish_move(s, dst);
    }

    // Builds the item under a temporary name, verifies it and renames it onto `dst`.
    Outcome transfer(const Step& s, const FileStat& srcSt, const fs::path& dst, bool overwrite, const FileStat& dstSt) {
        const auto tmp = temp_name(dst);
        const auto out = s.kind == StepKind::CopySymlink ? build_link(s, tmp) : build_file(s, srcSt, tmp);
        if (out.kind != Kind::Done) {
            discard(tmp);  // never leave a partial target behind
            return out;
        }
        make_replaceable(dst, overwrite, dstSt);
        if (const auto ec = fs_.rename(tmp, dst)) {
            discard(tmp);
            return failed(ec);
        }
        return done();
    }

    // Removes a leftover temporary file; the permissions stamped on it may have made it read-only.
    void discard(const fs::path& tmp) {
        if (fs_.remove(tmp) == std::errc::permission_denied && job_.options_.clearReadOnlyOnDelete) {
            (void)retry_removal_writable(tmp);
        }
    }

    // A followed link copies the file behind it, so it takes that file's permissions (a link's own are 0777).
    std::uint32_t target_mode(const fs::path& link) {
        if (const auto target = resolve_link(fs_, link)) {
            if (const auto st = fs_.stat(*target)) {
                return st->mode;
            }
        }
        return 0;
    }

    Outcome build_link(const Step& s, const fs::path& tmp) {
        const auto target = fs_.read_symlink(s.src);
        if (!target) {
            return failed(target.error());
        }
        const auto ec = fs_.create_symlink(*target, tmp);
        return ec ? failed(ec) : done();
    }

    Outcome build_file(const Step& s, const FileStat& srcSt, const fs::path& tmp) {
        std::uint64_t copied = 0;
        job_.skipRequested_.store(false);  // a "skip" aimed at an earlier file must not hit this one
        CancelSource item(job_token());
        const auto progress = [&](std::uint64_t n) {
            copied += n;
            stepBytes_ += n;
            count_bytes(n);
            if (job_.skipRequested_.exchange(false)) {
                item.cancel();
            }
            (void)wait_if_paused();  // a cancel while paused is seen by the next chunk check
        };
        const auto ec = fs_.copy_file_data(s.src, tmp, progress, item.token());
        if (ec == std::errc::operation_canceled) {
            return job_token().cancelled() ? Outcome{Kind::Cancelled, ec, "cancelled"} : skipped();
        }
        if (ec) {
            return failed(ec);
        }
        // Preserve timestamps and permissions on the temporary file, before it becomes visible.
        // Failures are tolerated (e.g. FAT, foreign owners); verification below only compares
        // times when they were applied.
        const bool timesSet = srcSt.mtime == 0 || !fs_.set_times(tmp, srcSt.mtime);
        if (srcSt.mode != 0) {
            (void)fs_.set_permissions(tmp, srcSt.mode);
        }
        return verify(s, srcSt, tmp, copied, timesSet);
    }

    Outcome verify(const Step& s, const FileStat& srcBefore, const fs::path& tmp, std::uint64_t copied, bool timesSet) {
        const auto dstSt = fs_.stat(tmp);
        if (!dstSt) {
            return failed(dstSt.error());
        }
        if (static_cast<std::uint64_t>(dstSt->size) != copied) {
            return failed(errc_of(std::errc::io_error), "copy verification failed: size mismatch");
        }
        if (!s.moveSource) {
            return done();
        }
        // A move deletes the source, so it must be unchanged and the copy must match it exactly.
        const auto srcAfter = fs_.stat(s.src);
        const bool srcStable = srcAfter && srcAfter->size == srcBefore.size && srcAfter->mtime == srcBefore.mtime;
        const bool timesMatch = !timesSet || srcBefore.mtime == 0 ||
                                std::abs(dstSt->mtime - srcBefore.mtime) <= kMtimeToleranceUs;
        if (!srcStable || dstSt->size != srcBefore.size || !timesMatch) {
            return failed(errc_of(std::errc::io_error), "move verification failed; source kept");
        }
        return done();
    }

    std::error_code remove_source(const fs::path& p) {
        auto ec = fs_.remove(p);
        if (ec == std::errc::permission_denied && job_.options_.clearReadOnlyOnDelete) {
            ec = retry_removal_writable(p);
        }
        return ec;
    }

    Outcome finish_move(const Step& s, const fs::path& dst) {
        if (const auto ec = remove_source(s.src)) {
            return failed(ec, "copied, but the source could not be removed: " + ec.message());
        }
        return record_done(s, dst, true);
    }

    FileOpJob& job_;
    IFileSystem& fs_;
    JobSummary summary_;
    Clock::time_point start_, lastEmit_, lastSample_;
    std::uint64_t lastSampleBytes_ = 0;
    double speed_ = 0;
    std::uint64_t bytesDone_ = 0, bytesMoved_ = 0, filesDone_ = 0, stepBytes_ = 0;
    fs::path current_;
    std::size_t index_ = 0;
    std::uint64_t tag_ = 0, tempCounter_ = 0;
    std::vector<bool> dirtyGroups_;
    std::set<fs::path> skippedDirs_, failedDirs_, createdDirs_;
    std::vector<std::pair<fs::path, fs::path>> redirects_;
    std::optional<Resolution> remembered_;
};

JobSummary FileOpJob::run() {
    try {
        return Runner(*this).run();
    } catch (const std::exception& e) {
        log(LogLevel::Error, std::string("file operation aborted: ") + e.what());
    } catch (...) {
        log(LogLevel::Error, "file operation aborted");
    }
    JobSummary s;
    s.kind = plan_.kind;
    s.state = JobState::CompletedWithErrors;
    return s;
}

}  // namespace qc
