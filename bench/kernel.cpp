// Same image and simulation as bench/resize.cpp and templates/headless/main.cpp.
// The runner alternates active workers. Only the operations between QPCs are timed.
#include "winzero/images.h"
#include "simulation.h"
#include <cstdio>
#include <cstring>
#include <cstdint>
int main() {
    wz::WindowsExecutor executor;
    wz::RgbaImage input{1024,768,std::vector<uint8_t>(1024*768*4),false};
    uint32_t state=42;
    for (auto& item:input.bgra) item=static_cast<uint8_t>((state=state*1664525u+1013904223u)>>24);
    std::printf("ready %ld\n",static_cast<long>(__cplusplus));
    std::fflush(stdout);
    int op=0;
    while (std::scanf("%d",&op)==1 && op) {
        uint64_t hash=0;
        double elapsed=0;
        if(op==1) {
            demo::Simulation scene;
            const auto t=wz::MonotonicSec();
            for (int i=0;i<10000;++i) {
                hash=scene.Step(executor,demo::replay);
                if(!hash) return 1;
            }
            elapsed=wz::MonotonicSec()-t;
            if(hash!=0x4aa4cc0620acb1f0ull || scene.tick!=10000) return 2;
        } else if (op==320 || op==1280) {
            const auto t=wz::MonotonicSec();
            auto out=wz::ResizeBgra(input,op,op*3/4);
            elapsed=wz::MonotonicSec()-t;
            if(out.w!=op || out.h!=op*3/4 || out.bgra.size()!=static_cast<size_t>(op)*op*3) return 3;
            hash=14695981039346656037ull;
            for (auto byte:out.bgra) hash=(hash^byte)*1099511628211ull;
        } else return 4;
        std::printf("%d %.7f %016llx\n",op,elapsed*1000,static_cast<unsigned long long>(hash));
        std::fflush(stdout);
    }
    return 0;
}
