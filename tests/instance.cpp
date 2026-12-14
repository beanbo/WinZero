#include "winzero/winzero.h"
#include <array>
#include <charconv>
#include <cstdio>

class Receiver final : public wz::AppWindow {
public:
    bool complete = false;
private:
    std::array<bool,20> seen_{};
    unsigned delivered_ = 0;
    void OnPaint(wz::Canvas& c,wz::UiContext&) override { c.FillRect(4,4,36,36,0xff00ff); }
    void OnAfterFirstFrame() override {
        SetTimer(Handle(),1,15000,nullptr);
        puts("ready");
        fflush(stdout);
    }
    void OnTimer(UINT_PTR) override { RequestQuit(); }
    bool OnCloseRequested() override {
        if (CliArgs().size()==2 && CliArgs()[1]=="--sync-close") complete=true;
        return true;
    }
    bool OnSecondInstance(const std::vector<std::string>& args) override {
        if (args.size()!=4 || args[1]!="C:\\Папка с пробелами\\漢字\\" || args[2]!="" ||
            args[3]!="escaped \"quotes\"") return false;
        int n{};
        auto& str=args.front();
        auto end=str.data()+str.size();
        auto result=std::from_chars(str.data(),end,n);
        if (result.ec!=std::errc{} || result.ptr!=end || n<0 || n>=20 || seen_[n]) return false;
        seen_[n]=true;
        if (++delivered_==20) { complete=true; RequestQuit(); }
        return true;
    }
};
int main(int argc,char**) {
    Receiver app;
    wz::WindowOptions opts;
    opts.start_hidden = true;
    opts.class_name = "WinZero.IPCTest";
    opts.single_instance_mutex = "Local\\WinZero.TestRequests";
    int code=app.Run(GetModuleHandleW(nullptr),opts);
    return argc==1 && !app.complete ? 9 : code;
}
