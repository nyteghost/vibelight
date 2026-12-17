#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstdint>
#include <array>
namespace vibelight { namespace framegen {
// Actual real-frame playout targets, not capture/arrival timestamps.
// These slots are only opportunities; they neither delay real frames nor
// imply a native submission. Backend must revalidate every deadline.
struct RealAnchor {uint32_t id=0;uint64_t targetUs=0;bool valid=false;};
struct SchedulerWindow {
    unsigned count=0;
    std::array<uint64_t,3> targets{};
    std::array<float,3> phases{};
};
inline SchedulerWindow schedulerWindow(RealAnchor prior,RealAnchor next,int factor,
        uint64_t periodUs,uint64_t nowUs,uint64_t renderDeadlineUs,
        uint64_t preparationUs,uint64_t guardUs){
    SchedulerWindow result;
    if(!prior.valid||!next.valid||uint32_t(prior.id+1u)!=next.id||
       factor<2||factor>4||periodUs<10000||periodUs>50000||
       !nowUs||!preparationUs||!guardUs||preparationUs>50000||guardUs>50000||
       next.targetUs<=prior.targetUs||renderDeadlineUs<=nowUs||
       renderDeadlineUs>next.targetUs)return result;
    const uint64_t gap=next.targetUs-prior.targetUs;
    if(gap<periodUs*3/4||gap>periodUs*5/4)return result;
    for(int k=1;k<factor;k++){
        const uint64_t target=prior.targetUs+gap*unsigned(k)/unsigned(factor);
        if(target<=nowUs||target-nowUs<preparationUs||
           renderDeadlineUs<=target||renderDeadlineUs-target<guardUs)continue;
        result.targets[result.count]=target;
        result.phases[result.count]=float(k)/float(factor);
        ++result.count;
    }
    return result;
}
}}
