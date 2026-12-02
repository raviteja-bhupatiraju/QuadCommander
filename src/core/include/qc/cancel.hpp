// Cooperative cancellation: a source flips a shared flag, tokens observe it.
// A source may be created as a child of a token: it reads as cancelled when it, or any
// ancestor, was cancelled (used to abort one item without cancelling the whole job).
#pragma once
#include <atomic>
#include <memory>

namespace qc {

class CancelSource;

class CancelToken {
public:
    CancelToken() = default;  // a default token is never cancelled
    bool cancelled() const noexcept {
        for (auto* s = state_.get(); s; s = s->parent.get()) {
            if (s->flag.load(std::memory_order_relaxed)) {
                return true;
            }
        }
        return false;
    }

private:
    friend class CancelSource;
    struct State {
        std::atomic<bool> flag{false};
        std::shared_ptr<State> parent;
    };
    explicit CancelToken(std::shared_ptr<State> s) : state_(std::move(s)) {}
    std::shared_ptr<State> state_;
};

class CancelSource {
public:
    CancelSource() : state_(std::make_shared<CancelToken::State>()) {}
    explicit CancelSource(const CancelToken& parent) : CancelSource() { state_->parent = parent.state_; }
    CancelToken token() const { return CancelToken(state_); }
    void cancel() noexcept { state_->flag.store(true, std::memory_order_relaxed); }

private:
    std::shared_ptr<CancelToken::State> state_;
};

}  // namespace qc
