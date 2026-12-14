#include "winzero/runtime.h"
#include <windows.h>
#include <atomic>
#include <stdexcept>

namespace wz {
struct WindowsExecutor::Impl {
    unsigned workers;
    PTP_WORK work = nullptr;
    std::atomic<size_t> next{};
    std::atomic<bool> failed{};
    const Partition* fn = nullptr;
    size_t count = 0, chunk = 1;
    std::stop_token cancel;

    static VOID CALLBACK Execute(PTP_CALLBACK_INSTANCE, void* context, PTP_WORK) noexcept {
        auto& self = *static_cast<Impl*>(context);
        while (!self.cancel.stop_requested() && !self.failed) {
            auto part = self.next.fetch_add(1);
            if (part >= self.workers || part > (self.count-1)/self.chunk) return;
            size_t start = part*self.chunk;
            try {
                (*self.fn)(start,start+std::min(self.chunk,self.count-start),self.cancel);
            } catch (...) { self.failed = true; }
        }
    }
};

WindowsExecutor::WindowsExecutor(unsigned workers) : impl_(std::make_unique<Impl>()) {
    impl_->workers = std::clamp(workers,1u,64u);
    if (impl_->workers > 1) {
        impl_->work = CreateThreadpoolWork(Impl::Execute,impl_.get(),nullptr);
        if (!impl_->work) throw std::runtime_error("Thread pool unavailable");
    }
}
WindowsExecutor::~WindowsExecutor() {
    if (impl_->work) CloseThreadpoolWork(impl_->work);
}
bool WindowsExecutor::Run(size_t count, const Partition& fn, std::stop_token stop) {
    if (!fn || stop.stop_requested()) return false;
    if (!count) return true;
    auto& p = *impl_;
    p.count = count;
    p.chunk = 1+(count-1)/p.workers;
    p.fn = &fn;
    p.cancel = stop;
    p.next = 0;
    p.failed = false;
    for (size_t i=1;i<std::min<size_t>(count,p.workers);++i) SubmitThreadpoolWork(p.work);
    Impl::Execute(nullptr,&p,nullptr);
    if (p.work) WaitForThreadpoolWorkCallbacks(p.work,FALSE);
    p.fn = nullptr;
    return !p.failed && !stop.stop_requested();
}

FixedStep::FixedStep(std::chrono::nanoseconds step) : period_(step.count()) {
    if (period_<=0) throw std::invalid_argument("Invalid step");
}
uint64_t FixedStep::Advance(std::chrono::nanoseconds elapsed, uint64_t budget) {
    if (elapsed.count()<0 || elapsed.count()>INT64_MAX-pending_) throw std::overflow_error("Invalid interval");
    pending_ += elapsed.count();
    auto count = std::min(budget,Debt());
    pending_ -= (int64_t)count*period_;
    return count;
}
}  // namespace wz
