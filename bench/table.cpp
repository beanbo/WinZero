// Measures actual Show calls. Paint and accessibility are verified separately.
#include "winzero/table.h"
#include <cstdio>
#include <cstdlib>
#include <new>
static size_t allocations{};
void* operator new(size_t bytes) {
    ++allocations;
    if (void* p=std::malloc(bytes?bytes:1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p,size_t) noexcept { std::free(p); }
struct Source final : wz::RowSource {
    size_t Count() const override { return 1000000; }
    std::optional<size_t> Find(uint64_t id) const override { return id; }
    wz::Row Read(size_t i,std::stop_token) override {
        return {i,28.f,"12:34:56\tINFO\tПроверка UTF-8 • 漢字"};
    }
};
int main() {
    Source src;
    size_t visible=0;
    while (std::scanf("%zu",&visible)==1 && visible) {
        wz::VirtualTable table({{L"ID",86},{L"Time",150},{L"Level",80},{L"Message",210}});
        if (!table.Show(src,40,visible,1)) return 1;
        allocations=0;
        auto t=wz::MonotonicSec();
        for (size_t i=0;i<200;++i) {
            if (!table.Show(src,41+i,visible,1) || table.Visible(0)->id!=41+i) return 2;
        }
        auto elapsed=(wz::MonotonicSec()-t)*5000;
        if (table.Stats().conversions!=visible+200) return 3;
        printf("%.4f %zu\n",elapsed,allocations);
        std::fflush(stdout);
    }
}
