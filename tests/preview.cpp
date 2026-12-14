#include "winzero/decoder.h"
#include <algorithm>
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
    const auto held=a->bgra.size();
    std::printf("retained_by_client=%zu source_bytes=%u\n",held,4u*4u*4u);
    wz::ImageDecoder batch;
    std::vector<uint8_t> png;
    wz::RgbaImage input{64,64,std::vector<uint8_t>(64*64*4,255),false,true},decoded;
    VERIFY(wz::EncodePngMemory(input,png));
    std::vector<double> series[2];
    for (int pair=0;pair<110;++pair) {
        for (int j=0;j<2;++j) {
            int method=(j+pair)%2;
            auto start=wz::MonotonicSec();
            bool ok=method ? batch.Decode(png.data(),png.size(),decoded,false) :
                             wz::DecodeImageMemory(png.data(),png.size(),decoded,false);
            auto duration=1e6*(wz::MonotonicSec()-start);
            VERIFY(ok && decoded.bgra==input.bgra);
            if (pair>=10) series[method].push_back(duration);
        }
    }
    for (int method=0;method<2;++method) {
        auto& samples=series[method];
        std::sort(samples.begin(),samples.end());
        std::printf("WIC %s pairs=%zu p50_us=%.2f p95_us=%.2f\n",method?"batch":"single",
                    samples.size(),(samples[49]+samples[50])/2,samples[94]);
    }
    std::atomic<bool> denied=false;
    std::jthread wrong([&] {wz::RgbaImage otherImage;denied=!batch.Decode(png.data(),png.size(),otherImage);});
    wrong.join();
    VERIFY(denied && !batch.Decode(png.data(),3,decoded,false) && decoded.bgra==input.bgra);
    printf("requests=%zu hits=%zu merged=%zu resident=%zu evicted=%zu peak_work=%zu\n",
           stats.requests,stats.hits,stats.merged,stats.resident,stats.evicted,stats.peak_work);
    VERIFY(stats.hits==200 && loads==200 && stats.evicted && a->bgra.front()==255);
}
