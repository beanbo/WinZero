#include "winzero/winzero.h"
#include <cstdio>

namespace {
class Navigation : public wz::AppWindow {
    int step{},attempts{},runs{},checks{};
    HWND edit{};
    bool contrast{};
    bool Check(bool ok) {
        if (!ok) {
            std::fprintf(stderr,"Keyboard failure step=%d runs=%d checks=%d\n",step,runs,checks);
            RequestQuit();
        }
        return ok;
    }
    void Key(UINT key) {
        HWND target=GetFocus();
        if (!Check(target==Handle() || IsChild(Handle(),target))) return;
        PostMessageW(target,WM_KEYDOWN,key,1);
        PostMessageW(target,WM_KEYUP,key,0xc0000001);
    }
    void Tab() { Key(VK_TAB); }
    bool Focus(const wchar_t* expected) {
        wchar_t value[100]{};
        HWND control=GetFocus();
        return IsChild(Handle(),control) && GetWindowTextW(control,value,100)>0 &&
               !wcscmp(value,expected) && IsWindowEnabled(control) && IsWindowVisible(control);
    }
public:
    bool passed{};
    void OnPaint(wz::Canvas& canvas,wz::UiContext& ui) override {
        ui.Button(canvas,"run","Run",20,64,200,30,[this] { ++runs; });
        ui.Button(canvas,"disabled","Disabled",20,112,200,30,{});
        ui.Toggle(canvas,"enabled","Enabled",20,158,200,checks!=0,[this] { ++checks; });
    }
    void OnAfterFirstFrame() override {
        edit=Edits().CreateEdit(51);
        if (!Check(edit!=nullptr)) return;
        Edits().SetBoundsDip(edit,20,20,200,30);
        Edits().SetUtf8(edit,"start");
        SendMessageW(Handle(),WM_SYSCOLORCHANGE,0,0);
        SetTheme(wz::Theme::HighContrast());
        auto rgb=[](int id) -> uint32_t {
            auto v=GetSysColor(id);
            return (GetRValue(v)<<16)|(GetGValue(v)<<8)|GetBValue(v);
        };
        contrast=GetTheme().bg==rgb(COLOR_WINDOW) && GetTheme().text==rgb(COLOR_WINDOWTEXT) &&
                 GetTheme().accent==rgb(COLOR_HIGHLIGHT) && GetTheme().accent_text==rgb(COLOR_HIGHLIGHTTEXT);
        Check(contrast && SetTimer(Handle(),105,90,nullptr));
    }
    void OnTimer(UINT_PTR id) override {
        if (id!=105 || !Check(++attempts<40)) return;
        switch(step) {
            case 0:
                if (!FindWindowExW(Handle(),nullptr,L"Button",L"Run")) return;
                SetFocus(edit);
                Tab();
                break;
            case 1:
                if (!Check(Focus(L"Run") && GetUi().Focused()=="run")) return;
                Key(VK_RETURN);
                break;
            case 2:
                if (!Check(runs==1)) return;
                Tab();
                break;
            case 3:
                if (!Check(Focus(L"Enabled") && GetUi().Focused()=="enabled")) return;
                Key(VK_SPACE);
                break;
            case 4:
                if (!Check(checks==1 && SendMessageW(GetFocus(),BM_GETCHECK,0,0)==BST_CHECKED)) return;
                Tab();
                break;
            case 5: {
                if (!Check(GetFocus()==edit)) return;
                HWND previous=GetNextDlgTabItem(Handle(),edit,TRUE);
                if (!Check(previous && previous!=edit)) return;
                SetFocus(previous);
                if (!Check(Focus(L"Enabled"))) return;
                Key(VK_ESCAPE);
                break;
            }
            case 6:
                passed=GetFocus()==Handle() && GetUi().Focused().empty() && runs==1 && checks==1;
                if (passed) std::puts("Tab, disabled skip, Enter, Space, reverse navigation, Esc, system colors OK");
                RequestQuit();
                break;
        }
        ++step;
    }
};
}

int main() {
    Navigation app;
    wz::WindowOptions opts;
    opts.class_name="WinZero.Keyboard.Test";
    opts.title="WinZero keyboard";
    return app.Run(GetModuleHandleW(nullptr),opts) || !app.passed ? 1 : 0;
}
