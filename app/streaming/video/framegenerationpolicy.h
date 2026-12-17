#pragma once
#include <array>
#include <cstdint>
#include <limits>
namespace vibelight {
namespace framegen {
// Prototype policy only. Source timestamps and IDs must be from the same
// presentation epoch. Never infer a missing source frame from output cadence.
struct Source { uint64_t id, timeUs, epoch; };
struct Plan {
    unsigned count = 0;
    std::array<uint64_t,3> targetUs{};
    std::array<float,3> phase{};
};
inline bool eligible(int factor,int fps,int displayHz,int width,int height,bool hdr,bool vrr) {
    return factor >= 2 && factor <= 4 && fps >= 24 && fps <= 60 &&
           displayHz == fps * factor && width > 0 && height > 0 &&
           width <= 1280 && height <= 720 && !hdr && !vrr;
}
// Playout timestamps below include one source-period lookahead. Caller must
// have independently established and budgeted this latency. No extra frames
// on gaps, cuts, clock resets or insufficient preparation time.
inline Plan plan(Source a,Source b,int factor,uint64_t periodUs,
                 uint64_t nowUs,uint64_t reserveUs,bool sceneCut) {
    Plan p;
    if (sceneCut || factor < 2 || factor > 4 || periodUs < 10000 || periodUs > 50000 ||
        a.epoch != b.epoch || a.id == std::numeric_limits<uint64_t>::max() ||
        b.id != a.id + 1 || b.timeUs <= a.timeUs) return p;
    const auto gap = b.timeUs-a.timeUs;
    if (gap < periodUs*3/4 || gap > periodUs*5/4 ||
        b.timeUs > std::numeric_limits<uint64_t>::max()-periodUs ||
        nowUs > std::numeric_limits<uint64_t>::max()-reserveUs) return p;
    for(int k=1;k<factor;k++){
        const uint64_t target=a.timeUs+periodUs+gap*unsigned(k)/unsigned(factor);
        if(target <= nowUs+reserveUs) continue;
        p.targetUs[p.count]=target;
        p.phase[p.count]=float(k)/float(factor);
        ++p.count;
    }
    return p;
}
}
}
