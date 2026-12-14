// Opt-in interactive test. Only run inside a disposable Windows user profile.
// Switch the app's input language temporarily and verify committed composition.
#include "winzero/winzero.h"
#include <msctf.h>
#include <imm.h>
#include <commctrl.h>
#include <wrl/client.h>
#include <cstdio>

namespace {
using Microsoft::WRL::ComPtr;
struct Probe final : wz::AppWindow {
    static constexpr LANGID jp=0x0411;
    ComPtr<ITfInputProcessorProfiles> profiles;
    TF_LANGUAGEPROFILE target{};
    LANGID original{};
    HKL originalLayout{};
    HWND edit{};
    bool enabled{},passed{},restored{};
    int step{},attempts{},starts{},updates{},commits{},wait{},variant{};
    static LRESULT CALLBACK Observe(HWND h,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
        auto& self=*reinterpret_cast<Probe*>(data);
        if (msg==WM_IME_STARTCOMPOSITION) ++self.starts;
        if (msg==WM_IME_COMPOSITION) {
            ++self.updates;
            if (lp&GCS_RESULTSTR) ++self.commits;
        }
        return DefSubclassProc(h,msg,wp,lp);
    }
    void OnPaint(wz::Canvas& c,wz::UiContext&) override {
        c.DrawTextUtf8("Japanese IME input test",12,12,320,36,16,0xffffff);
    }
    bool Start() {
        originalLayout=GetKeyboardLayout(0);
        if (FAILED(CoCreateInstance(CLSID_TF_InputProcessorProfiles,nullptr,CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&profiles)))) return false;
        if (FAILED(profiles->GetCurrentLanguage(&original)) || !original || original==jp) return false;
        ComPtr<IEnumTfLanguageProfiles> list;
        if (FAILED(profiles->EnumLanguageProfiles(jp,&list)) || !list) return false;
        ULONG count{};
        while (list->Next(1,&target,&count)==S_OK) {
            if (target.catid==GUID_TFCAT_TIP_KEYBOARD && target.clsid.Data1==0x03b5835f) break;
        }
        if (!count || target.clsid.Data1!=0x03b5835f) return false;
        BOOL active{};
        if (FAILED(profiles->IsEnabledLanguageProfile(target.clsid,jp,target.guidProfile,&active))) return false;
        enabled=!!active;
        if (!enabled) {
            std::puts("Requires the installed Japanese IME in this disposable profile");
            return false;
        }
        auto l=profiles->ChangeCurrentLanguage(jp);
        std::printf("language=%04x->0411 enabled=%d change=%08lx\n",original,(int)enabled,l);
        return SUCCEEDED(l);
    }
    void OnAfterFirstFrame() override {
        edit=Edits().CreateEdit(141);
        if (!edit || !SetWindowSubclass(edit,Observe,1,reinterpret_cast<DWORD_PTR>(this))) {
            std::printf("edit=%d subclass error=%lu\n",!!edit,GetLastError());
            RequestQuit(); return;
        }
        Edits().SetBoundsDip(edit,12,64,320,40);
        ShowAndRaise();
        SetFocus(edit);
        if (!SetTimer(Handle(),101,250,nullptr)) RequestQuit();
    }
    bool Input(WORD key) {
        if (GetForegroundWindow()!=Handle() || GetFocus()!=edit) return false;
        INPUT keys[2]{};
        for (auto& k:keys) {
            k.type=INPUT_KEYBOARD;
            k.ki.wScan=(WORD)MapVirtualKeyW(key,MAPVK_VK_TO_VSC);
            k.ki.dwFlags=KEYEVENTF_SCANCODE;
        }
        keys[1].ki.dwFlags|=KEYEVENTF_KEYUP;
        return SendInput(2,keys,sizeof(INPUT))==2;
    }
    void OnTimer(UINT_PTR id) override {
        if (id!=101) return;
        if (attempts%12==0) std::printf("tick=%d focus=%d foreground=%d\n",attempts,GetFocus()==edit,GetForegroundWindow()==Handle());
        if (++attempts>85) { RequestQuit();return; }
        if (GetForegroundWindow()!=Handle() || GetFocus()!=edit) return;
        if (step==0) {
            ++step;
            if (!Start()) RequestQuit();
        } else if (step==1) {
            LANGID current{};
            auto rc=profiles->GetCurrentLanguage(&current);
            ComPtr<ITfInputProcessorProfileMgr> manager;
            if (FAILED(profiles.As(&manager))) { RequestQuit();return; }
            TF_INPUTPROCESSORPROFILE service{};
            HRESULT status=manager->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD,&service);
            if (attempts<6 || attempts%12==1)
                std::printf("language=%04x layout=%04x TSF=%08lx %04x/%08lx\n",current,
                          LOWORD((UINT_PTR)GetKeyboardLayout(0)),status,service.langid,service.clsid.Data1);
            if (FAILED(rc) || current!=jp || service.clsid!=target.clsid) {
                if (attempts==4) {
                    auto hr=manager->ActivateProfile(TF_PROFILETYPE_INPUTPROCESSOR,jp,target.clsid,
                                                    target.guidProfile,nullptr,TF_IPPMF_FORPROCESS);
                    std::printf("activate %08lx\n",hr);
                }
                return;
            }
            if (wait==0) {
                SetFocus(Handle());
                SetFocus(edit);
            }
            if (wait++<3) return;
            auto context=ImmGetContext(edit);
            if (!context) return;
            BOOL opened=ImmSetOpenStatus(context,TRUE);
            BOOL mode=ImmSetConversionStatus(context,IME_CMODE_NATIVE|IME_CMODE_FULLSHAPE|IME_CMODE_ROMAN,0);
            std::printf("IME context=%d open=%d native=%d\n",!!context,opened,mode);
            ImmReleaseContext(edit,context);
            ++step;
            wait=0;
        } else if (step==2) {
            if (++wait<3) return;
            auto context=ImmGetContext(edit);
            DWORD mode{},sentence{};
            if (context) {
                ImmGetConversionStatus(context,&mode,&sentence);
                std::printf("variant=%d open=%d flags=%lx layout=%04x IME=%d\n",variant,ImmGetOpenStatus(context),mode,
                    LOWORD((UINT_PTR)GetKeyboardLayout(0)),ImmIsIME(GetKeyboardLayout(0)));
                ImmReleaseContext(edit,context);
            }
            if (Input('A')) { ++step; wait=0; }
        } else if (step==3) {
            if (++wait<3) return;
            if (Input(VK_RETURN)) { ++step; wait=0; }
        } else if (step==4) {
            if (++wait<2) return;
            auto text=Edits().GetUtf8(edit);
            std::printf("result bytes=%zu first=%04x\n",text.size(),
                text.empty()? 0 : (unsigned)wz::Utf8ToWide(text)[0]);
            passed=text=="あ" && commits>0;
            if (passed || ++variant>3) { RequestQuit();return; }
            Edits().SetUtf8(edit,"");
            INPUT keys[4]{};
            for (auto& k:keys) k.type=INPUT_KEYBOARD;
            UINT n=variant==1 ? 4u : 2u;
            keys[0].ki.wVk=variant==1 ? VK_MENU : variant==2 ? VK_KANJI : VK_IME_ON;
            keys[n-1].ki.wVk=keys[0].ki.wVk;
            keys[n-1].ki.dwFlags=KEYEVENTF_KEYUP;
            if (n==4) {
                keys[1].ki.wVk=keys[2].ki.wVk=VK_OEM_3;
                keys[2].ki.dwFlags=KEYEVENTF_KEYUP;
            }
            if (SendInput(n,keys,sizeof(INPUT))!=n) {RequestQuit();return;}
            step=2;
            wait=0;
        }
    }
    void OnDestroy() override {
        KillTimer(Handle(),101);
        if (edit) RemoveWindowSubclass(edit,Observe,1);
        if (profiles && original) {
            profiles->ChangeCurrentLanguage(original);
            if (GetKeyboardLayout(0)!=originalLayout) ActivateKeyboardLayout(originalLayout,0);
            LANGID lang{};
            BOOL active{};
            restored=SUCCEEDED(profiles->GetCurrentLanguage(&lang)) && lang==original &&
                SUCCEEDED(profiles->IsEnabledLanguageProfile(target.clsid,jp,target.guidProfile,&active)) &&
                !!active==enabled;
        }
        profiles.Reset();
        std::printf("step=%d start=%d update=%d commit=%d restored=%d\n",step,starts,updates,commits,(int)restored);
    }
};
}
int main(int argc,char** argv) {
    if (argc!=2 || std::string_view(argv[1])!="--isolated-profile") return 2;
    Probe app;
    wz::WindowOptions opts;
    opts.class_name="WinZero.Ime.Test";
    opts.title="WinZero IME";
    return app.Run(GetModuleHandleW(nullptr),opts) || !app.passed || !app.restored ? 1 : 0;
}
