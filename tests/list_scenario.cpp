#include "winzero/controls.h"
#include "winzero/images.h"
#include <cstdio>

#define VERIFY(x) do { if (!(x)) { fprintf(stderr,"Line %d: %s\n",__LINE__,#x); return 1; } } while(false)

struct Log : wz::RowSource {
    size_t requests=0;
    bool reverse=false, even=false;
    size_t Count() const override { return even ? 500000u : 1000000u; }
    size_t Id(size_t i) const {
        return (reverse ? Count()-1-i : i)*(even ? 2 : 1);
    }
    std::optional<size_t> Find(uint64_t id) const override {
        if (id>=1000000 || (even && id%2)) return {};
        auto index=(size_t)(even ? id/2 : id);
        return reverse ? Count()-1-index : index;
    }
    wz::Row Read(size_t index,std::stop_token) override {
        ++requests;
        auto id=Id(index);
        return {id,id%3==0 ? 26.f : 20.f,"Событие "+std::to_string(id)};
    }
};

int main() {
    wz::VirtualList list;
    wz::PreviewCache cache;
    wz::Canvas c;
    Log log;
    list.Select(70004);
    constexpr size_t anchor=70000;
    std::vector<uint32_t> original;
    for (int pass=0;pass<5;++pass) {
        log.requests=0;
        log.even=pass==1 || pass==2;
        log.reverse=pass==2 || pass==3;
        const int dpi=pass==0 || pass==4 ? 96 : pass==2 ? 192 : 144;
        const float scale=dpi/96.f;
        VERIFY(c.Resize((int)(450*scale),(int)(1880*scale),scale));
        VERIFY(pass ? list.Refresh(log,80) : list.Show(log,anchor,80));
        VERIFY(log.requests==112 && list.Rows().size()==112 && list.Rows()[16].id==anchor);
        auto index=log.Find(anchor);
        VERIFY(index && list.Selected()==70004);
        c.Begin();
        c.Clear(0x151515);
        float y=0;
        unsigned highlights=0;
        for (int i=0;i<80;++i) {
            const auto& row=list.Rows()[i+16];
            VERIFY(row.id==log.Id(*index+i));
            VERIFY(row.height==(row.id%3==0 ? 26.f : 20.f));
            bool selected=list.Selected()==row.id;
            if (selected) { ++highlights; c.FillRect(0,y,450,y+row.height,0x3377aa); }
            int side=(int)(16*scale);
            wz::PreviewKey key{"event",row.id%5,side,side,dpi};
            auto icon=cache.Prepare(key,[&](std::stop_token) {
                wz::RgbaImage src{2,2,std::vector<uint8_t>(16,255),true,true};
                for (int k=0;k<4;++k) src.bgra[4*k]=(uint8_t)(row.id%5*45);
                return src;
            });
            VERIFY(icon && icon->w==side && icon->bgra[0]==row.id%5*45);
            c.DrawImage(*icon,2,y,18,y+16);
            c.DrawTextUtf8(row.label,25,y,400,row.height,14,0xffffff);
            y+=row.height;
        }
        c.End();
        VERIFY(highlights==(log.reverse ? 0u : 1u));
        if (pass==0) {
            for (int i=0;i<c.HeightPx();++i)
                original.insert(original.end(),c.Scanline(i),c.Scanline(i)+c.WidthPx());
        }
        if (pass==4) {
            for (int i=0;i<c.HeightPx();++i) {
                auto pixels=original.data()+(size_t)i*c.WidthPx();
                VERIFY(!memcmp(pixels,c.Scanline(i),c.WidthPx()*4));
            }
        }
        printf("pass=%d dpi=%d first=%zu selected=%llu highlighted=%u reads=%zu cache=%zu\n",
               pass,dpi,*index,*list.Selected(),highlights,log.requests,cache.Stats().resident);
    }
    log.requests=0;
    VERIFY(list.Show(log,999999,80) && log.requests==17 && list.Rows().back().id==999999);
    std::stop_source cancelled;
    cancelled.request_stop();
    VERIFY(!list.Refresh(log,80,cancelled.get_token()) && list.Rows().back().id==999999);
}
