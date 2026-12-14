// Optional experiment. Link the same resize translation unit with two optimization policies.
#include "winzero/images.h"
#include <algorithm>
#include <cstdio>

namespace wz {
RgbaImage ResizeSmall(const RgbaImage&,int,int);
RgbaImage ResizeFast(const RgbaImage&,int,int);
}

int main() {
    wz::RgbaImage input{1024,768,std::vector<uint8_t>(1024*768*4),false};
    uint32_t state=42;
    for (auto& item:input.bgra) item=(uint8_t)((state=state*1664525u+1013904223u)>>24);
    for (auto w : {320,1280}) {
        std::vector<double> times[2];
        for (int pair=0;pair<65;++pair) {
            wz::RgbaImage output[2];
            for (int j=0;j<2;++j) {
                int i=(j+pair)%2;
                double start=wz::MonotonicSec();
                output[i]=i ? wz::ResizeFast(input,w,w*3/4) : wz::ResizeSmall(input,w,w*3/4);
                double ms=(wz::MonotonicSec()-start)*1000;
                if (pair>=5) times[i].push_back(ms);
            }
            if (output[0].Empty() || output[0].bgra!=output[1].bgra) return 1;
        }
        for (int i=0;i<2;++i) {
            auto& v=times[i];
            std::sort(v.begin(),v.end());
            std::printf("width=%d mode=O%d p50=%.3f ms p95=%.3f ms\n",w,i+1,(v[29]+v[30])*.5,v[56]);
        }
    }
}
