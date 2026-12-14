#include "winzero/winzero.h"
#include "winzero/controls.h"
#include <UIAutomationClient.h>
#include <cstdio>

class InterfaceCheck final : public wz::AppWindow {
    HWND box_{}, edit_{};
    bool clicked_{};
public:
    bool passed{};
    void OnPaint(wz::Canvas& c,wz::UiContext& ui) override {
        ui.Button(c,"run","Keyboard action",20,24,200,40,[this] { clicked_=true; });
    }
    void OnAfterFirstFrame() override {
        box_ = wz::AddControl(Handle(),100,wz::Control::Checkbox,L"Enable preview",{20,80,180,30});
        edit_ = Edits().CreateEdit(110,false,false,false,L"Enter text");
        if (!box_ || !edit_) { RequestQuit(); return; }
        Edits().SetBoundsDip(edit_,20,120,280,32);
        Edits().SetUtf8(edit_,"Тест 漢字");
        SendMessageW(Handle(),WM_KEYDOWN,VK_TAB,0);
        SendMessageW(Handle(),WM_KEYDOWN,VK_RETURN,0);
        SendMessageW(edit_,EM_SETSEL,0,-1);
        SendMessageW(edit_,WM_CHAR,L'Я',0);
        if (!clicked_ || Edits().GetUtf8(edit_)!="Я") { RequestQuit(); return; }
        SetTimer(Handle(),2,10000,nullptr);
        StartWorker([this](std::stop_token) {
            wz::ScopedCom apartment;
            IUIAutomation* automation=nullptr;
            IUIAutomationElement* element=nullptr;
            IUIAutomationTogglePattern* toggle=nullptr;
            BSTR name=nullptr;
            CONTROLTYPEID type{};
            bool ok = apartment.Ok() &&
                SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&automation))) &&
                SUCCEEDED(automation->ElementFromHandle(box_,&element)) && element &&
                SUCCEEDED(element->get_CurrentName(&name)) && name && !wcscmp(name,L"Enable preview") &&
                SUCCEEDED(element->get_CurrentControlType(&type)) && type==UIA_CheckBoxControlTypeId &&
                SUCCEEDED(element->GetCurrentPatternAs(UIA_TogglePatternId,IID_PPV_ARGS(&toggle))) && toggle &&
                SUCCEEDED(toggle->Toggle());
            SysFreeString(name);
            if (toggle) toggle->Release();
            if (element) element->Release();
            if (automation) automation->Release();
            PostToUi([this,ok] {
                passed=ok && SendMessageW(box_,BM_GETCHECK,0,0)==BST_CHECKED;
                RequestQuit();
            });
        });
    }
    bool OnCloseRequested() override { return IsQuitRequested(); }
    void OnTimer(UINT_PTR) override { fprintf(stderr,"UIA timeout\n"); }
};

int main() {
    InterfaceCheck app;
    wz::WindowOptions opts;
    opts.class_name="WinZero.Accessibility.Test";
    opts.title="WinZero controls";
    opts.system_theme=true;
    int code=app.Run(GetModuleHandleW(nullptr),opts);
    if (!app.passed || code) { fprintf(stderr,"UI Automation or keyboard action failed (%d)\n",code); return 1; }
    return 0;
}
