// Inject the stall at the production ReadFile call, after opening and positioning
// the file. The independent handler and the UI exercise their normal paths.
#include "winzero/winzero.h"
#include "winzero/net_lan.h"
#include <atomic>
#include <cstdio>

namespace {
thread_local bool stall_next_read = false;
std::atomic<bool> in_read{};
std::atomic<double> blocked_seconds{};

BOOL DelayedRead(HANDLE file, LPVOID data, DWORD size, LPDWORD actual, LPOVERLAPPED overlap) {
    if (stall_next_read) {
        stall_next_read = false;
        const auto start = wz::MonotonicSec();
        in_read = true;
        Sleep(5000);
        in_read = false;
        blocked_seconds = wz::MonotonicSec()-start;
    }
    return ReadFile(file,data,size,actual,overlap);
}
}
#define ReadFile DelayedRead
#include "../core/src/base.cpp"
#undef ReadFile

class SlowFileWindow final : public wz::AppWindow {
    wz::HttpServer server_;
    std::filesystem::path dir_;
    std::atomic<bool> input_{false}, independent_{false};
    bool announced_ = false, delivered_ = false;
public:
    bool Passed() const {
        return delivered_ && independent_ && input_ && blocked_seconds.load()>=4.99;
    }
    explicit SlowFileWindow(std::filesystem::path path) : dir_(std::move(path)) {}
    void OnPaint(wz::Canvas& c,wz::UiContext&) override {
        c.DrawTextUtf8("Range read",16,16,200,30,16,0xffffff);
    }
    void OnAfterFirstFrame() override {
        server_.Get("/document",[this](const auto&) {
            std::string body;
            if (!input_ || !in_read || !wz::ReadFileString(dir_/L"short.txt",body) ||
                body!="local fixture" || !in_read)
                return wz::HttpResponse::Error(503,"missed deadline");
            independent_ = true;
            return wz::HttpResponse::Text(body);
        });
        if (!server_.Start() || !SetTimer(Handle(),1,15,nullptr)) { RequestQuit(); return; }
        StartWorker([this](std::stop_token cancel) {
            std::vector<uint8_t> bytes;
            stall_next_read = true;
            bool ok = wz::ReadFileRange(dir_/L"sample.dat",3,4,bytes,cancel) &&
                      bytes==std::vector<uint8_t>{'d','a','t','a'};
            PostToUi([this,ok] { delivered_=ok; RequestQuit(); });
        });
    }
    void OnTimer(UINT_PTR) override {
        if (in_read && !announced_) {
            announced_=true;
            printf("%llu %d\n",(unsigned long long)(UINT_PTR)Handle(),server_.BoundPort());
            fflush(stdout);
        }
    }
    void OnCharacter(wchar_t value) override {
        if (in_read && value==L'Я') input_=true;
    }
    void OnDestroy() override { server_.Stop(); }
};

int wmain(int argc,wchar_t** argv) {
    if (argc!=2) return 2;
    SlowFileWindow app(argv[1]);
    wz::WindowOptions options;
    options.class_name="WinZero.StallTest";
    options.start_hidden=true;
    const auto rc=app.Run(GetModuleHandleW(nullptr),options);
    printf("blocked_seconds=%.4f passed=%d\n",blocked_seconds.load(),(int)app.Passed());
    return (rc==0 && app.Passed()) ? 0 : 1;
}
