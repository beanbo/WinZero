#include "winzero/canvas.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <dwmapi.h>
#include <string_view>

namespace {
struct Screen {
    HWND h{};
    HDC dc{};
    ~Screen() {
        if (h && dc) ReleaseDC(h,dc);
        if (h && IsWindow(h)) DestroyWindow(h);
    }
    bool Open(int w,int height) {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        if (GetSystemMetrics(SM_CXSCREEN)!=w || GetSystemMetrics(SM_CYSCREEN)!=height) return false;
        h=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"",WS_POPUP,
                          0,0,w,height,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        if (!h) return false;
        ShowWindow(h,SW_SHOWNOACTIVATE);
        UpdateWindow(h);
        dc=GetDC(h);
        return dc && IsWindowVisible(h);
    }
    bool Flush(wz::Canvas& canvas,int width,int height,DWM_TIMING_INFO& sample) {
        MSG msg{};
        while (PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
            if (msg.message==WM_QUIT) return false;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!IsWindowVisible(h) || IsIconic(h) || !canvas.Present(dc,width,height) || FAILED(DwmFlush())) return false;
        sample={};
        sample.cbSize=sizeof(sample);
        return SUCCEEDED(DwmGetCompositionTimingInfo(nullptr,&sample)) && sample.rateRefresh.uiDenominator;
    }
};
}


int main(int argc,char** argv) {
    const bool display=argc==2 && std::string_view(argv[1])=="--display";
    Screen screen;
    int w=argc>1 ? 3440 : 640, h=argc>1 ? 1440 : 480;
    int count=argc>1 ? 1000 : 48;
    if (display && !screen.Open(w,h)) return 4;
    if (display) std::puts("scale,frame,work_ms,interval_ms,refresh_advance,refresh_hz");
    wz::Canvas optimized,reference;
    for (float scale : {1.f,1.25f,1.5f,2.f}) {
        if (!optimized.Resize(w,h,scale) || !reference.Resize(w,h,scale)) return 1;
        wz::ScrollFrame cache;
        wz::FrameKey key{};
        std::array<IDWriteTextLayout*,240> labels{};
        for (size_t i=0;i<labels.size();++i) {
            labels[i]=optimized.Layout(L"Объект / Item "+std::to_wstring(i),260,22,{15});
            if (!labels[i]) return 2;
        }
        int rowHeight=(int)(24*scale),firstRow=10000;
        std::vector<double> warm,full;
        auto draw=[&](wz::Canvas& dst,RECT rect) {
            for (int row=rect.top/rowHeight;row*rowHeight<rect.bottom;++row) {
                float y=row*24.f;
                int index=firstRow+row;
                dst.FillRect(0,y,w/scale,y+24,(index%2) ? 0x112230 : 0x122431);
                for (int col=0;col*285*scale<w;++col)
                    dst.DrawTextLayout(labels[(index*8+col)%labels.size()],12+col*285.f,y+1,0xe7eeff);
            }
        };
        double lastTime=0;
        ULONGLONG lastRefresh=0;
        for (int frame=0;frame<count;++frame) {
            int delta=frame%50<25 ? -2 : 2;
            firstRow-=delta;
            if (!(frame%113)) ++key.selection;
            RECT overlay{0,0,w,frame%12 ? rowHeight : 0};
            auto paint=[&](bool partial) {
                auto& dst=partial ? optimized : reference;
                auto start=wz::MonotonicSec();
                dst.Begin();
                if (partial) {
                    const auto& dirty=cache.Damage(dst,key,delta*24.,overlay);
                    for (auto rect : dirty) draw(dst,rect);
                } else draw(dst,{0,0,w,h});
                if (overlay.bottom) dst.FillRect(0,0,w/scale,24,0x334466);
                dst.End();
                (partial ? warm : full).push_back((wz::MonotonicSec()-start)*1000);
            };
            // Run visible timing separately. A reference repaint would consume
            // one or more refreshes and contaminate the presentation series.
            if (display) {
                paint(true);
                DWM_TIMING_INFO timing{};
                if (!screen.Flush(optimized,w,h,timing)) return 5;
                const double now=wz::MonotonicSec();
                const double hz=(double)timing.rateRefresh.uiNumerator/timing.rateRefresh.uiDenominator;
                if (frame && timing.cRefresh<lastRefresh) return 6;
                std::printf("%.2f,%d,%.5f,%.5f,%llu,%.3f\n",scale,frame,warm.back(),
                            frame?(now-lastTime)*1000:0.,frame?timing.cRefresh-lastRefresh:0,hz);
                lastTime=now;
                lastRefresh=timing.cRefresh;
                continue;
            }
            paint(frame%2!=0);
            paint(frame%2==0);
            for (int y=0;y<h;++y) {
                if (memcmp(optimized.Scanline(y),reference.Scanline(y),4*w)) {
                    fprintf(stderr,"Mismatch %d x %d at scale %.2f, frame %d, row %d\n",w,h,scale,frame,y);
                    return 3;
                }
            }
        }
        for (auto layout : labels) layout->Release();
        if (display) continue;
        std::sort(warm.begin(),warm.end());
        std::sort(full.begin(),full.end());
        auto i=(size_t)(count*.95)-1;
        printf("scale %.2f, %d frames, p95 partial %.3f ms full %.3f ms reduction %.1f%%\n",
               scale,count,warm[i],full[i],100.*(1.-warm[i]/full[i]));
    }
}
