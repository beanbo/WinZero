#include "winzero/region.h"
#include <cstdio>
#include <condition_variable>

// Opt-in observation. The sleeping worker posts one message at either boundary.
class Idle final : public wz::RegionWindow {
    unsigned paints_=0,wakes_=0;
    uint64_t cpu_=0;
    double start_=0;
    uint64_t Cpu() {
        FILETIME created{},exited{},system{},user{};
        if (!GetProcessTimes(GetCurrentProcess(),&created,&exited,&system,&user)) return 0;
        auto ticks=[](FILETIME t) { return ((uint64_t)t.dwHighDateTime<<32)|t.dwLowDateTime; };
        return ticks(system)+ticks(user);
    }
    void Finish() {
        const auto elapsed=wz::MonotonicSec()-start_;
        auto cpu=Cpu();
        printf("seconds=%.4f paints=%u messages=%u cpu_ms=%.4f\n",elapsed,paints_,wakes_,(cpu-cpu_)/10000.);
        ok=elapsed>=60 && !paints_ && cpu>=cpu_ && cpu_>0;
        RequestQuit();
    }
public:
    bool ok=false;
    wz::FrameKey RegionKey() const override { return {}; }
    bool RegionMessage(UINT,WPARAM,LPARAM,LRESULT&) override {++wakes_;return false;}
    void PaintArea(wz::Canvas& c,const RECT&) override {
        ++paints_;
        c.DrawTextUtf8("WinZero idle measurement",20,20,380,30,18,0xffffff);
    }
    void OnAfterFirstFrame() override {
        auto send=GetUiSender();
        StartWorker([this,send](std::stop_token stop){
            Sleep(1500);
            if (stop.stop_requested()) return;
            send([this]{
                paints_=wakes_=0;
                cpu_=Cpu();
                start_=wz::MonotonicSec();
                StartWorker([this](std::stop_token token){
                    std::condition_variable_any wait;
                    std::mutex guard;
                    std::unique_lock lock(guard);
                    wait.wait_for(lock,token,std::chrono::milliseconds(60100),[]{return false;});
                    if (!token.stop_requested()) PostToUi([this]{Finish();});
                });
            },false);
        });
    }
};
int main() {
    Idle app;
    return app.Run(GetModuleHandleW(nullptr),{}) || !app.ok;
}
