#include "winzero/images.h"
#include <atomic>
#include <cstdio>
#include <thread>
#include <latch>
#define VERIFY(x) do { if (!(x)) { fprintf(stderr,"Line %d: %s\n",__LINE__,#x); return 1; } } while(false)

int main() {
    wz::PreviewCache cache;
    wz::PreviewKey key{"fixture",0,320,320,144};
    std::atomic<int> loads{};
    std::latch started(1), proceed(1);
    auto loader = [&](std::stop_token) {
        if (++loads==1) { started.count_down(); proceed.wait(); }
        return wz::RgbaImage{4,4,std::vector<uint8_t>(64,255),true,true};
    };
    std::shared_ptr<const wz::RgbaImage> a,b;
    std::jthread worker([&] { a=cache.Prepare(key,loader); });
    started.wait();
    std::jthread other([&] { b=cache.Prepare(key,loader); });
    for (int i=0;i<1000 && !cache.Stats().merged;++i) Sleep(1);
    proceed.count_down();
    worker.join();
    other.join();
    VERIFY(a && a==b && loads==1 && cache.Stats().merged==1);
    std::stop_source cancel;
    cancel.request_stop();
    VERIFY(!cache.Prepare(key,loader,cancel.get_token()));
    for (int i=1;i<200;++i) {
        key.revision=i;
        key.width=320+(i%4);
        key.filter=i%2 ? wz::ResizeFilter::Nearest : wz::ResizeFilter::Smooth;
        auto image=cache.Prepare(key,loader);
        VERIFY(image && image->w==key.width && image->h==320 && cache.Stats().resident<=(64u<<20));
        VERIFY(cache.Prepare(key,loader)==image);
    }
    auto stats=cache.Stats();
    printf("requests=%zu hits=%zu merged=%zu resident=%zu evicted=%zu peak_work=%zu\n",
           stats.requests,stats.hits,stats.merged,stats.resident,stats.evicted,stats.peak_work);
    VERIFY(stats.hits==200 && loads==200 && stats.evicted && a->bgra.front()==255);
}
