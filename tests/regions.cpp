#include "winzero/region.h"
#include "winzero/table.h"
#include <cstdio>
#include <cmath>

struct Lines final : wz::RowSource {
    size_t Count() const override { return 1000000; }
    std::optional<size_t> Find(uint64_t id) const override { return (size_t)id; }
    wz::Row Read(size_t i,std::stop_token) override {
        return {i,24,"12:00:00\tOK\tItem "+std::to_string(i)+" / запись"};
    }
};

class Test final : public wz::RegionWindow {
    Lines source_;
    wz::VirtualTable table_{{{L"ID",110},{L"Time",150},{L"Type",85},{L"Message",900}},24};
    wz::Canvas reference_;
    uint64_t revision_=1;
    size_t first_=10000,clicked_=0;
    bool caret_=false,thumbnail_=false;
    double paint_=0;
public:
    bool ok=false,large=false;
    wz::FrameKey RegionKey() const override {return {revision_,0,0,0};}
    RECT FixedOverlayPx() const override {return {0,0,4000,(LONG)std::lround(64*DpiScale())};}
    RECT ExpandDamage(RECT r) const override {
        LONG top=FixedOverlayPx().bottom;
        LONG row=std::lround(24*DpiScale());
        if (r.top>=top) r.top=top+(r.top-top)/row*row;
        if (r.bottom>top) r.bottom=top+((r.bottom-top+row-1)/row)*row;
        return r;
    }
    void Draw(wz::Canvas& c,RECT r) {
        const auto start=wz::MonotonicSec();
        if (r.top<32*c.Scale()) {
            c.FillRect(0,0,c.WidthDip(),32,0x151515);
            c.DrawTextUtf8("Log viewer",14,6,220,24,15,0xffffff);
            if(caret_) c.FillRect(170,8,172,26,0xffffff);
        }
        table_.Draw(c,r,32,GetTheme());
        paint_=(wz::MonotonicSec()-start)*1000;
    }
    void PaintArea(wz::Canvas& c,const RECT& r) override {
        Draw(c,r);
        if (thumbnail_) c.FillRect(12,68,28,84,0x24ad82);
    }
    void VisibleHits(wz::UiContext& ui) override {
        ui.AddHit(2,64,100,88,"first",[this,id=first_]{clicked_=id;});
    }
    bool Compare() {
        auto& c=GetCanvas();
        reference_.Begin();
        reference_.Clear(GetTheme().bg);
        Draw(reference_,{0,0,c.WidthPx(),c.HeightPx()});
        reference_.End();
        for (int y=0;y<c.HeightPx();++y) {
            if (std::memcmp(c.Scanline(y),reference_.Scanline(y),c.WidthPx()*4)) {
                int x=0;
                while (x<c.WidthPx() && c.Scanline(y)[x]==reference_.Scanline(y)[x]) ++x;
                std::fprintf(stderr,"pixel mismatch x=%d y=%d h=%d scale=%.2f first=%zu %08x vs %08x\n",
                             x,y,c.HeightPx(),c.Scale(),first_,c.Scanline(y)[x],reference_.Scanline(y)[x]);
                return false;
            }
        }
        return true;
    }
    void OnAfterFirstFrame() override { SetTimer(Handle(),510,20,nullptr); }
    void OnTimer(UINT_PTR id) override {
        if (id!=510) return;
        KillTimer(Handle(),510);
        ok=RunChecks();
        RequestQuit();
    }
    bool CheckChildDamage() {
        // The visible list paints from the parent canvas. Its entire rectangle is
        // excluded from the parent DC by WS_CLIPCHILDREN.
        if (!table_.Attach(Handle(),403)) return false;
        Invalidate();
        UpdateWindow(Handle());
        auto child=table_.Peer();
        if (!IsWindowVisible(child)) return false;
        // SetWindowPos on first attachment may have exposed a strip.
        UpdateWindow(Handle());
        UpdateWindow(child);
        if (GetUpdateRect(Handle(),nullptr,FALSE)) return false;
        auto& canvas=GetCanvas();
        const auto scale=DpiScale();
        const auto x=std::lround(20*scale),y=std::lround(76*scale);
        if (canvas.Scanline(y)[x]==0x24ad82) return false;
        const auto count=PartialFrames();
        thumbnail_=true;
        InvalidateRegion({0,std::lround(64*scale),std::lround(80*scale),std::lround(88*scale)});
        UpdateWindow(Handle());
        if (PartialFrames()!=count+1 || canvas.Scanline(y)[x]!=0x24ad82) {
            std::fprintf(stderr,"missing partial thumbnail under child at %ld,%ld\n",x,y);
            return false;
        }
        return true;
    }
    bool DispatchPending() {
        // The large test spends tens of seconds inside one timer callback.
        // Keep dispatching between measurements so Windows can repaint the window.
        MSG msg{};
        for (int i=0;i<64 && PeekMessageW(&msg,nullptr,0,0,PM_REMOVE);++i) {
            if (msg.message==WM_QUIT) {
                PostQuitMessage(static_cast<int>(msg.wParam));
                return false;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (!Handle() || IsQuitRequested()) return false;
        }
        return true;
    }
    bool RunChecks() {
        for (UINT dpi:{96u,120u,144u,192u}) {
            RECT bounds{};
            GetWindowRect(Handle(),&bounds);
            SendMessageW(Handle(),WM_DPICHANGED,MAKELONG(dpi,dpi),(LPARAM)&bounds);
            if(large) {
                SetWindowLongPtrW(Handle(),GWL_STYLE,WS_POPUP|WS_VISIBLE);
                SetWindowPos(Handle(),HWND_BOTTOM,0,0,3440,1440,SWP_NOACTIVATE|SWP_FRAMECHANGED);
                std::printf("requested %u dpi actual %d x %d\n",dpi,GetCanvas().WidthPx(),GetCanvas().HeightPx());
            }
            auto& canvas=GetCanvas();
            if ((large && (canvas.WidthPx()!=3440 || canvas.HeightPx()!=1440)) ||
                !reference_.Resize(canvas.WidthPx(),canvas.HeightPx(),canvas.Scale())) return false;
            if (!table_.Show(source_,first_,80,1)) return false;
            Invalidate();
            UpdateWindow(Handle());
            if (!Compare()) return false;
            std::vector<double> partial,full;
            int n=large?1000:16;
            auto before=PartialFrames();
            for(int i=0;i<n;++i) {
                if (large && i%4==0 && !DispatchPending()) return false;
                int shift=(i%16<8 ? 2 : -2);
                first_+=shift;
                if (!table_.Show(source_,first_,80,1)) return false;
                if (i%113==112) ++revision_;
                const auto frames=PartialFrames()+FullFrames();
                const auto t=wz::MonotonicSec();
                ScrollRegion(-24.*shift);
                if (GetUpdateRect(Handle(),nullptr,FALSE)) UpdateWindow(Handle());
                partial.push_back((wz::MonotonicSec()-t)*1000);
                if (frames==PartialFrames()+FullFrames()) {
                    std::fprintf(stderr,"no paint for frame %d, hung=%d\n",i,IsHungAppWindow(Handle()));
                    return false;
                }
                if (!Compare()) return false;
                full.push_back(paint_);
                if (!GetUi().HandleClick(14,72) || clicked_!=first_) return false;
            }
            if (PartialFrames()-before<(uint64_t)n*9/10) return false;
            for (int j=0;j<2;++j) {
                caret_=!caret_;
                InvalidateRegion({0,0,(LONG)std::lround(190*DpiScale()),(LONG)std::lround(32*DpiScale())});
                UpdateWindow(Handle());
                if (!Compare()) return false;
            }
            std::sort(partial.begin(),partial.end());
            std::sort(full.begin(),full.end());
            auto pos=(n*95+99)/100-1;
            std::printf("scale %.2f frames %d partial %llu paint_and_present_p95_ms %.3f full_draw_p95_ms %.3f\n",
                        canvas.Scale(),n,PartialFrames()-before,partial[pos],full[pos]);
        }
        return large || CheckChildDamage();
    }
};

int main(int argc,char** argv) {
    Test test;
    test.large=argc==2 && std::string_view(argv[1])=="--large";
    wz::WindowOptions options;
    options.class_name="WZ.Region";
    options.title="WinZero scroll verification";
    options.accessible_controls=false;
    return test.Run(GetModuleHandleW(nullptr),options) || !test.ok;
}
