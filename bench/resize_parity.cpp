// Compile with the 1.1.0 implementation renamed to ReferenceResize and the candidate.
#include "winzero/images.h"
#include <cstdio>
namespace wz {
RgbaImage ReferenceResize(const RgbaImage&,int,int,ResizeFilter);
}
int main() {
    unsigned cases=0;
    uint32_t seed=42;
    for (auto [w,h]:{std::pair{1,1},{1,47},{63,1},{17,29},{32,32},{127,55},{1024,768}}) {
        wz::RgbaImage input{w,h,std::vector<uint8_t>(size_t(w)*h*4),false};
        for(auto& c:input.bgra) c=uint8_t((seed=seed*1664525u+1013904223u)>>24);
        for (auto [x,y]:{std::pair{1,1},{0,8},{-1,4},{16385,1},{w,h},{2,85},{57,3},{69,47},
                         {319,239},{320,240},{1280,960}}) {
            for (auto filter:{wz::ResizeFilter::Nearest,wz::ResizeFilter::Smooth}) {
                input.premultiplied=(cases&2)!=0;
                input.opaque=(cases&4)!=0;
                auto a=wz::ReferenceResize(input,x,y,filter);
                auto b=wz::ResizeBgra(input,x,y,filter);
                if (a.bgra!=b.bgra || a.w!=b.w || a.h!=b.h || a.opaque!=b.opaque ||
                    a.premultiplied!=b.premultiplied) {
                    std::fprintf(stderr,"%dx%d to %dx%d case %u\n",w,h,x,y,cases);
                    return 1;
                }
                ++cases;
            }
        }
    }
    std::printf("Exact parity in %u cases\n",cases);
}
