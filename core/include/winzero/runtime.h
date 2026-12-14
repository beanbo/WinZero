#pragma once
#include "winzero/base.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <span>

namespace wz {

// Synchronous barrier. The caller owns the operation and can inject its own scheduler.
using Partition = std::function<void(size_t, size_t, std::stop_token)>;
struct Executor {
    virtual ~Executor() = default;
    virtual bool Run(size_t count, const Partition&, std::stop_token = {}) = 0;
};
class WindowsExecutor final : public Executor {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    explicit WindowsExecutor(unsigned workers = 1);
    ~WindowsExecutor();
    bool Run(size_t count, const Partition&, std::stop_token = {}) override;
};

class Scratch {
    std::vector<std::byte> bytes_;
    size_t cursor_ = 0;
public:
    explicit Scratch(size_t capacity) : bytes_(capacity) {}
    void Reset() { cursor_ = 0; }
    std::span<std::byte> Take(size_t bytes) {
        if (bytes > bytes_.size()-cursor_) return {};
        auto result = std::span(bytes_).subspan(cursor_,bytes);
        cursor_ += bytes;
        return result;
    }
};

// The return value is the number of steps to perform. Unserved work remains debt.
class FixedStep {
    int64_t period_, pending_ = 0;
public:
    explicit FixedStep(std::chrono::nanoseconds step);
    uint64_t Advance(std::chrono::nanoseconds elapsed, uint64_t budget);
    uint64_t Debt() const { return pending_/period_; }
};

template<class T, size_t N = 3>
class Snapshots {
    static_assert(N >= 2);
    struct Slot { T value{}; uint64_t generation = 0; };
    std::array<std::shared_ptr<Slot>,N> slots_;
    size_t next_ = 0;
    uint64_t generation_ = 0;
    std::mutex mutex_;
public:
    Snapshots() { for (auto& s : slots_) s = std::make_shared<Slot>(); }
    // Held leases never get overwritten. A full ring drops visual samples only.
    uint64_t Publish(const T& value) {
        std::lock_guard lock(mutex_);
        for (size_t i=0; i<N; ++i) {
            auto& slot = slots_[next_];
            next_ = (next_+1)%N;
            if (slot.use_count()!=1) continue;
            slot->value = value;
            return slot->generation = ++generation_;
        }
        return 0;
    }
    std::shared_ptr<const T> Acquire(uint64_t id) {
        std::lock_guard lock(mutex_);
        for (auto& slot : slots_) if (id && slot->generation==id) return {slot,&slot->value};
        return {};
    }
};

struct TraceEvent {
    uint64_t tick, frame, command, thread, wait_ns, objects, bytes, allocations, evictions;
};
class TraceBuffer {
    std::span<TraceEvent> storage_;
    size_t size_ = 0, dropped_ = 0;
public:
    explicit TraceBuffer(std::span<TraceEvent> storage = {}) : storage_(storage) {}
    void Record(TraceEvent event) {
        if (storage_.empty()) return;
        if (size_<storage_.size()) storage_[size_++] = event;
        else ++dropped_;
    }
    auto Events() const { return storage_.first(size_); }
    auto Dropped() const { return dropped_; }
};
}  // namespace wz
