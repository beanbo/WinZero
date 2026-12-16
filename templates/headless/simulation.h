#pragma once
#include "winzero/runtime.h"

namespace demo {
struct Command { uint64_t tick; uint32_t delta; };
struct Simulation {
    static constexpr int version = 1;
    std::array<uint32_t,256> positions{};
    uint64_t tick = 0;
    explicit Simulation(uint32_t seed = 42) {
        for (auto& x : positions) x = seed = seed*1664525u+1013904223u;
    }
    uint64_t Step(wz::Executor& executor, std::span<const Command> commands) {
        uint32_t delta = 0;
        for (auto c : commands) if (tick==c.tick) delta += c.delta;
        auto next = positions;
        auto compute=[&](size_t first, size_t end, std::stop_token) {
            for (size_t i=first;i<end;++i)
                next[i] += (positions[(i+1)%positions.size()] >> 16) + delta;
        };
        // Run is a synchronous barrier, so the borrowed closure outlives every partition.
        if (!executor.Run(positions.size(),std::ref(compute))) return 0;
        positions = next;
        uint64_t hash = 14695981039346656037ull;
        for (auto x : positions) hash = (hash^x)*1099511628211ull;
        ++tick;
        return hash;
    }
};
inline constexpr Command replay[] = {{5,13},{51,42},{763,100},{1500,1}};
}  // namespace demo
