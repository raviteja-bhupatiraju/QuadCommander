// Thread-safe multicast callback. Slots run on the emitting thread, with no lock held, so a
// slot may connect/disconnect (even itself) or emit again. A slot disconnected concurrently
// may still receive one in-flight emission.
#pragma once
#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace qc {

template <class... Args>
class Signal {
public:
    using Slot = std::function<void(Args...)>;
    using Id = std::uint64_t;

    Id connect(Slot slot) {
        std::lock_guard lock(mu_);
        slots_.emplace_back(++nextId_, std::make_shared<Slot>(std::move(slot)));
        return nextId_;
    }

    void disconnect(Id id) {
        std::lock_guard lock(mu_);
        std::erase_if(slots_, [&](const auto& s) { return s.first == id; });
    }

    void emit(Args... args) const {
        std::vector<std::shared_ptr<Slot>> snapshot;
        {
            std::lock_guard lock(mu_);
            for (const auto& s : slots_) {
                snapshot.push_back(s.second);
            }
        }
        for (const auto& s : snapshot) {
            (*s)(args...);
        }
    }

private:
    mutable std::mutex mu_;
    std::vector<std::pair<Id, std::shared_ptr<Slot>>> slots_;
    Id nextId_ = 0;
};

}  // namespace qc
