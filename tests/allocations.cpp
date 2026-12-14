// Counts C++ allocation requests in the preallocated tick path, including the worker callbacks.
// Windows' scheduler and internal OS pools are outside the scope of operator new.
#include "simulation.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <malloc.h>

namespace {
std::atomic<bool> recording{};
std::atomic<size_t> allocations{};
void Count() noexcept {
    if (recording.load(std::memory_order_relaxed)) allocations.fetch_add(1,std::memory_order_relaxed);
}
}

void* operator new(size_t size) {
    Count();
    if (void* p=std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](size_t size) { return ::operator new(size); }
void* operator new(size_t size,std::align_val_t align) {
    Count();
    if (void* p=_aligned_malloc(size ? size : 1,(size_t)align)) return p;
    throw std::bad_alloc();
}
void* operator new[](size_t size,std::align_val_t align) { return ::operator new(size,align); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p,size_t) noexcept { std::free(p); }
void operator delete[](void* p,size_t) noexcept { std::free(p); }
void operator delete(void* p,std::align_val_t) noexcept { _aligned_free(p); }
void operator delete[](void* p,std::align_val_t) noexcept { _aligned_free(p); }
void operator delete(void* p,size_t,std::align_val_t) noexcept { _aligned_free(p); }
void operator delete[](void* p,size_t,std::align_val_t) noexcept { _aligned_free(p); }

int main() {
    recording=true;
    void* sentinel=::operator new(8);
    ::operator delete(sentinel);
    recording=false;
    if (allocations!=1) return 1;
    for (unsigned workers : {1u,2u,8u}) {
        wz::WindowsExecutor executor(workers);
        wz::Scratch scratch(2048);
        wz::Snapshots<demo::Simulation> snapshots;
        demo::Simulation scene;
        auto tick=[&]() {
            scratch.Reset();
            if (scratch.Take(2048).size()!=2048 || !scratch.Take(SIZE_MAX).empty()) return uint64_t{};
            auto hash=scene.Step(executor,demo::replay);
            auto copy=snapshots.Acquire(snapshots.Publish(scene));
            return copy && copy->tick==scene.tick && copy->positions==scene.positions ? hash : uint64_t{};
        };
        for (int i=0;i<100;++i) if (!tick()) return 2;
        scene=demo::Simulation{};
        uint64_t hash{};
        allocations=0;
        recording=true;
        for (int i=0;i<10000;++i) {
            hash=tick();
            if (!hash) return 3;
        }
        recording=false;
        printf("workers=%u ticks=%llu allocations=%zu hash=%016llx\n",workers,scene.tick,allocations.load(),hash);
        if (allocations!=0 || hash!=0x4aa4cc0620acb1f0ull) return 4;
    }
}
