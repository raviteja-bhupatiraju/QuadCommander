#include "qc/thread_pool.hpp"

#include <algorithm>
#include <exception>
#include <string>

#include "qc/log.hpp"

namespace qc {

unsigned ThreadPool::default_threads() {
    return std::clamp(std::thread::hardware_concurrency(), 2U, 8U);
}

ThreadPool::ThreadPool(unsigned threads) {
    workers_.reserve(threads);
    for (unsigned i = 0; i < threads; ++i) {
        workers_.emplace_back([this] { run(); });
    }
}

ThreadPool::~ThreadPool() {
    {
        std::lock_guard lock(mu_);
        stop_ = true;
    }
    work_cv_.notify_all();
    for (auto& w : workers_) {
        w.join();
    }
}

void ThreadPool::submit(Task task) {
    {
        std::lock_guard lock(mu_);
        queue_.push_back(std::move(task));
    }
    work_cv_.notify_one();
}

void ThreadPool::wait_idle() {
    std::unique_lock lock(mu_);
    idle_cv_.wait(lock, [this] { return queue_.empty() && active_ == 0; });
}

bool ThreadPool::wait_idle_for(std::chrono::milliseconds limit) {
    std::unique_lock lock(mu_);
    return idle_cv_.wait_for(lock, limit, [this] { return queue_.empty() && active_ == 0; });
}

void ThreadPool::run() {
    for (;;) {
        Task task;
        {
            std::unique_lock lock(mu_);
            work_cv_.wait(lock, [this] { return stop_ || !queue_.empty(); });
            if (queue_.empty()) {
                return;  // stop_ is set and nothing is left to drain
            }
            task = std::move(queue_.front());
            queue_.pop_front();
            ++active_;
        }
        // Worker entry boundary: nothing may escape.
        try {
            task();
        } catch (const std::exception& e) {
            log(LogLevel::Error, std::string("worker task threw: ") + e.what());
        } catch (...) {
            log(LogLevel::Error, "worker task threw a non-standard exception");
        }
        {
            std::lock_guard lock(mu_);
            --active_;
            if (queue_.empty() && active_ == 0) {
                idle_cv_.notify_all();
            }
        }
    }
}

}  // namespace qc
