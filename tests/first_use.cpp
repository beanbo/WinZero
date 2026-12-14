// Cost of first use and immediate reuse. No HTTP traffic leaves the machine.
#include "winzero/winzero.h"
#include "winzero/lazy.h"
#include "winzero/images.h"
#include "winzero/net_lan.h"
#include "winzero/settings.h"
#include "winzero/tray.h"
#include "winzero/updater.h"
#include <cstdio>

namespace {
template<class Fn> bool Measure(const char* label,Fn action) {
    double times[2]{};
    for (double& value:times) {
        double start=wz::MonotonicSec();
        if (!action()) { std::fprintf(stderr,"first use failed for %s\n",label);return false; }
        value=(wz::MonotonicSec()-start)*1000.;
    }
    std::printf("%s,%.6f,%.6f\n",label,times[0],times[1]);
    return true;
}
}

int main() {
    using namespace wz;
    std::puts("operation,first_ms,next_ms");
    if (!Measure("canvas",[] {
        Canvas c;
        if (!c.Resize(760,420,1.f)) return false;
        c.Begin(); c.Clear(0x101112);
        c.DrawTextUtf8("Пример 42",10,10,420,40,16,0xffffff);
        c.End();
        return c.ContentPixels()!=0;
    })) return 1;
    if (!Measure("tray_hotkey",[] {
        UINT mods{},key{};
        return ParseHotkey("Ctrl+Shift+F9",mods,key) && key==VK_F9;
    })) return 2;
    if (!Measure("settings",[] {
        SettingsStore state;
        state.SetDouble("ratio",1.25);
        return state.GetDouble("ratio",0)==1.25;
    })) return 3;
    if (!Measure("release_selection",[] {
        const auto info=SelectRelease(R"({"tag_name":"v1.0.0","draft":false,"prerelease":false,"assets":[]})",
                                      {"test/test","tool","0.1.0"});
        return info.available && info.error.empty();
    })) return 4;
    if (!Measure("lazy_dll",[] {
        LazyDll dll;
        return dll.Open(ExeDir()/L"sample.dll",1) && !!dll.Resolve<void*()>("CreateItem");
    })) return 5;
    if (!Measure("qr",[] {return !GenerateQrSvg("WinZero benchmark").empty();})) return 6;
    if (!Measure("com",[] {ScopedCom apartment; return apartment.Ok();})) return 7;
    ScopedCom apartment;
    RgbaImage input;
    input.w=64;input.h=64;input.bgra.assign(64*64*4,255);
    std::vector<uint8_t> png;
    if (!apartment.Ok() || !Measure("wic_encode",[&] {png.clear();return EncodePngMemory(input,png);})) return 8;
    if (!Measure("wic_decode",[&] {
        RgbaImage result;
        return DecodeImageMemory(png.data(),png.size(),result) && result.bgra==input.bgra;
    })) return 9;
    HttpServer http;
    for (int i=0;i<2;++i) {
        const auto start=MonotonicSec();
        if (!http.Start() || http.BoundPort()==0) return 10;
        const double ready=MonotonicSec();
        http.Stop();
        std::printf("%s,%.6f,%.6f\n",i?"server_next_start_stop":"server_first_start_stop",
                    (ready-start)*1000,(MonotonicSec()-ready)*1000);
    }
}
