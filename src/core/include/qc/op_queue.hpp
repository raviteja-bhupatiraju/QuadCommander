// Runs file-operation jobs on a ThreadPool: jobs that touch a common volume run one after the
// other (in submission order), jobs on disjoint volumes run in parallel up to the pool size.
#pragma once
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "qc/ops.hpp"
#include "qc/signal.hpp"
#include "qc/thread_pool.hpp"

namespace qc {

using JobId = std::uint64_t;

struct JobInfo {
    JobId id = 0;
    std::string title;
    OpKind kind = OpKind::Copy;
    JobState state = JobState::Pending;
    std::vector<std::uint64_t> volumes;
    Progress progress;
};

class OperationQueue {
public:
    // The pool must outlive the queue. Note: the queue holds a pool thread while a job runs.
    explicit OperationQueue(ThreadPool& pool, std::size_t keepFinished = 64);
    // Cancels every job and waits for the running ones to wind down.
    ~OperationQueue();
    OperationQueue(const OperationQueue&) = delete;
    OperationQueue& operator=(const OperationQueue&) = delete;

    JobId enqueue(std::string title, Plan plan, OpOptions options, std::shared_ptr<IFileSystem> fs,
                  std::shared_ptr<IConflictResolver> resolver);

    // Per-job controls; false if the job is unknown or already finished.
    bool cancel(JobId id);
    bool pause(JobId id);
    bool resume(JobId id);
    bool skip_current(JobId id);
    // Enqueues a new job for the failed/blocked items of a finished job.
    std::optional<JobId> retry_failed(JobId id);

    std::vector<JobInfo> jobs() const;  // queued, running and recently finished, oldest first
    std::optional<JobSummary> summary(JobId id) const;
    // Blocks until nothing is queued or running (tests, shutdown).
    void wait_idle();

    // Emitted on worker threads (or on the caller's thread for a job cancelled while queued):
    // marshal to the UI thread in the slot.
    Signal<const JobInfo&> on_added;
    Signal<JobId, const Progress&> on_progress;
    Signal<JobId, const JobSummary&> on_finished;

private:
    struct Entry {
        JobInfo info;
        std::shared_ptr<FileOpJob> job;
        std::shared_ptr<IFileSystem> fs;
        std::shared_ptr<IConflictResolver> resolver;
        OpOptions options;
        std::shared_ptr<const JobSummary> summary;  // shared with on_finished listeners: never copied
    };

    void schedule_locked();
    void run_job(JobId id);
    void finish(JobId id, JobSummary summary);
    void trim_finished_locked();
    std::shared_ptr<FileOpJob> running_job(JobId id) const;

    ThreadPool& pool_;
    std::size_t keepFinished_;
    mutable std::mutex mu_;
    std::condition_variable idleCv_;
    std::map<JobId, Entry> entries_;
    std::vector<JobId> waiting_;
    std::vector<std::uint64_t> busyVolumes_;
    std::size_t active_ = 0;  // submitted to the pool and not yet fully wound down
    JobId nextId_ = 0;
};

}  // namespace qc
