#include "simulation.h"
#include <cstdio>

int main() {
    demo::Simulation scene;
    wz::WindowsExecutor executor;
    uint64_t hash = 0;
    for (int i=0; i<10000; ++i) {
        hash = scene.Step(executor,demo::replay);
        if (!hash) return 1;
    }
    printf("{\"version\":%d,\"seed\":42,\"ticks\":%llu,\"hash\":\"%016llx\"}\n",
           scene.version,scene.tick,hash);
}
