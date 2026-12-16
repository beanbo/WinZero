#include "winzero/images.h"
#include "winzero/ui.h"
#include <cstdio>
#include <algorithm>
#include <cmath>

#define VERIFY(x) do { if (!(x)) { fprintf(stderr,"Line %d: %s\n",__LINE__,#x); return 1; } } while(false)

int main(int argc,char**) {
    wz::Canvas c;
    VERIFY(c.Init());
    for (int w: {1,2,3,4,5,7,31,64,127,463}) {
        VERIFY(c.Resize(w,17,1));
        c.Begin();
        c.Clear(0x00123456);
        c.FillRect(0,0,(float)w,8,0xff123456);
        c.End();
        VERIFY(c.ContentPixels()==0);
        c.Begin();
        c.FillRect(0,8,(float)w,17,0x00123457);
        c.End();
        VERIFY(c.ContentPixels()==(size_t)w*9);
    }
    VERIFY(c.Resize(40,40,1));
    VERIFY(!c.Resize(0,40,1) && c.WidthPx()==40);
    c.Begin();
    c.Clear(0);
    c.FillRoundRect(4,4,36,36,6,0xffffff,.5f);
    c.End();
    for (int y=5;y<35;++y) VERIFY(c.Scanline(y)[20]==0x7f7f7f);
    for (int alpha : {0,1,127,128,254,255}) for (int bg : {0,255}) for (bool premul : {false,true}) {
        auto a=(uint8_t)alpha;
        auto white=(uint8_t)(premul ? alpha : 255);
        wz::RgbaImage image{1,1,{white,white,white,a},premul};
        c.Clear(bg*0x010101);
        c.DrawImage(image,20,20,21,21);
        VERIFY(c.Scanline(20)[20] == (unsigned)(alpha+(bg*(255-alpha)+127)/255)*0x010101);
    }
    wz::UiContext ui;
    ui.BeginFrame(40,40);
    int clicks=0;
    c.Begin();
    c.PushClip(2,2,12,12);
    c.PushClip(2,2,6,6);
    ui.AddHit(2,2,20,20,"btn",[&]{++clicks;});
    c.PopClip(); c.PopClip(); c.End();
    VERIFY(!ui.HandleClick(15,15) && !ui.HandleClick(6,5));
    VERIFY(ui.PointerDown(3,3) && !ui.PointerUp(15,15) && clicks==0);
    VERIFY(ui.PointerDown(3,3) && ui.PointerUp(3,3) && clicks==1);
    VERIFY(ui.HandleKey(VK_TAB) && ui.HandleKey(VK_SPACE) && clicks==2);
    ui.BeginPartialFrame({{0,30,40,40}},4,1);
    VERIFY(!ui.HandleClick(3,3) && ui.HandleClick(3,7) && clicks==3);
    ui.BeginModal();
    VERIFY(!ui.HandleClick(3,7));
    std::wstring label=L"Русский 漢字 שלום 😀";
    wz::Canvas::Style style;
    style.underline = style.italic = style.strike = true;
    auto* layout = c.Layout(label,320,36,style);
    auto* again = c.Layout(label,320,36,style);
    VERIFY(layout && layout==again && c.LayoutMisses()==1);
    BOOL trail{},inside{};
    DWRITE_HIT_TEST_METRICS hit{};
    VERIFY(SUCCEEDED(layout->HitTestPoint(4,6,&trail,&inside,&hit)) && inside);
    c.Begin(); c.Clear(0); c.DrawTextLayout(layout,0,0,0xffffff); c.End();
    VERIFY(c.ContentPixels()>10);
    again->Release(); layout->Release();
    for (const auto& text:{std::wstring(L"עברית • العربية 12"),std::wstring(L"Москва 東京 😀"),
                            std::wstring(120,L'W')+L"…"}) {
        for (float width:{149.f,150.f}) {
            wz::Canvas::Style choice{15};
            choice.wrap=true;
            auto* hot=c.Layout(text,width,240,choice,true);
            auto* ref=c.Layout(text,width,240,choice,false);
            VERIFY(hot && ref);
            DWRITE_TEXT_METRICS a{},b{};
            VERIFY(SUCCEEDED(hot->GetMetrics(&a)) && SUCCEEDED(ref->GetMetrics(&b)));
            VERIFY(a.width==b.width && a.height==b.height && a.lineCount==b.lineCount);
            for (float x:{0.f,22.f,148.f}) {
                DWRITE_HIT_TEST_METRICS at{},bt{};
                BOOL ax{},ay{},bx{},by{};
                VERIFY(SUCCEEDED(hot->HitTestPoint(x,9,&ax,&ay,&at)));
                VERIFY(SUCCEEDED(ref->HitTestPoint(x,9,&bx,&by,&bt)));
                VERIFY(ax==bx && ay==by && at.textPosition==bt.textPosition &&
                       at.length==bt.length && at.bidiLevel==bt.bidiLevel);
            }
            hot->Release();ref->Release();
        }
    }
    std::vector<uint8_t> png,jpeg;
    wz::RgbaImage straight{2,1,{255,255,255,128,17,28,30,255},false}, decoded;
    VERIFY(wz::EncodePngMemory(straight,png) && wz::DecodeImageMemory(png.data(),png.size(),decoded,false));
    VERIFY(decoded.bgra==straight.bgra && !decoded.premultiplied);
    VERIFY(!wz::DecodeImageMemory(png.data(),5,decoded,false) && decoded.bgra==straight.bgra);
    for (bool premul : {false,true}) {
        uint8_t white=premul ? 128 : 255;
        wz::RgbaImage sample{1,1,{white,white,white,128},premul};
        VERIFY(wz::EncodeJpegMemory(sample,95,jpeg,0) && wz::DecodeImageMemory(jpeg.data(),jpeg.size(),decoded));
        VERIFY(std::abs(decoded.bgra[0]-128)<=3);
    }
    VERIFY(wz::ResizeBgra(straight,INT_MAX,INT_MAX).Empty());
    wz::Canvas full;
    const bool large = argc>1;
    if (large) {
        VERIFY(c.Resize(1600,800,1));
        wz::RgbaImage opaque{1280,720,std::vector<uint8_t>(1280*720*4,255),true,true};
        std::vector<double> timings;
        for (int i=0;i<101;++i) {
            double t = wz::MonotonicSec();
            c.DrawImage(opaque,0,0,1280,720);
            timings.push_back((wz::MonotonicSec()-t)*1e3);
            VERIFY(c.Scanline(719)[1279]==0xffffffff);
        }
        std::sort(timings.begin(),timings.end());
        printf("opaque 1280x720 median %.3f ms p95 %.3f ms\n",timings[50],timings[95]);
        std::vector<std::wstring> labels;
        for (int i=0;i<240;++i) labels.push_back(L"Объект / Item "+std::to_wstring(i));
        wz::Canvas::Style normal{15};
        auto drawLabels = [&](bool cache) {
            c.Begin();
            c.Clear(0);
            for (int i=0;i<240;++i) {
                auto* line=c.Layout(labels[i],190,22,normal,cache);
                if (!line) return false;
                float x=(i%8)*200.f, y=(i/8)*26.f;
                c.PushClip(x,y,x+190,y+22);
                c.DrawTextLayout(line,x,y,0xffffff);
                c.PopClip();
                line->Release();
            }
            c.End();
            return true;
        };
        std::vector<double> hot,cold;
        VERIFY(drawLabels(true));
        std::vector<uint32_t> baseline(1600*800);
        for (int y=0;y<800;++y) memcpy(&baseline[y*1600],c.Scanline(y),1600*4);
        for (int i=0;i<60;++i) {
            for (int j=0;j<2;++j) {
                bool cache=((i+j)%2)==0;
                auto misses=c.LayoutMisses();
                auto t=wz::MonotonicSec();
                VERIFY(drawLabels(cache));
                (cache?hot:cold).push_back((wz::MonotonicSec()-t)*1e3);
                VERIFY(!cache || c.LayoutMisses()==misses);
                for (int y=0;y<800;++y) VERIFY(!memcmp(&baseline[y*1600],c.Scanline(y),1600*4));
            }
        }
        for (size_t pair=0;pair<hot.size();++pair)
            printf("pair=%zu hot_ms=%.6f cold_ms=%.6f\n",pair,hot[pair],cold[pair]);
        std::sort(hot.begin(),hot.end()); std::sort(cold.begin(),cold.end());
        printf("240 labels median_ms %.4f / %.4f p95_ms %.4f / %.4f gain_pct %.3f\n",
               (hot[29]+hot[30])*.5,(cold[29]+cold[30])*.5,hot[56],cold[56],100*(1-hot[56]/cold[56]));
    }
    for (float scale : {1.f,1.25f,1.5f,2.f}) {
        const int w=large ? 3440 : 320,h=large ? 1440 : 248;
        VERIFY(c.Resize(w,h,scale) && full.Resize(w,h,scale));
        wz::ScrollFrame cache;
        wz::FrameKey key{};
        auto draw = [&](wz::Canvas& dst,RECT dirty,int top) {
            for (int y=dirty.top;y<dirty.bottom;++y)
                dst.FillRect(0,y/scale,w/scale,(y+1)/scale,((y+top)*1234567u)&0xffffff);
        };
        int top=0;
        std::vector<double> partial,reference;
        for (int i=0;i<1000;++i) {
            int delta = (int)(48*scale)*(i%37<18 ? 1 : -1);
            if (!(i%43)) ++key.selection;
            top-=delta;
            double start = wz::MonotonicSec();
            draw(c,cache.Update(c,key,delta/scale),top);
            double split = wz::MonotonicSec();
            draw(full,{0,0,w,h},top);
            double end = wz::MonotonicSec();
            partial.push_back((split-start)*1e6);
            reference.push_back((end-split)*1e6);
            for (int y=0;y<h;++y) VERIFY(!memcmp(c.Scanline(y),full.Scanline(y),w*4));
        }
        std::sort(partial.begin(),partial.end());
        std::sort(reference.begin(),reference.end());
        printf("scale %.2f p95 microseconds %.1f partial %.1f full\n",scale,partial[949],reference[949]);
    }
}
