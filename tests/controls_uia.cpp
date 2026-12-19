// Run the UIA client from another apartment. Access the actual control tree,
// not the rendering model, so missing or stale accessibility providers fail.
#include "winzero/winzero.h"
#include <UIAutomationClient.h>
#include <wrl/client.h>
#include <atomic>
#include <cstdio>

using Microsoft::WRL::ComPtr;
#define VERIFY(expr) do { if (!(expr)) { std::fprintf(stderr,"UIA line %d: %s\n",__LINE__,#expr); return false; } } while (false)

namespace {
ComPtr<IUIAutomationElement> Find(IUIAutomation& api, IUIAutomationElement& root, const wchar_t* name) {
    VARIANT value{};
    value.vt=VT_BSTR;
    value.bstrVal=SysAllocString(name);
    ComPtr<IUIAutomationCondition> byName;
    auto hr=api.CreatePropertyCondition(UIA_NamePropertyId,value,&byName);
    VariantClear(&value);
    ComPtr<IUIAutomationElement> found;
    if (SUCCEEDED(hr)) root.FindFirst(TreeScope_Children,byName.Get(),&found);
    return found;
}

template<class T> bool Await(T check) {
    for (int i=0;i<100;++i) {
        if (check()) return true;
        Sleep(20);
    }
    return false;
}

class Access final : public wz::AppWindow {
    std::atomic<int> runs_{},checks_{},selected_{};
    bool modal_{};
    bool Check(HWND h) {
        wz::ScopedCom apartment;
        VERIFY(apartment.Ok());
        ComPtr<IUIAutomation> api;
        VERIFY(SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&api))));
        ComPtr<IUIAutomationElement> root,button;
        VERIFY(SUCCEEDED(api->ElementFromHandle(h,&root)));
        auto find=[&](const wchar_t* name){ return Find(*api.Get(),*root.Get(),name); };
        VERIFY(Await([&]{button=find(L"Запуск 漢字"); return button!=nullptr;}));
        CONTROLTYPEID type{};
        BOOL enabled=FALSE,focusable=FALSE,offscreen=TRUE;
        RECT rect{};
        VERIFY(SUCCEEDED(button->get_CurrentControlType(&type)) && type==UIA_ButtonControlTypeId);
        VERIFY(SUCCEEDED(button->get_CurrentIsKeyboardFocusable(&focusable)) && focusable);
        VERIFY(SUCCEEDED(button->get_CurrentIsOffscreen(&offscreen)) && !offscreen);
        VERIFY(SUCCEEDED(button->get_CurrentBoundingRectangle(&rect)) && rect.right>rect.left && rect.bottom>rect.top);
        auto disabled=find(L"Unavailable");
        VERIFY(disabled && SUCCEEDED(disabled->get_CurrentIsEnabled(&enabled)) && !enabled);
        ComPtr<IUIAutomationInvokePattern> invoke;
        VERIFY(SUCCEEDED(button->GetCurrentPatternAs(UIA_InvokePatternId,IID_PPV_ARGS(&invoke))) && invoke);
        VERIFY(SUCCEEDED(invoke->Invoke()) && Await([&]{return runs_==1;}));
        VERIFY(Await([&]{return find(L"Повторить")!=nullptr;}));
        auto box=find(L"Remember");
        VERIFY(box && SUCCEEDED(box->get_CurrentControlType(&type)) && type==UIA_CheckBoxControlTypeId);
        ComPtr<IUIAutomationTogglePattern> toggle;
        VERIFY(SUCCEEDED(box->GetCurrentPatternAs(UIA_TogglePatternId,IID_PPV_ARGS(&toggle))) && toggle);
        ToggleState state{};
        VERIFY(SUCCEEDED(toggle->get_CurrentToggleState(&state)) && state==ToggleState_Off);
        VERIFY(SUCCEEDED(toggle->Toggle()) && Await([&]{return checks_==1;}));
        VERIFY(Await([&]{return SUCCEEDED(toggle->get_CurrentToggleState(&state)) && state==ToggleState_On;}));
        auto tab=find(L"Details");
        VERIFY(tab && SUCCEEDED(tab->get_CurrentControlType(&type)) && type==UIA_RadioButtonControlTypeId);
        ComPtr<IUIAutomationSelectionItemPattern> select;
        VERIFY(SUCCEEDED(tab->GetCurrentPatternAs(UIA_SelectionItemPatternId,IID_PPV_ARGS(&select))) && select);
        VERIFY(SUCCEEDED(select->Select()) && Await([&]{return selected_==1;}));
        BOOL active=FALSE;
        VERIFY(Await([&]{return SUCCEEDED(select->get_CurrentIsSelected(&active)) && active;}));
        VERIFY(PostToUi([this]{modal_=true; Invalidate();}));
        VERIFY(Await([&]{return find(L"Confirm")!=nullptr && !find(L"Remember") && !find(L"Повторить");}));
        std::printf("calls button=%d toggle=%d tab=%d\n",runs_.load(),checks_.load(),selected_.load());
        VERIFY(runs_==1 && checks_==1 && selected_==1);
        std::puts("UIA names, disabled state, bounds, Invoke, Toggle, Select and modal replacement passed");
        return true;
    }
public:
    bool passed{};
    void OnPaint(wz::Canvas& c,wz::UiContext& ui) override {
        ui.Button(c,"run",runs_ ? "Повторить" : "Запуск 漢字",20,20,180,40,[this]{++runs_;});
        ui.Button(c,"off","Unavailable",20,70,180,40,{});
        ui.Toggle(c,"check","Remember",20,120,180,checks_!=0,[this]{++checks_;});
        ui.TabButton(c,"details","Details",20,170,180,40,selected_!=0,[this]{++selected_;});
        if (modal_) {
            ui.BeginModal();
            ui.Button(c,"ok","Confirm",20,220,180,40,[]{});
        }
    }
    void OnAfterFirstFrame() override {
        StartWorker([this,h=Handle()](std::stop_token) {
            bool ok=Check(h);
            PostToUi([this,ok]{passed=ok; RequestQuit();});
        });
    }
};
}

int main() {
    Access app;
    wz::WindowOptions opts;
    opts.class_name="WinZero.Controls.Tree";
    opts.title="WinZero accessibility test";
    return app.Run(GetModuleHandleW(nullptr),opts) || !app.passed ? 1 : 0;
}
