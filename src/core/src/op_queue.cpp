#include "qc/op_queue.hpp"

#include <algorithm>

#include "qc/log.hpp"

namespace qc {
namespace {
// A plan with unknown volumes still serializes with other unknown-volume jobs (key 0).
std::vector<std::uint64_t> volume_keys(const std::vector<std::uint64_t>& v) {
    return v.empty() ? std::vector<std::uint64_t>{0} : v;
}

bool intersects(const std::vector<std::uint64_t>& a, const std::vector<std::uint64_t>& b) {
    return std::ranges::any_of(a, [&](std::uint64_t x) { return std::ranges::find(b, x) != b.end(); });
}

template <class F>
void guarded(F&& f) {  // slots are user code; they must not break the queue's bookkeeping
    try {
        f();
    } catch (const std::exception& e) {
        log(LogLevel::Error, std::string("queue listener threw: ") + e.what());
    } catch (...) {
        log(LogLevel::Error, "queue listener threw");
    }
}
}  // namespace

OperationQueue::OperationQueue(ThreadPool& pool, std::size_t keepFinished)
    : pool_(pool), keepFinished_(keepFinished) {}

OperationQueue::~OperationQueue() {
    std::vector<JobId> ids;
    {
        std::lock_guard lock(mu_);
        for (const auto& [id, e] : entries_) {
            if (!is_finished(e.info.state)) {
                ids.push_back(id);
            }
        }
    }
    for (const auto id : ids) {
        cancel(id);
    }
    wait_idle();
}

JobId OperationQueue::enqueue(std::string title, Plan plan, OpOptions options, std::shared_ptr<IFileSystem> fs,
                              std::shared_ptr<IConflictResolver> resolver) {
    JobInfo info;
    JobId id = 0;
    {
        std::lock_guard lock(mu_);
        id = ++nextId_;
        info = {id, std::move(title), plan.kind, JobState::Pending, volume_keys(plan.volumes), {}};
        info.progress.bytesTotal = plan.totalBytes;
        info.progress.filesTotal = plan.totalFiles;
        Entry e;
        e.info = info;
        e.fs = fs;
        e.resolver = resolver;
        e.options = options;
        e.job = std::make_shared<FileOpJob>(std::move(fs), std::move(plan), options, std::move(resolver),
                                            [this, id](const Progress& p) {
                                                {
                                                    std::lock_guard l(mu_);
                                                    if (const auto it = entries_.find(id); it != entries_.end()) {
                                                        it->second.info.progress = p;
                                                        // The final state is set by finish(): an entry
                                                        // marked finished earlier could be trimmed
                                                        // while its job is still winding down.
                                                        if (!is_finished(p.state)) {
                                                            it->second.info.state = p.state;
                                                        }
                                                    }
                                                }
                                                guarded([&] { on_progress.emit(id, p); });
                                            });
        entries_.emplace(id, std::move(e));
        waiting_.push_back(id);
    }
    guarded([&] { on_added.emit(info); });
    {
        std::lock_guard lock(mu_);
        schedule_locked();
    }
    return id;
}

// Starts every waiting job whose volumes are free, in order: a job never overtakes an earlier
// waiting job that needs one of the same volumes.
void OperationQueue::schedule_locked() {
    auto blocked = busyVolumes_;
    std::vector<JobId> stillWaiting;
    for (const auto id : waiting_) {
        auto& e = entries_.at(id);
        if (intersects(e.info.volumes, blocked)) {
            blocked.insert(blocked.end(), e.info.volumes.begin(), e.info.volumes.end());
            stillWaiting.push_back(id);
            continue;
        }
        blocked.insert(blocked.end(), e.info.volumes.begin(), e.info.volumes.end());
        busyVolumes_.insert(busyVolumes_.end(), e.info.volumes.begin(), e.info.volumes.end());
        e.info.state = JobState::Running;
        ++active_;
        pool_.submit([this, id] { run_job(id); });
    }
    waiting_ = std::move(stillWaiting);
}

void OperationQueue::run_job(JobId id) {
    const auto job = running_job(id);
    JobSummary summary = job->run();
    finish(id, std::move(summary));
}

std::shared_ptr<FileOpJob> OperationQueue::running_job(JobId id) const {
    std::lock_guard lock(mu_);
    return entries_.at(id).job;
}

void OperationQueue::finish(JobId id, JobSummary summary) {
    const auto done = std::make_shared<const JobSummary>(std::move(summary));
    {
        std::lock_guard lock(mu_);
        auto& e = entries_.at(id);
        e.info.state = done->state;
        e.summary = done;
        for (const auto v : e.info.volumes) {
            busyVolumes_.erase(std::ranges::find(busyVolumes_, v));
        }
        trim_finished_locked();
        schedule_locked();
    }
    guarded([&] { on_finished.emit(id, *done); });
    std::lock_guard lock(mu_);
    --active_;
    idleCv_.notify_all();
}

void OperationQueue::trim_finished_locked() {
    std::size_t finished = 0;
    for (const auto& [id, e] : entries_) {
        finished += is_finished(e.info.state) ? 1 : 0;
    }
    for (auto it = entries_.begin(); it != entries_.end() && finished > keepFinished_;) {
        if (is_finished(it->second.info.state)) {
            it = entries_.erase(it);
            --finished;
        } else {
            ++it;
        }
    }
}

bool OperationQueue::cancel(JobId id) {
    std::optional<JobSummary> cancelledWhileQueued;
    {
        std::lock_guard lock(mu_);
        const auto it = entries_.find(id);
        if (it == entries_.end() || is_finished(it->second.info.state)) {
            return false;
        }
        if (const auto w = std::ranges::find(waiting_, id); w != waiting_.end()) {
            waiting_.erase(w);
            JobSummary s;
            s.kind = it->second.info.kind;
            s.state = JobState::Cancelled;
            it->second.info.state = JobState::Cancelled;
            it->second.summary = std::make_shared<const JobSummary>(s);
            cancelledWhileQueued = s;
            schedule_locked();  // later jobs may no longer be blocked behind this one
        } else {
            it->second.job->cancel();
        }
    }
    if (cancelledWhileQueued) {
        guarded([&] { on_finished.emit(id, *cancelledWhileQueued); });
        idleCv_.notify_all();
    }
    return true;
}

bool OperationQueue::pause(JobId id) {
    std::lock_guard lock(mu_);
    const auto it = entries_.find(id);
    if (it == entries_.end() || is_finished(it->second.info.state)) {
        return false;
    }
    it->second.job->pause();
    return true;
}

bool OperationQueue::resume(JobId id) {
    std::lock_guard lock(mu_);
    const auto it = entries_.find(id);
    if (it == entries_.end() || is_finished(it->second.info.state)) {
        return false;
    }
    it->second.job->resume();
    return true;
}

bool OperationQueue::skip_current(JobId id) {
    std::lock_guard lock(mu_);
    const auto it = entries_.find(id);
    if (it == entries_.end() || is_finished(it->second.info.state)) {
        return false;
    }
    it->second.job->skip_current();
    return true;
}

std::optional<JobId> OperationQueue::retry_failed(JobId id) {
    Plan plan;
    Entry copy;
    {
        std::lock_guard lock(mu_);
        const auto it = entries_.find(id);
        if (it == entries_.end() || !it->second.summary || it->second.summary->retryIndices.empty()) {
            return std::nullopt;
        }
        plan = retry_plan(it->second.job->plan(), *it->second.summary);
        copy.info.title = it->second.info.title + " (retry)";
        copy.fs = it->second.fs;
        copy.resolver = it->second.resolver;
        copy.options = it->second.options;
    }
    return enqueue(std::move(copy.info.title), std::move(plan), copy.options, std::move(copy.fs), std::move(copy.resolver));
}

std::vector<JobInfo> OperationQueue::jobs() const {
    std::lock_guard lock(mu_);
    std::vector<JobInfo> out;
    for (const auto& [id, e] : entries_) {
        out.push_back(e.info);
    }
    return out;
}

std::optional<JobSummary> OperationQueue::summary(JobId id) const {
    std::lock_guard lock(mu_);
    const auto it = entries_.find(id);
    return it == entries_.end() || !it->second.summary ? std::nullopt : std::optional(*it->second.summary);
}

void OperationQueue::wait_idle() {
    std::unique_lock lock(mu_);
    idleCv_.wait(lock, [&] { return waiting_.empty() && active_ == 0; });
}

}  // namespace qc
