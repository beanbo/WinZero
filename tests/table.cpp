#include "winzero/table.h"
#include <cstdio>
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d %s\n",__LINE__,#x); return 1; } } while (false)

struct Source final : wz::RowSource {
    size_t count=1000000,reads=0;
    bool reverse=false,invalid=false,duplicate=false,shrink=false;
    size_t Count() const override { return count; }
    std::optional<size_t> Find(uint64_t id) const override {
        if (id>=count) return {};
        return reverse ? count-id-1 : (size_t)id;
    }
    wz::Row Read(size_t i,std::stop_token) override {
        ++reads;
        if (shrink) { --count;shrink=false; }
        if (duplicate) i=0;
        return {reverse?count-1-i:i,invalid ? -1.f : (i%2 ? 20.f : 36.f),"repeat\ttext"};
    }
};

int main() {
    wz::RowHeights heights;
    heights.Reset(1000000,28);
    heights.Measure(1,42);
    heights.Measure(255,17);
    heights.Measure(90210,30);
    CHECK(heights.Locate(28)==1 && heights.Locate(69.95)==1 && heights.Locate(70)==2);
    CHECK(heights.Locate(heights.Top(256)-.01)==255 && heights.Locate(heights.Top(256))==256);
    CHECK(heights.Top(1000000)==28000005 && heights.Locate(1e12)==999999);
    heights.Measure(1,28);
    CHECK(heights.Top(1000000)==27999991);
    Source source;
    wz::VirtualTable table({{L"ID",86},{L"Name",190},{L"Message",220}});
    CHECK(table.Show(source,70000,80,1) && source.reads==112 && table.Visible(0)->id==70000);
    table.Select(70004);
    CHECK(table.ScrollTo(source,table.Offset()+9,80,1));
    CHECK(table.Selected()==70004);
    auto old=table.Offset();
    CHECK(table.Refresh(source,80,1) && table.Offset()==old);
    auto conversions=table.Stats().conversions;
    CHECK(table.Refresh(source,80,1) && conversions==table.Stats().conversions);
    source.reverse=true;
    CHECK(table.Refresh(source,80,2) && table.Visible(0)->id==70000 && table.Selected()==70004);
    source.invalid=true;
    CHECK(!table.Show(source,40,80,2) && table.Visible(0)->id==70000);
    source.invalid=false;
    source.duplicate=true;
    CHECK(!table.Show(source,40,80,2) && table.Visible(0)->id==70000);
    source.duplicate=false;
    source.shrink=true;
    CHECK(!table.Show(source,40,80,2) && table.Visible(0)->id==70000);
    ++source.count;
    CHECK(!table.Show(source,40,65537,2) && table.Visible(0)->id==70000);
    std::stop_source stop;
    stop.request_stop();
    CHECK(!table.Show(source,55,80,3,stop.get_token()) && table.Visible(0)->id==70000);
    source.reverse=false;
    source.reads=0;
    CHECK(table.Show(source,999999,80,3) && source.reads==17 && table.Visible(0)->id==999999);
    source.count=0;
    CHECK(table.Refresh(source,80,4) && !table.Visible(0));
    source.count=1;
    CHECK(table.Refresh(source,80,5) && table.Visible(0)->id==0 && !table.Visible(1));
    std::printf("table reads=%llu conversions=%llu provider_ms=%.4f\n",table.Stats().reads,
                table.Stats().conversions,table.Stats().provider_ms);
}
