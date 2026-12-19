// Sample the window surface immediately after ONE parent paint. Checking only
// the DIB or draining pending child paints first would mask a mixed frame.
#include "winzero/winzero.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {
class Presentation final : public wz::AppWindow {
    int frame_{};
    bool shifted_{};
    bool peers_{};
    HWND edit_{};
    int wrong_[3]{}, samples_[3]{}, nativeMarks_{};
    static constexpr int steps=48;
public:
    bool passed{};
    explicit Presentation(bool peers) : peers_(peers) {}

    void OnPaint(wz::Canvas& c, wz::UiContext& ui) override {
        const float y=40.f+float(frame_%6)*7;
        c.Clear(frame_%2 ? 0xeeeeee : 0x202020);
        for (int i=0;i<16;++i) {
            float left=16+float(i%4)*120, top=y+float(i/4)*48;
            auto id=std::to_string(i + (frame_%4==2 ? 16 : 0) + (shifted_ ? 1 : 0));
            ui.AddHit(left,top,left+105,top+36,id,[]{});
            c.FillRect(left,top,left+105,top+36,frame_%2 ? 0xbcbcbc : 0x656565);
        }
        ui.TabButton(c,"nav","Tab",16,263,120,32,frame_%2!=0,[]{});
        ui.Toggle(c,"check","Option",160,265,165,frame_%2==0,[]{});
        if (edit_) Edits().SetBoundsDip(edit_,16,305,180,22);
    }

    void OnAfterFirstFrame() override {
        edit_=Edits().CreateEdit(123);
        Edits().SetUtf8(edit_,"Native text");
        SetTimer(Handle(),201,50,nullptr);
    }

    void OnTimer(UINT_PTR id) override {
        if (id!=201) return;
        KillTimer(Handle(),201);
        auto h=Handle();
        RedrawWindow(h,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW|RDW_ALLCHILDREN);
        auto first=FindWindowExW(h,nullptr,L"Button",L"0");
        if ((first!=nullptr)!=peers_ || !IsWindowVisible(edit_)) { RequestQuit(); return; }
        auto px=[this](int n){ return (int)std::lround(n*DpiScale()); };
        auto& canvas=GetCanvas();
        double move[steps/2]{},change[steps/2]{};
        int moved=0,changed=0;
        for (frame_=1;frame_<=steps;++frame_) {
            double start=wz::MonotonicSec();
            Invalidate();
            UpdateWindow(h);
            GdiFlush();
            double elapsed=(wz::MonotonicSec()-start)*1000;
            if (frame_%4==2 || frame_%4==3) change[changed++]=elapsed;
            else move[moved++]=elapsed;
            // Do not inherit WS_CLIPCHILDREN here. Read the actual, still
            // undisturbed redirected surface, including old and new hit areas.
            auto dc=GetDCEx(h,nullptr,DCX_CACHE);
            if (!dc) { RequestQuit(); return; }
            int prev=40+((frame_-1)%6)*7;
            for (int i=0;i<16;++i) {
                int x=px(60+120*(i%4));
                for (int k=0;k<3;++k) {
                    int y=px(k==2 ? 15 : prev+48*(i/4)+(k==0 ? 2 : 18));
                    auto color=GetPixel(dc,x,y);
                    ++samples_[k];
                    if (color!=(canvas.Scanline(y)[x]&0xffffffu)) ++wrong_[k];
                }
            }
            // A native indicator can draw synchronously during BM_SETCHECK.
            for (int x : {18,162}) {
                int y=px(279);
                auto rgb=canvas.Scanline(y)[px(x)];
                if (GetPixel(dc,px(x),y)!=RGB((rgb>>16)&255,(rgb>>8)&255,rgb&255))
                    ++nativeMarks_;
            }
            ReleaseDC(h,dc);
            RedrawWindow(h,nullptr,nullptr,RDW_UPDATENOW|RDW_ALLCHILDREN);
        }
        std::sort(move,move+moved);
        std::sort(change,change+changed);
        std::printf("peers=%d exposed=%d/%d covered=%d/%d background=%d/%d stale. "
                    "Move p50/p95 %.3f/%.3f ms. Replace p50/p95 %.3f/%.3f ms\n",
                    peers_,wrong_[0],samples_[0],wrong_[1],samples_[1],wrong_[2],samples_[2],
                    move[moved/2],move[moved*95/100],change[changed/2],change[changed*95/100]);
        if (nativeMarks_) std::fprintf(stderr,"unexpected native marks %d\n",nativeMarks_);
        passed=!nativeMarks_ && !wrong_[0] && !wrong_[1] && !wrong_[2] && Edits().GetUtf8(edit_)=="Native text";
        if (peers_) {
            // Clip the first row away, then bring it back. A surviving button
            // keeps its native identity and moves to the correct tab position.
            auto peer=[h](const wchar_t* name) { return FindWindowExW(h,nullptr,L"Button",name); };
            const auto one=peer(L"1");
            const auto two=peer(L"2");
            for (bool shift : {true,false}) {
                shifted_=shift;
                Invalidate();
                UpdateWindow(h);
                RECT r{};
                GetWindowRect(one,&r);
                MapWindowPoints(nullptr,h,reinterpret_cast<POINT*>(&r),2);
                if (!one || !two || peer(L"1")!=one || peer(L"2")!=two ||
                    r.left!=px(shift ? 16 : 136) || GetNextDlgTabItem(h,one,FALSE)!=two ||
                    (shift ? peer(L"0")!=nullptr : GetNextDlgTabItem(h,one,TRUE)!=peer(L"0"))) {
                    std::fprintf(stderr,"unstable native control or keyboard order after scroll\n");
                    passed=false;
                }
            }
        }
        RequestQuit();
    }
};
}
int main() {
    bool passed=true;
    for (bool enabled : {false,true}) {
        Presentation app(enabled);
        wz::WindowOptions opts;
        opts.title="WinZero frame check";
        opts.class_name="WinZero.Presentation";
        opts.width_dip=520;
        opts.height_dip=340;
        opts.accessible_controls=enabled;
        if (app.Run(GetModuleHandleW(nullptr),opts) || !app.passed) passed=false;
    }
    return passed ? 0 : 1;
}
