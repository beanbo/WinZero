// Optional interactive test for the native file chooser. It is run in a disposable
// Windows profile because the shell can record successful selections in Recent Items.
#include "winzero/dialogs.h"
#include "winzero/winzero.h"
#include <cstdio>
#include <objbase.h>

namespace {
struct DialogExercise final : wz::AppWindow {
    std::wstring caption, expected;
    bool cancel=false, sent=false, passed=false;
    unsigned polls=0;

    static BOOL CALLBACK FindFileEdit(HWND child,LPARAM target) {
        wchar_t name[48]{};
        GetClassNameW(child,name,(int)std::size(name));
        if (wcscmp(name,L"Edit") || !IsWindowVisible(child) || !IsWindowEnabled(child)) return TRUE;
        for (auto parent=GetParent(child);parent;parent=GetParent(parent)) {
            if (GetDlgCtrlID(parent)==1148) {
                *reinterpret_cast<HWND*>(target)=child;
                return FALSE;
            }
        }
        // The folder picker can host its own field without the file-name combo box.
        if (GetDlgCtrlID(child)==1148) *reinterpret_cast<HWND*>(target)=child;
        return TRUE;
    }
    void OnPaint(wz::Canvas& c,wz::UiContext&) override {
        c.DrawTextUtf8("Native dialogs",20,20,200,40,16,0xffffff);
    }
    void OnTimer(UINT_PTR id) override {
        if (id!=5) return;
        ++polls;
        auto dialog=FindWindowW(L"#32770",caption.c_str());
        DWORD pid=0;
        if (!dialog || !GetWindowThreadProcessId(dialog,&pid) || pid!=GetCurrentProcessId()) return;
        if (polls>50 || cancel) { PostMessageW(dialog,WM_COMMAND,IDCANCEL,0); return; }
        if (sent || polls<4) return;
        HWND field{};
        auto focus=GetFocus();
        wchar_t type[48]{};
        GetClassNameW(focus,type,(int)std::size(type));
        if (focus && IsChild(dialog,focus) && !_wcsicmp(type,L"Edit")) {
            int control=GetDlgCtrlID(focus);
            if (control==1001 || control==1148 || control==1152) field=focus;
        }
        if (!field) EnumChildWindows(dialog,FindFileEdit,(LPARAM)&field);
        if (!field) {
            HWND combo=GetDlgItem(dialog,1148);
            if (combo && IsWindowVisible(combo)) field=combo;
        }
        if (!field) return;
        SetFocus(field);
        if (!SetWindowTextW(field,expected.c_str())) return;
        HWND ok=GetDlgItem(dialog,IDOK);
        sent=ok && PostMessageW(ok,BM_CLICK,0,0);
        printf("submit sent=%d field=%d\n",(int)sent,GetDlgCtrlID(field));
    }
    void OnAfterFirstFrame() override {
        if (!SetTimer(Handle(),5,150,nullptr)) { RequestQuit(); return; }
        caption=L"WinZero.Chooser."+std::to_wstring(GetCurrentProcessId());
        const auto dir=std::filesystem::current_path();
        const auto file=dir/L"выбор файла.txt";
        if (!wz::WriteFileString(file,"original")) { RequestQuit(); return; }
        bool success=true;
        for (auto kind : {wz::DialogKind::Open,wz::DialogKind::Save,wz::DialogKind::Folder}) {
            if (kind==wz::DialogKind::Open) expected=file.wstring();
            if (kind==wz::DialogKind::Save) expected=(dir/L"новый файл.txt").wstring();
            if (kind==wz::DialogKind::Folder) expected=dir.wstring();
            for (auto dismiss : {true,false}) {
                cancel=dismiss;
                sent=false;
                polls=0;
                auto result=wz::ChoosePath(Handle(),kind,caption);
                bool ok = cancel ? (result.Cancelled() && result.path.empty()) :
                    (sent && SUCCEEDED(result.status) && !_wcsicmp(result.path.c_str(),expected.c_str()));
                printf("kind=%d cancel=%d hr=%08lx polls=%u valid=%d\n",(int)kind,(int)cancel,
                       (unsigned long)result.status,polls,(int)ok);
                fflush(stdout);
                success=success && ok;
            }
        }
        KillTimer(Handle(),5);
        std::string text;
        passed=success && wz::ReadFileString(file,text) && text=="original" &&
               !std::filesystem::exists(dir/L"новый файл.txt") && std::filesystem::current_path()==dir;
        RequestQuit();
    }
};
}
int wmain(int argc,wchar_t** argv) {
    if (argc!=2 || wcscmp(argv[1],L"--isolated-profile") || !std::filesystem::is_empty(std::filesystem::current_path()))
        return 2;
    {
        wz::ScopedCom existing(COINIT_MULTITHREADED);
        if (!existing.Ok() || wz::ChoosePath(nullptr,wz::DialogKind::Open).status!=RPC_E_CHANGED_MODE) return 3;
    }
    DialogExercise app;
    wz::WindowOptions options;
    options.class_name="WinZero.Chooser.Test";
    return (app.Run(GetModuleHandleW(nullptr),options)==0 && app.passed) ? 0 : 1;
}
