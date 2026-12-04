// A single bounded worker pool. Tasks must not throw; anything that escapes is logged and dropped.
#pragma once
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace qc {

class ThreadPool {
public:
    using Task = std::function<void()>;

    explicit ThreadPool(unsigned threads = default_threads());
    ~ThreadPool();
    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    void submit(Task task);
    // Blocks until the queue is empty and no task is running (tests, shutdown).
    void wait_idle();
    // Like wait_idle, but gives up after `limit` (a task stuck on a dead network share must not block exit).
    bool wait_idle_for(std::chrono::milliseconds limit);
    unsigned size() const noexcept { return static_cast<unsigned>(workers_.size()); }

    static unsigned default_threads();

private:
    void run();

    std::mutex mu_;
    std::condition_variable work_cv_, idle_cv_;
    std::deque<Task> queue_;
    unsigned active_ = 0;
    bool stop_ = false;
    std::vector<std::thread> workers_;
};

}  // namespace qc
