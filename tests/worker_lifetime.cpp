// Detect completed worker handles retained by a long-lived window.
#include "winzero/winzero.h"
#include <cstdio>

class Bursts final : public wz::AppWindow {
    unsigned sent_ = 0, delivered_ = 0;
    DWORD baseline_ = 0, highest_ = 0;
    double start_ = 0;
public:
    bool passed = false;
    void OnPaint(wz::Canvas&,wz::UiContext&) override {}
    void OnAfterFirstFrame() override {
        start_ = wz::MonotonicSec();
        if (!SetTimer(Handle(),1,15,nullptr)) RequestQuit();
    }
    void OnTimer(UINT_PTR) override {
        if (wz::MonotonicSec()-start_ > 20) { RequestQuit(); return; }
        if (sent_ != delivered_) return;
        DWORD count=0;
        if (!GetProcessHandleCount(GetCurrentProcess(),&count)) { RequestQuit(); return; }
        if (sent_==16) baseline_=count;
        if (baseline_ && count>highest_) highest_=count;
        if (sent_==256) {
            printf("workers=%u delivered=%u after_warmup=%lu peak=%lu final=%lu\n",
                   sent_,delivered_,baseline_,highest_,count);
            passed=delivered_==256 && baseline_ && highest_<=baseline_+24;
            RequestQuit();
            return;
        }
        for (unsigned i=0;i<4;++i) {
            ++sent_;
            StartWorker([this](std::stop_token cancel) {
                if (!cancel.stop_requested()) PostToUi([this] { ++delivered_; });
            });
        }
    }
};

int main() {
    wz::WindowOptions options;
    options.start_hidden=true;
    options.class_name="WinZero.WorkerLifetime";
    Bursts test;
    int rc=test.Run(GetModuleHandleW(nullptr),options);
    return rc || !test.passed ? 1 : 0;
}
