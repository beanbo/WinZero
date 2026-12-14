#include "winzero/winzero.h"
#include "winzero/settings.h"
#include <atomic>
#include <objbase.h>
#include <cstdio>

#define VERIFY(x) do { if (!(x)) { fprintf(stderr, "%s:%d %s\n",__FILE__,__LINE__,#x); return 1; } } while(false)

class Test : public wz::AppWindow {
public:
    wz::UiMailbox::Sender stale;
    unsigned commands = 0, progress = 0, closed = 0, started = 0;
    bool ordered = true;
    int keyed = 0;
    std::atomic<bool> stopped = false;
    void OnPaint(wz::Canvas& c, wz::UiContext&) override { c.FillRect(1,1,16,16,0xffffffff); }
    void OnAfterFirstFrame() override {
        ++started;
        if (stale && stale([] {}, false)) ordered = false;
        stale = GetUiSender();
        if (started == 1) {
            for (unsigned i = 0; i < 100000; ++i)
                if (!PostToUi([this,i] { progress = i+1; RequestQuit(); }, true)) ordered = false;
            for (unsigned key = 1; key <= 63; ++key) {
                if (!PostProgress(key,[this] { ordered=false; }) ||
                    !PostProgress(key,[this] { ++keyed; })) ordered=false;
            }
            if (PostProgress(64,[] {})) ordered=false;
            for (unsigned i = 0; i < 1000; ++i)
                if (!PostToUi([this,i] { if (commands++ != i) ordered = false; })) ordered = false;
        } else {
            RequestQuit();
        }
        stopped = false;
        StartWorker([this](std::stop_token token) {
            double prev = wz::MonotonicSec();
            do {
                const auto stats = wz::GetResourceStats();
                if (stats.ram_mb <= 0 || wz::MonotonicSec() < prev) return;
            } while (!token.stop_requested());
            stopped = true;
        });
    }
    void OnDestroy() override {
        ++closed;
        if (!stopped || PostToUi([] {})) ordered = false;
    }
};

int main() {
    for (DWORD model : {0u,2u}) {
        wz::ScopedCom first(model), nested(model), other(model ^ 2u);
        VERIFY(first.Ok() && nested.Result() == S_FALSE && other.Result() == RPC_E_CHANGED_MODE);
        VERIFY(first.Owner() == GetCurrentThreadId());
    }
    std::vector<std::jthread> workers;
    std::atomic<int> failures{};
    for (int i = 0; i < 8; ++i)
        workers.emplace_back([&] {
            wz::ScopedCom com;
            for (int n = 0; n < 1000; ++n) {
                auto stats = wz::GetResourceStats();
                if (!com.Ok() || stats.ram_mb <= 0 || stats.cpu_pct < 0 || stats.cpu_pct > 100) ++failures;
            }
        });
    workers.clear();
    VERIFY(failures == 0);
    Test test;
    wz::WindowOptions opts;
    opts.start_hidden = true;
    opts.enable_text_input = false;
    for (int i = 0; i < 100; ++i) {
        VERIFY(test.Run(GetModuleHandleW(nullptr), opts) == 0);
        VERIFY(test.ordered && !test.stale([] {}, false));
    }
    VERIFY(test.closed == 100 && test.started == 100 && test.commands == 1000 && test.progress == 100000 && test.keyed==63);
}
