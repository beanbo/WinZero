#include "winzero/winzero.h"
#include "winzero/dialogs.h"

class Picker : public wz::AppWindow {
    void OnPaint(wz::Canvas& canvas,wz::UiContext& ui) override {
        const char* labels[]={"Open file","Save as","Choose folder"};
        for (int i=0;i<3;++i) {
            ui.Button(canvas,std::to_string(i),labels[i],24,24+i*50.f,180,36,[this,i] {
                if (!IsAfterFirstFrame()) return;
                auto result=wz::ChoosePath(Handle(),static_cast<wz::DialogKind>(i));
                if (SUCCEEDED(result.status)) SetTitle(wz::WideToUtf8(result.path.wstring()));
                else if (!result.Cancelled()) ShowToast("Dialog error "+std::to_string(result.status));
            });
        }
    }
};
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int) {
    Picker app;
    return app.Run(instance,{});
}
