// Endurance test. One long-lived window, a sustained producer and short jobs per scene.
#include "winzero/winzero.h"
#include "winzero/images.h"
#include "winzero/settings.h"
#include "simulation.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <string>

class Endurance final : public wz::AppWindow {
    unsigned duration_;
    double start_{}, next_report_{};
    size_t commands_{}, progress_{}, inputs_{}, cycles_{}, idle_{}, cancelled_{}, scenes_{};
    std::atomic<bool> failed_{false};
    wz::Canvas surface_;
    wz::PreviewCache cache_{8u<<20};
    std::atomic<size_t> publications_{};
    unsigned completed_jobs_=0;
    DWORD handles_{}, gdi_{};
    void Report(double elapsed) {
        DWORD count=0;
        if (!GetProcessHandleCount(GetCurrentProcess(),&count)) failed_=true;
        DWORD objects=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
        auto stats=cache_.Stats();
        if (!handles_ && elapsed>20) { handles_=count; gdi_=objects; }
        if (handles_ && (count>handles_+40 || objects>gdi_+20)) failed_=true;
        if (stats.resident>(8u<<20)) failed_=true;
        printf("%.2f,%zu,%zu,%zu,%zu,%zu,%zu,%lu,%lu,%zu,%.2f,%u,%d\n",elapsed,scenes_,commands_,progress_,
               inputs_,idle_,cancelled_,count,objects,stats.resident,wz::GetResourceStats().ram_mb,completed_jobs_,(int)failed_.load());
        fflush(stdout);
    }
    void OnPaint(wz::Canvas& c,wz::UiContext&) override {
        c.DrawTextUtf8("Endurance",10,10,160,40,16,0xffffff);
    }
    void OnCharacter(wchar_t ch) override {
        if (ch==L'Я') ++inputs_;
        else failed_=true;
    }
    void OnAfterFirstFrame() override {
        if (!surface_.Resize(640,320,1) || !SetTimer(Handle(),101,500,nullptr)) {
            failed_=true;
            RequestQuit();
            return;
        }
        puts("seconds,scenes,commands,last_progress,inputs,idle,cancelled,handles,gdi,resident,working_set_mib,completed_jobs,error");
        start_=wz::MonotonicSec();
        next_report_=30;
        Report(0);
        StartWorker([this](std::stop_token stop) {
            std::condition_variable_any wake;
            std::mutex mutex;
            std::unique_lock lock(mutex);
            size_t id=0;
            while (!stop.stop_requested()) {
                for (int i=0;i<12 && !stop.stop_requested();++i) {
                    const auto seq=++id;
                    auto image=cache_.Prepare({"page",seq%200,160,100,96},
                        [seq](std::stop_token) {
                            wz::RgbaImage input{16,16,std::vector<uint8_t>(1024,255)};
                            for (size_t j=0;j<input.bgra.size();j+=4) input.bgra[j]=(uint8_t)(seq%200);
                            return input;
                        },stop);
                    if (stop.stop_requested()) break;
                    if (!image || !PostToUi([this,seq,image] {
                        if (++commands_!=seq || !image || image->bgra.front()!=seq%200) {
                            fprintf(stderr,"mismatch at %zu: order %zu value %d\n",seq,commands_,image ? image->bgra.front() : -1);
                            failed_=true;
                        }
                        surface_.Begin();
                        surface_.Clear(seq%2 ? 0x112230 : 0x331122);
                        surface_.DrawImage(*image,0,0,160,100);
                        surface_.DrawTextUtf8("Документ "+std::to_string(seq)+" 漢字",4,110,400,40,15,0xffffff);
                        surface_.End();
                        if (!surface_.ContentPixels()) failed_=true;
                    })) {
                        if (!stop.stop_requested()) failed_=true;
                        break;
                    }
                    publications_=seq;
                    for (int n=0;n<200;++n) {
                        if (!PostProgress(1,[this,seq] { progress_=seq; }) && !stop.stop_requested()) failed_=true;
                    }
                    wake.wait_for(lock,stop,std::chrono::milliseconds(80),[]{return false;});
                }
                wake.wait_for(lock,stop,std::chrono::milliseconds(2040),[]{return false;});
            }
        });
    }
    void OnTimer(UINT_PTR id) override {
        if (id!=101) return;
        auto seconds=wz::MonotonicSec()-start_;
        if (cycles_%6==0) {
            ++scenes_;
            // The next scene should reclaim handles from earlier short-lived jobs.
            StartWorker([this](std::stop_token cancelled) {
                if (!cancelled.stop_requested()) PostToUi([this] { ++completed_jobs_; });
            });
            demo::Simulation scene((uint32_t)(42+cycles_));
            wz::WindowsExecutor executor;
            for (int i=0;i<50;++i) if (!scene.Step(executor,demo::replay)) failed_=true;
            std::stop_source cancelled;
            cancelled.request_stop();
            if (executor.Run(100,[](size_t,size_t,std::stop_token){},cancelled.get_token())) failed_=true;
            else ++cancelled_;
            SendMessageW(Handle(),WM_CHAR,L'Я',0);
        } else ++idle_;
        ++cycles_;
        if (seconds>=next_report_) { Report(seconds); next_report_+=30; }
        if (failed_ || seconds>=duration_) RequestQuit();
    }
    void OnDestroy() override {
        double seconds=wz::MonotonicSec()-start_;
        if (seconds<duration_ || commands_+CancelledCallbacks()<publications_ || !progress_ ||
            inputs_!=cancelled_ || inputs_!=scenes_ || completed_jobs_+1<scenes_ || commands_<duration_ || cycles_<duration_ ||
            !idle_ || cache_.Stats().requests<duration_) failed_=true;
        Report(seconds);
    }
public:
    explicit Endurance(unsigned duration) : duration_(duration) {}
    bool Passed() const { return !failed_; }
};

int main(int argc,char** argv) {
    unsigned duration=argc==1 ? 3600u : (unsigned)std::strtoul(argv[1],nullptr,10);
    if (duration<5 || duration>86400) return 2;
    wz::WindowOptions opts;
    opts.start_hidden=true;
    opts.class_name="WinZero.Endurance";
    Endurance app(duration);
    return app.Run(GetModuleHandleW(nullptr),opts) || !app.Passed() ? 1 : 0;
}
