#pragma once
#include <condition_variable>
#include <functional>
#include <mutex>
#include <stop_token>
#include <utility>

namespace viewer {
// One worker per independent blocking operation. A new demand supersedes queued work.
// Stop callbacks are invoked outside the lock. The window owns the actual jthreads.
class Lane {
    using Work=std::move_only_function<void(std::stop_token)>;
    std::condition_variable_any wake_;
    std::mutex guard_;
    Work pending_;
    std::stop_source current_;
public:
    void Submit(Work work) {
        std::stop_source previous(std::nostopstate);
        {
            std::lock_guard lock(guard_);
            previous=std::exchange(current_,std::stop_source{});
            // Destroy the superseded captures after releasing guard_. They can re-enter Submit.
            pending_.swap(work);
        }
        previous.request_stop();
        wake_.notify_one();
    }
    void Cancel() { Submit({}); }
    void Run(std::stop_token exit) {
        std::stop_callback stop(exit,[&]{ Cancel(); });
        while (!exit.stop_requested()) {
            Work job;
            std::stop_token token;
            {
                std::unique_lock lock(guard_);
                if (!wake_.wait(lock,exit,[&]{ return !!pending_; }) || exit.stop_requested()) return;
                job=std::move(pending_);
                pending_={};
                token=current_.get_token();
            }
            job(token);
        }
    }
};
}  // namespace viewer
