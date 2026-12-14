// Opt-in interactive Windows test. Use --language for the configured shortcut.
// The explicit Alt+Shift probe is reserved for an isolated desktop.
// No keyboard layout or Windows setting is installed or persisted.
#include "winzero/winzero.h"
#include "winzero/tray.h"
#include <shellapi.h>
#include <shlobj.h>
#include <cstdio>

namespace {
constexpr UINT iconId=42;
constexpr UINT_PTR poll=37;
constexpr char fixture[]="temporary Unicode document";

struct Scenario final : wz::AppWindow {
    HWND edit{};
    wz::TrayIcon tray;
    wz::GlobalHotkey hotkey;
    UINT taskbar{};
    HKL original{};
    HKL other{};
    UINT modifier{};
    int changes{}, step{}, clicks{}, calls{}, renders{};
    bool good=true, restored=false, done=false;
    double deadline{};
    std::wstring name;
    std::string first, second;

    bool Check(bool value, const char* operation) {
        if (!value) {
            fprintf(stderr,"FAIL %s step=%d\n",operation,step);
            good=false;
            RequestQuit();
        }
        return value;
    }
    void OnPaint(wz::Canvas& c,wz::UiContext& ui) override {
        ++renders;
        c.DrawTextUtf8("WinZero · input and shell",18,16,420,32,18,0xffffff);
        ui.Button(c,"run","Run",20,112,160,40,[this]{ ++clicks; });
    }
    void OnResize(float,float) override {
        if (edit) Edits().SetBoundsDip(edit,20,60,280,32);
    }
    bool OnCustomMessage(UINT msg,WPARAM,LPARAM,LRESULT& result) override {
        if (msg==WM_INPUTLANGCHANGE) ++changes;
        if (taskbar && msg==taskbar) {
            restored=tray.Restore();
            result=0;
            return true;
        }
        return false;
    }
    void OnFiles(const std::vector<std::wstring>& paths) override {
        std::string text;
        if (paths.size()==1 && paths[0]==name && wz::ReadFileString(name,text) && text==fixture) ++calls;
    }
    void OnAfterFirstFrame() override {
        original=GetKeyboardLayout(0);
        edit=Edits().CreateEdit(511);
        if (!Check(edit!=nullptr && renders>0 && IsWindowVisible(Handle()),"frame and native edit")) return;
        Edits().SetBoundsDip(edit,20,60,280,32);
        taskbar=RegisterWindowMessageW(L"TaskbarCreated");
        if (!Check(taskbar && tray.Add(Handle(),wz::WM_WZ_TRAY,nullptr,"WinZero shell test",iconId) &&
                   tray.SetIcon(LoadIconW(nullptr,IDI_INFORMATION)),"tray add and modify")) return;
        if (!Check(hotkey.Register(Handle(),19,"Ctrl+Alt+Shift+F24"),"hotkey registration")) return;
        wz::GlobalHotkey conflict;
        if (!Check(!conflict.Register(Handle(),20,"Ctrl+Alt+Shift+F24"),"hotkey conflict")) return;
        ShowAndRaise();
        SetFocus(edit);
        deadline=wz::MonotonicSec()+12;
        Check(SetTimer(Handle(),poll,150,nullptr)!=0,"timer");
    }
    bool IconPresent() {
        NOTIFYICONIDENTIFIER probe{};
        probe.cbSize=sizeof(probe);
        probe.hWnd=Handle();
        probe.uID=iconId;
        RECT rect{};
        return SUCCEEDED(Shell_NotifyIconGetRect(&probe,&rect)) && !IsRectEmpty(&rect);
    }
    bool Drop() {
        // The shell transfers ownership of a double-null terminated list to the receiver.
        size_t bytes=sizeof(DROPFILES)+(name.size()+2)*sizeof(wchar_t);
        HGLOBAL data=GlobalAlloc(GMEM_MOVEABLE|GMEM_ZEROINIT,bytes);
        if (!data) return false;
        auto files=static_cast<DROPFILES*>(GlobalLock(data));
        if (!files) { GlobalFree(data); return false; }
        files->pFiles=sizeof(DROPFILES);
        files->fWide=TRUE;
        memcpy(files+1,name.c_str(),name.size()*sizeof(wchar_t));
        GlobalUnlock(data);
        SendMessageW(Handle(),WM_DROPFILES,(WPARAM)data,0);
        return calls==1;
    }
    bool Chord() {
        if (GetForegroundWindow()!=Handle() || GetFocus()!=edit) return false;
        for (auto v : {VK_SHIFT,VK_CONTROL,VK_MENU,VK_LWIN,VK_RWIN})
            if (GetAsyncKeyState(v)&0x8000) return false;
        INPUT input[4]{};
        for (int i=0;i<4;++i) {
            input[i].type=INPUT_KEYBOARD;
            input[i].ki.wScan=(WORD)MapVirtualKeyW(i==0 || i==3 ? modifier : VK_LSHIFT,MAPVK_VK_TO_VSC);
            input[i].ki.dwFlags=KEYEVENTF_SCANCODE|(i>=2 ? KEYEVENTF_KEYUP : 0);
        }
        return SendInput(4,input,sizeof(INPUT))==4;
    }
    void TypeInEdit() {
        Edits().SetUtf8(edit,"");
        PostMessageW(edit,WM_KEYDOWN,'F',MAKELPARAM(1,0x21));
        PostMessageW(edit,WM_KEYUP,'F',MAKELPARAM(1,0xc021));
    }
    void OnTimer(UINT_PTR id) override {
        if (id!=poll || !good) return;
        if (!Check(wz::MonotonicSec()<deadline,"timeout")) return;
        switch(step) {
        case 0:
            if (!IconPresent()) return;
            if (!Check(Drop(),"Unicode drop")) return;
            tray.Remove();
            if (!Check(!IconPresent(),"tray removal")) return;
            SendMessageW(Handle(),taskbar,0,0);
            break;
        case 1: {
            if (!Check(restored && IconPresent(),"taskbar restore")) return;
            RECT rect{};
            GetWindowRect(Handle(),&rect);
            for (int i=0;i<100;++i) {
                if (!Check(SetWindowPos(Handle(),nullptr,0,0,650+(i%5)*7,430+(i%9)*9,
                                      SWP_NOZORDER|SWP_NOMOVE|SWP_NOACTIVATE)!=FALSE,"resize")) return;
                UpdateWindow(Handle());
                RECT current{};
                GetClientRect(Handle(),&current);
                if (!Check(GetCanvas().WidthPx()==current.right && GetCanvas().HeightPx()==current.bottom,
                           "client and DIB size")) return;
            }
            for (auto dpi : {96,144,192,96}) {
                SendMessageW(Handle(),WM_DPICHANGED,MAKEWPARAM(dpi,dpi),(LPARAM)&rect);
                UpdateWindow(Handle());
                if (!Check(DpiScale()==dpi/96.f && GetCanvas().Scale()==DpiScale(),"DPI")) return;
            }
            const auto point=MAKELPARAM((int)(30*DpiScale()),(int)(120*DpiScale()));
            SendMessageW(Handle(),WM_LBUTTONDOWN,MK_LBUTTON,point);
            if (!Check(GetCapture()==Handle(),"capture")) return;
            SetFocus(edit);
            SendMessageW(Handle(),WM_LBUTTONUP,0,point);
            if (!Check(clicks==0 && GetCapture()!=Handle(),"focus loss cancels click")) return;
            SendMessageW(Handle(),WM_LBUTTONDOWN,MK_LBUTTON,point);
            SendMessageW(Handle(),WM_LBUTTONUP,0,point);
            if (!Check(clicks==1,"one click")) return;
            ShowWindow(Handle(),SW_MINIMIZE);
            break;
        }
        case 2:
            if (!Check(IsIconic(Handle())!=FALSE,"minimize")) return;
            ShowAndRaise();
            SetFocus(edit);
            break;
        case 3:
            if (GetForegroundWindow()!=Handle() || GetFocus()!=edit) return;
            if (!Check(!IsIconic(Handle()) && renders>=100,"restore")) return;
            printf("frames=%d drop=%d tray_restored=%d click=%d\n",renders,calls,(int)restored,clicks);
            if (!modifier) { done=true; RequestQuit(); return; }
            original=GetKeyboardLayout(0);
            TypeInEdit();
            break;
        case 4:
            first=Edits().GetUtf8(edit);
            if (!Check(!first.empty() && Chord(),"first key and chord")) return;
            break;
        case 5:
            other=GetKeyboardLayout(0);
            if (other==original) return;
            TypeInEdit();
            break;
        case 6:
            second=Edits().GetUtf8(edit);
            if (!Check(first!=second && !second.empty(),"text changed with layout")) return;
            if (!Check(Chord(),"return chord")) return;
            break;
        case 7:
            if (GetKeyboardLayout(0)!=original) return;
            TypeInEdit();
            break;
        case 8:
            if (!Check(Edits().GetUtf8(edit)==first,"original layout text")) return;
            printf("layout=%04x alternate=%04x returned=%04x shortcut=%s changes=%d\n",
                   LOWORD((UINT_PTR)original),LOWORD((UINT_PTR)other),LOWORD((UINT_PTR)GetKeyboardLayout(0)),
                   modifier==VK_LCONTROL ? "Ctrl+Shift" : "Alt+Shift",changes);
            done=true;
            RequestQuit();
            break;
        }
        ++step;
    }
    void OnDestroy() override {
        if (original && GetKeyboardLayout(0)!=original) ActivateKeyboardLayout(original,0);
        if (original && GetKeyboardLayout(0)!=original) good=false;
        KillTimer(Handle(),poll);
        hotkey.Unregister();
        tray.Remove();
    }
};
}

int wmain(int argc,wchar_t** argv) {
    if (argc!=2) return 2;
    Scenario app;
    if (!wcscmp(argv[1],L"--isolated-alt-shift")) {
        if (GetKeyboardLayoutList(0,nullptr)!=2) return 3;
        app.modifier=VK_LMENU;
    } else if (!wcscmp(argv[1],L"--language")) {
        wchar_t key[16]{};
        DWORD size=sizeof(key);
        if (RegGetValueW(HKEY_CURRENT_USER,L"Keyboard Layout\\Toggle",L"Language Hotkey",RRF_RT_REG_SZ,
                         nullptr,key,&size)!=ERROR_SUCCESS || GetKeyboardLayoutList(0,nullptr)!=2) return 3;
        if (!wcscmp(key,L"2")) app.modifier=VK_LCONTROL;
        else if (!wcscmp(key,L"1")) app.modifier=VK_LMENU;
        else return 3;
    } else if (wcscmp(argv[1],L"--shell")) return 2;
    auto folder=std::filesystem::temp_directory_path()/(L"WinZeroShell-"+std::to_wstring(GetCurrentProcessId()));
    if (!CreateDirectoryW(folder.c_str(),nullptr)) return 4;
    app.name=(folder/L"Документ с пробелами 漢字.txt").wstring();
    if (!wz::WriteFileString(app.name,fixture)) return 5;
    wz::WindowOptions options;
    options.accept_files=true;
    options.title="WinZero input and tray test";
    options.class_name="WinZero.ShellScenario";
    options.width_dip=640;
    options.height_dip=420;
    int rc=app.Run(GetModuleHandleW(nullptr),options);
    if (!DeleteFileW(app.name.c_str()) || !RemoveDirectoryW(folder.c_str())) return 6;
    return !rc && app.good && app.done ? 0 : 1;
}
