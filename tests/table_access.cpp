#include "winzero/table.h"
#include "winzero/window.h"
#include <UIAutomationClient.h>
#include <wrl/client.h>
#include <atomic>
#include <cstdio>

using Microsoft::WRL::ComPtr;
#define CHECK(test) do { if (!(test)) { std::fprintf(stderr,"UIA assertion %d %s\n",__LINE__,#test); return false; } } while(false)

struct Source final : wz::RowSource {
    size_t Count() const override { return 1000000; }
    std::optional<size_t> Find(uint64_t id) const override { return (size_t)id; }
    wz::Row Read(size_t pos,std::stop_token) override { return {pos,28,"Record "+std::to_string(pos)}; }
};

class Test final : public wz::AppWindow {
    Source rows_;
    wz::VirtualTable table_{{{L"ID",90},{L"Name",200}}};
    std::atomic<uint64_t> selected_{};
    bool Validate(HWND h) {
        wz::ScopedCom apartment;
        CHECK(apartment.Ok());
        ComPtr<IUIAutomation> api;
        CHECK(SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&api))));
        ComPtr<IUIAutomationElement> list;
        CHECK(SUCCEEDED(api->ElementFromHandle(h,&list)) && list);
        CONTROLTYPEID type{};
        CHECK(SUCCEEDED(list->get_CurrentControlType(&type)) && type==UIA_ListControlTypeId);
        VARIANT value{};
        value.vt=VT_I4;
        value.lVal=UIA_ListItemControlTypeId;
        ComPtr<IUIAutomationCondition> byType;
        CHECK(SUCCEEDED(api->CreatePropertyCondition(UIA_ControlTypePropertyId,value,&byType)));
        ComPtr<IUIAutomationElementArray> items;
        CHECK(SUCCEEDED(list->FindAll(TreeScope_Children,byType.Get(),&items)) && items);
        int count{};
        CHECK(SUCCEEDED(items->get_Length(&count)) && count==10);
        ComPtr<IUIAutomationElement> row;
        CHECK(SUCCEEDED(items->GetElement(3,&row)) && row);
        BSTR name=nullptr;
        CHECK(SUCCEEDED(row->get_CurrentName(&name)) && name);
        std::wstring label(name);
        SysFreeString(name);
        CHECK(label==L"Row 70003, 70004 of 1000000, Record 70003");
        ComPtr<IUIAutomationSelectionItemPattern> action;
        CHECK(SUCCEEDED(row->GetCurrentPatternAs(UIA_SelectionItemPatternId,IID_PPV_ARGS(&action))) && action);
        CHECK(SUCCEEDED(action->Select()));
        BOOL chosen{};
        for(int i=0;i<100 && selected_!=70003;++i) Sleep(10);
        CHECK(SUCCEEDED(action->get_CurrentIsSelected(&chosen)) && chosen);
        CHECK(selected_==70003);
        std::puts("UIA list name, position, item count, selection and native notification OK");
        return true;
    }
public:
    bool ok=false;
    void OnAfterFirstFrame() override {
        if (!table_.Attach(Handle(),507) || !table_.Show(rows_,70000,10,1)) {RequestQuit();return;}
        Invalidate();
        UpdateWindow(Handle());
        auto post=GetUiSender();
        StartWorker([this,h=table_.Peer(),post](std::stop_token) {
            bool result=Validate(h);
            post([this,result]{ok=result;RequestQuit();},false);
        });
    }
    void OnPaint(wz::Canvas& c,wz::UiContext& ui) override {
        table_.Draw(c,{0,0,c.WidthPx(),c.HeightPx()},0,ui.GetTheme());
    }
    void OnCommand(UINT id) override {
        if (id==507 && table_.PeerSelection()) selected_=table_.Selected().value_or(0);
    }
};
int main() {
    Test test;
    return test.Run(GetModuleHandleW(nullptr),{}) || !test.ok;
}
