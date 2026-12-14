// Opt-in on a disposable Hyper-V desktop. The test only requests a graceful
// restart of a restartable, idle Windows shell, never a forced process exit.
#include "winzero/winzero.h"
#include "winzero/tray.h"
#include <restartmanager.h>
#include <shellapi.h>
#include <shlobj.h>
#include <cstdio>

namespace {
DWORD ShellPid() {
    DWORD pid=0;
    if (auto h=GetShellWindow()) GetWindowThreadProcessId(h,&pid);
    return pid;
}
bool IdleDesktop() {
    return !FindWindowW(L"CabinetWClass",nullptr) && !FindWindowW(L"ExploreWClass",nullptr);
}
bool Guest() {
    wchar_t model[96]{};
    DWORD bytes=sizeof(model);
    return !IsUserAnAdmin() && RegGetValueW(HKEY_LOCAL_MACHINE,L"HARDWARE\\DESCRIPTION\\System\\BIOS",
        L"SystemProductName",RRF_RT_REG_SZ,nullptr,model,&bytes)==ERROR_SUCCESS && !wcscmp(model,L"Virtual Machine");
}
struct Session {
    DWORD id{};
    ~Session() { if (id) RmEndSession(id); }
    bool Restart(DWORD pid) {
        WCHAR key[CCH_RM_SESSION_KEY+1]{};
        if (RmStartSession(&id,0,key)!=ERROR_SUCCESS) return false;
        RM_UNIQUE_PROCESS target{};
        target.dwProcessId=pid;
        auto h=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
        if (!h) return false;
        FILETIME a{},b{},c{};
        bool ok=!!GetProcessTimes(h,&target.ProcessStartTime,&a,&b,&c);
        CloseHandle(h);
        if (!ok || RmRegisterResources(id,0,nullptr,1,&target,0,nullptr)!=ERROR_SUCCESS) return false;
        RM_PROCESS_INFO info{};
        UINT needed{},count=1;
        DWORD reasons{};
        auto code=RmGetList(id,&needed,&count,&info,&reasons);
        std::printf("shell pid=%lu count=%u type=%d registered=%d reasons=%lu status=%lu\n",
                    pid,count,(int)info.ApplicationType,info.bRestartable,reasons,code);
        if (code!=ERROR_SUCCESS || count!=1 || reasons || info.ApplicationType!=RmExplorer ||
            !info.bRestartable || info.Process.dwProcessId!=pid ||
            CompareFileTime(&info.Process.ProcessStartTime,&target.ProcessStartTime)!=0 ||
            ShellPid()!=pid || !IdleDesktop()) return false;
        auto stopped=RmShutdown(id,RmShutdownOnlyRegistered,nullptr);
        auto resumed=RmRestart(id,0,nullptr);
        std::printf("graceful shutdown=%lu restart=%lu\n",stopped,resumed);
        return stopped==ERROR_SUCCESS && resumed==ERROR_SUCCESS;
    }
};
class TrayCheck final : public wz::AppWindow {
    wz::TrayIcon icon;
    UINT taskbar{};
    DWORD original{};
    unsigned attempts{},broadcasts{};
    bool done{},accepted{},restored{};
    bool Present() const {
        NOTIFYICONIDENTIFIER probe{};
        probe.cbSize=sizeof(probe);
        probe.hWnd=Handle();
        probe.uID=42;
        RECT rect{};
        return SUCCEEDED(Shell_NotifyIconGetRect(&probe,&rect)) && !IsRectEmpty(&rect);
    }
public:
    bool passed{};
    void OnPaint(wz::Canvas& c,wz::UiContext&) override {
        c.DrawTextUtf8("WinZero tray recovery",20,20,360,40,18,0xffffff);
    }
    void OnAfterFirstFrame() override {
        taskbar=RegisterWindowMessageW(L"TaskbarCreated");
        original=ShellPid();
        if (!taskbar || !original || !icon.Add(Handle(),wz::WM_WZ_TRAY,nullptr,"WinZero recovery test",42)
           || !SetTimer(Handle(),103,300,nullptr)) RequestQuit();
    }
    bool OnCustomMessage(UINT msg,WPARAM,LPARAM,LRESULT& result) override {
        if (taskbar && msg==taskbar) {
            ++broadcasts;
            restored=icon.Restore();
            result=0;
            return true;
        }
        return false;
    }
    void OnTimer(UINT_PTR id) override {
        if (id!=103) return;
        ++attempts;
        if (attempts==4) {
            if (!Present() || ShellPid()!=original) {RequestQuit();return;}
            StartWorker([this](std::stop_token) {
                Session session;
                bool ok=session.Restart(original);
                PostToUi([this,ok]{accepted=ok;done=true;});
            });
        }
        if (attempts>200 || (done && !accepted)) { RequestQuit();return; }
        auto pid=ShellPid();
        if (done && accepted && pid && pid!=original && broadcasts && restored && Present()) {
            std::printf("new shell=%lu broadcasts=%u icon present\n",pid,broadcasts);
            passed=true;
            RequestQuit();
        }
    }
    void OnDestroy() override { icon.Remove(); }
};
}
int main(int argc,char** argv) {
    if (argc!=2 || std::string_view(argv[1])!="--isolated-profile" || !Guest() || !IdleDesktop()) return 3;
    TrayCheck app;
    wz::WindowOptions opts;
    opts.class_name="WinZero.TrayRecovery.Test";
    return app.Run(GetModuleHandleW(nullptr),opts) || !app.passed ? 1 : 0;
}
