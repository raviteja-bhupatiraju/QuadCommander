// File operations: planning (what to do, safety checks) and execution (one cancellable job).
// Planning only reads the filesystem; execution mutates it through IFileSystem.
#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <system_error>
#include <vector>

#include "qc/cancel.hpp"
#include "qc/filesystem.hpp"

namespace qc {

enum class OpKind { Copy, Move, Delete /* to trash */, DeletePermanent };
// How a symlink inside a copied tree is copied: as a link, or as what it points to.
// (Moves always keep links as links.)
enum class SymlinkPolicy { Link, Target };

struct OpOptions {
    SymlinkPolicy symlinks = SymlinkPolicy::Link;
    bool checkSpace = true;  // reject up front when the destination volume lacks free space
    // Windows refuses to delete read-only files: clear the attribute and retry. Off elsewhere,
    // where permissions of the file do not gate removal and chmod would be a needless side effect.
#ifdef _WIN32
    bool clearReadOnlyOnDelete = true;
#else
    bool clearReadOnlyOnDelete = false;
#endif
};

enum class StepKind { MakeDir, CopyFile, CopySymlink, Rename, FinishDir, RemoveFile, RemoveDir, Trash };

struct Step {
    StepKind kind = StepKind::CopyFile;
    std::filesystem::path src{};  // `{}` initializers keep designated-init callers warning-free
    std::filesystem::path dst{};
    std::int64_t size = 0;   // bytes this step accounts for in progress
    std::uint64_t files = 0; // files this step accounts for in progress
    std::int64_t mtime = 0;  // FinishDir: times and permissions to stamp on the new directory
    std::uint32_t mode = 0;
    std::size_t group = 0;   // index of the top-level source this step belongs to
    bool moveSource = false; // Copy*: delete the source after a verified copy
};

struct PlanIssue {
    enum class Severity { Warning, Error };
    enum class Code {
        SourceMissing, DestinationInvalid, IntoSelf, IntoDescendant, SelfOverwrite,
        InsufficientSpace, SymlinkCycle, BrokenSymlink, ListFailed
    };
    Severity severity = Severity::Error;
    Code code = Code::SourceMissing;
    std::filesystem::path path;
    std::error_code ec;
    std::string message;
};

struct Plan {
    OpKind kind = OpKind::Copy;
    std::filesystem::path destDir;
    std::vector<std::filesystem::path> sources;
    std::vector<Step> steps;
    std::uint64_t totalBytes = 0;
    std::uint64_t totalFiles = 0;
    std::vector<std::uint64_t> volumes;  // sorted, unique: every volume the job touches
    std::vector<PlanIssue> issues;
    // Set by retry_plan() from the earlier run: folders it created (their FinishDir still stamps
    // them) and the folder renames conflict resolution decided.
    std::set<std::filesystem::path> createdDirs;
    std::vector<std::pair<std::filesystem::path, std::filesystem::path>> redirects;

    // Errors forbid running the plan; warnings are for display.
    bool has_errors() const;
};

// Walks the trees via `fs` (never following symlinks except under SymlinkPolicy::Target, with
// cycle detection) and returns a flat step list plus safety findings. For Delete kinds `destDir`
// is ignored. Stops early (partial plan) when cancelled.
Plan make_plan(IFileSystem& fs, OpKind kind, std::span<const std::filesystem::path> sources,
               const std::filesystem::path& destDir, const OpOptions& options = {},
               const CancelToken& cancel = {});

// "name (2).ext", "name (3).ext", ... : the first sibling name of `dst` that does not exist.
// Directories (isDir) are numbered without splitting an extension.
std::filesystem::path unique_name(IFileSystem& fs, const std::filesystem::path& dst, bool isDir);

// ---- conflicts ---------------------------------------------------------------------------

enum class Resolution { Overwrite, Skip, Rename, KeepNewer, KeepLarger, Cancel };

struct ConflictInfo {
    std::filesystem::path srcPath, dstPath;
    FileStat src, dst;
    bool sameFile = false;  // both names are one file: Overwrite/KeepNewer/KeepLarger will fail
};

struct ConflictDecision {
    Resolution action = Resolution::Skip;
    bool applyToAll = false;  // reuse `action` for every later conflict in this job
};

// Called on the worker thread running the job; an interactive implementation may block
// (e.g. on a UI dialog) and should return Cancel if the job is cancelled meanwhile.
class IConflictResolver {
public:
    virtual ~IConflictResolver() = default;
    virtual ConflictDecision resolve(const ConflictInfo& info) = 0;
};

// Always answers the same way (UI "overwrite all" shortcuts, tests).
class FixedResolver final : public IConflictResolver {
public:
    explicit FixedResolver(Resolution r) : decision_{r, false} {}
    ConflictDecision resolve(const ConflictInfo&) override { return decision_; }

private:
    ConflictDecision decision_;
};

// ---- execution ---------------------------------------------------------------------------

enum class JobState { Pending, Running, Paused, Completed, CompletedWithErrors, Cancelled };
bool is_finished(JobState s);

struct Progress {
    JobState state = JobState::Pending;
    std::uint64_t bytesDone = 0, bytesTotal = 0;
    std::uint64_t filesDone = 0, filesTotal = 0;
    std::filesystem::path current;
    double bytesPerSecond = 0;
    double etaSeconds = -1;  // < 0: unknown
    std::uint64_t failed = 0, skipped = 0;
};

struct ItemError {
    std::size_t stepIndex = 0;
    Step step;
    std::error_code ec;
    std::string message;
};

// Something the job actually changed, in execution order (feeds the undo journal).
struct DoneItem {
    StepKind kind = StepKind::CopyFile;
    std::filesystem::path src, dst;
    bool sourceRemoved = false;
    bool replaced = false;  // dst existed before and was overwritten
};

struct JobSummary {
    OpKind kind = OpKind::Copy;
    JobState state = JobState::Pending;
    std::uint64_t succeeded = 0, skipped = 0, failed = 0;
    std::uint64_t bytesDone = 0;
    double elapsedSeconds = 0;
    std::vector<ItemError> errors;
    std::vector<DoneItem> completed;
    // Plan steps worth running again: failed, blocked by a failed parent folder, or whose source
    // folder removal was deferred. Feed to retry_plan().
    std::vector<std::size_t> retryIndices;
    std::set<std::filesystem::path> createdDirs;  // folders this run created (see Plan::createdDirs)
    std::vector<std::pair<std::filesystem::path, std::filesystem::path>> redirects;
};

// A plan holding only the steps of `original` that `summary` marks for retry, plus the FinishDir
// of every folder around them so its times and permissions are stamped after the retried content.
Plan retry_plan(const Plan& original, const JobSummary& summary);

class FileOpJob {
public:
    using ProgressFn = std::function<void(const Progress&)>;

    // `resolver` may be null: every conflict is then skipped.
    FileOpJob(std::shared_ptr<IFileSystem> fs, Plan plan, OpOptions options,
              std::shared_ptr<IConflictResolver> resolver, ProgressFn onProgress = {});

    // Synchronous; call once, from the worker thread. Never throws. Per-item failures are
    // recorded and the job continues. Nothing is ever elevated.
    JobSummary run();

    // Thread-safe controls.
    void cancel();
    void pause();
    void resume();
    void skip_current();  // abandons the file being copied (its partial target is removed)
    bool paused() const;
    Progress progress() const;
    const Plan& plan() const noexcept { return plan_; }

private:
    class Runner;
    friend class Runner;

    std::shared_ptr<IFileSystem> fs_;
    Plan plan_;
    OpOptions options_;
    std::shared_ptr<IConflictResolver> resolver_;
    ProgressFn onProgress_;

    CancelSource cancelSource_;
    std::atomic<bool> skipRequested_{false};
    mutable std::mutex mu_;  // guards paused_ and progress_
    std::condition_variable cv_;
    bool paused_ = false;
    Progress progress_;
};

}  // namespace qc
